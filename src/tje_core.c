/* TJE native source-port frontend wrapper.
 *
 * The frontend is compiled as a native 64-bit application. The decompiled
 * game code/ROM-pointer ABI needs 32-bit pointers and longs, so it runs in a
 * bundled helper process (tje_core32) over shared memory + pipe RPC. */
#define _GNU_SOURCE
#include "tje_core.h"
#include "tje_core_ipc.h"
#include "rom.h"

#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>

#ifndef PATH_MAX
#define PATH_MAX 4096
#endif

#define AUDIO_FREQ 48000
#define AUDIO_RING_FRAMES 65536

struct TjeCore {
    bool loaded;

    uint16_t pad[2];
    bool ws_requested;
    bool display_widescreen;
    bool display_side_by_side;
    bool display_netplay_solo;
    int display_netplay_player;

    double fps;
    int sample_rate;
    uint64_t frames_run;
    char rom_sha1[41];

    SDL_AudioStream *stream;
    SDL_Mutex *ring_mutex;
    int16_t *ring;
    uint32_t ring_read;
    uint32_t ring_write;
    uint32_t ring_count;
    float volume;
    bool audio_ok;

    /* 32-bit core helper transport. */
    bool helper_started;
    pid_t child_pid;
    int req_fd;
    int resp_fd;
    int shm_fd;
    TjeCoreShm *shm;
};

static int ipc_write_full(int fd, const void *buf, size_t n)
{
    const uint8_t *p = (const uint8_t *)buf;
    size_t done = 0;
    while (done < n) {
        ssize_t w = write(fd, p + done, n - done);
        if (w < 0) {
            if (errno == EINTR)
                continue;
            return 0;
        }
        if (w == 0)
            return 0;
        done += (size_t)w;
    }
    return 1;
}

static int ipc_read_full(int fd, void *buf, size_t n)
{
    uint8_t *p = (uint8_t *)buf;
    size_t done = 0;
    while (done < n) {
        ssize_t r = read(fd, p + done, n - done);
        if (r < 0) {
            if (errno == EINTR)
                continue;
            return 0;
        }
        if (r == 0)
            return 0;
        done += (size_t)r;
    }
    return 1;
}

static bool ipc_exchange(TjeCore *ctx, const TjeCoreRequest *req, TjeCoreResponse *resp,
                         char *err, size_t errlen)
{
    memset(resp, 0, sizeof(*resp));
    if (!ctx || !ctx->helper_started) {
        if (err && errlen)
            snprintf(err, errlen, "Native core helper is not running");
        return false;
    }
    if (!ipc_write_full(ctx->req_fd, req, sizeof(*req))) {
        if (err && errlen)
            snprintf(err, errlen, "Could not send request to native core helper");
        return false;
    }
    if (!ipc_read_full(ctx->resp_fd, resp, sizeof(*resp))) {
        if (err && errlen)
            snprintf(err, errlen, "Native core helper closed the connection");
        return false;
    }
    return true;
}

static void audio_get_cb(void *userdata, SDL_AudioStream *stream, int additional_amount, int total_amount)
{
    TjeCore *ctx = (TjeCore *)userdata;
    (void)total_amount;
    if (!ctx || additional_amount <= 0 || !ctx->ring_mutex || !ctx->ring)
        return;
    int frames_wanted = additional_amount / 4;
    if (frames_wanted <= 0)
        return;
    int16_t tmp[1024 * 2];
    while (frames_wanted > 0) {
        int chunk = frames_wanted > 1024 ? 1024 : frames_wanted;
        uint32_t take = 0;
        SDL_LockMutex(ctx->ring_mutex);
        take = ctx->ring_count;
        if (take > (uint32_t)chunk) take = (uint32_t)chunk;
        for (uint32_t i = 0; i < take; ++i) {
            tmp[i * 2 + 0] = ctx->ring[ctx->ring_read * 2 + 0];
            tmp[i * 2 + 1] = ctx->ring[ctx->ring_read * 2 + 1];
            ctx->ring_read = (ctx->ring_read + 1) % AUDIO_RING_FRAMES;
        }
        ctx->ring_count -= take;
        SDL_UnlockMutex(ctx->ring_mutex);
        if (take < (uint32_t)chunk)
            memset(tmp + take * 2, 0, (size_t)(chunk - take) * 2 * sizeof(int16_t));
        SDL_PutAudioStreamData(stream, tmp, chunk * 2 * (int)sizeof(int16_t));
        frames_wanted -= chunk;
    }
}

static void frontend_audio_sink(const int16_t *samples, int frames, void *user)
{
    TjeCore *ctx = (TjeCore *)user;
    if (!ctx || !samples || !ctx->ring_mutex || !ctx->ring || frames <= 0)
        return;
    SDL_LockMutex(ctx->ring_mutex);
    for (int i = 0; i < frames; ++i) {
        if (ctx->ring_count >= AUDIO_RING_FRAMES)
            break;
        ctx->ring[ctx->ring_write * 2 + 0] = samples[i * 2 + 0];
        ctx->ring[ctx->ring_write * 2 + 1] = samples[i * 2 + 1];
        ctx->ring_write = (ctx->ring_write + 1) % AUDIO_RING_FRAMES;
        ctx->ring_count++;
    }
    SDL_UnlockMutex(ctx->ring_mutex);
}

static bool spawn_core_helper(TjeCore *ctx, char *err, size_t errlen)
{
    /* Avoid killing the frontend if the helper exits while being written to. */
    signal(SIGPIPE, SIG_IGN);

    int shm_fd = memfd_create("tje_core_shm", 0);
    if (shm_fd < 0) {
        if (err && errlen)
            snprintf(err, errlen, "memfd_create failed: %s", strerror(errno));
        return false;
    }
    if (ftruncate(shm_fd, (off_t)sizeof(TjeCoreShm)) != 0) {
        if (err && errlen)
            snprintf(err, errlen, "Could not size core shared memory: %s", strerror(errno));
        close(shm_fd);
        return false;
    }
    void *p = mmap(NULL, sizeof(TjeCoreShm), PROT_READ | PROT_WRITE, MAP_SHARED, shm_fd, 0);
    if (p == MAP_FAILED) {
        if (err && errlen)
            snprintf(err, errlen, "Could not map core shared memory: %s", strerror(errno));
        close(shm_fd);
        return false;
    }
    TjeCoreShm *shm = (TjeCoreShm *)p;
    memset(shm, 0, sizeof(*shm));
    shm->magic = TJE_CORE_SHM_MAGIC;
    shm->version = TJE_CORE_SHM_VERSION;

    int req_pipe[2] = { -1, -1 };
    int resp_pipe[2] = { -1, -1 };
    if (pipe(req_pipe) != 0 || pipe(resp_pipe) != 0) {
        if (err && errlen)
            snprintf(err, errlen, "Could not create core helper pipes: %s", strerror(errno));
        if (req_pipe[0] >= 0) close(req_pipe[0]);
        if (req_pipe[1] >= 0) close(req_pipe[1]);
        if (resp_pipe[0] >= 0) close(resp_pipe[0]);
        if (resp_pipe[1] >= 0) close(resp_pipe[1]);
        munmap(p, sizeof(TjeCoreShm));
        close(shm_fd);
        return false;
    }

    char exe[PATH_MAX];
    ssize_t n = readlink("/proc/self/exe", exe, sizeof(exe) - 1);
    if (n > 0) {
        exe[n] = 0;
    } else {
        snprintf(exe, sizeof(exe), "%s", "./build/tje_recompiled");
    }
    char *slash = strrchr(exe, '/');
    if (slash)
        *slash = 0;
    else
        snprintf(exe, sizeof(exe), ".");

    char lib32[PATH_MAX + 32];
    char loader[PATH_MAX + 64];
    char helper[PATH_MAX + 64];
    snprintf(lib32, sizeof(lib32), "%s/lib32", exe);
    snprintf(loader, sizeof(loader), "%s/ld-linux.so.2", lib32);
    snprintf(helper, sizeof(helper), "%s/tje_core32", lib32);
    /* Packaged layouts (AppImage/Flatpak) keep the private 32-bit runtime in
     * usr/lib/tje/lib32 next to usr/bin or /app/bin. */
    if (access(loader, X_OK) != 0 || access(helper, X_OK) != 0) {
        char alt_lib32[PATH_MAX + 32];
        char alt_loader[PATH_MAX + 64];
        char alt_helper[PATH_MAX + 64];
        snprintf(alt_lib32, sizeof(alt_lib32), "%s/../lib/tje/lib32", exe);
        snprintf(alt_loader, sizeof(alt_loader), "%s/ld-linux.so.2", alt_lib32);
        snprintf(alt_helper, sizeof(alt_helper), "%s/tje_core32", alt_lib32);
        if (access(alt_loader, X_OK) == 0 && access(alt_helper, X_OK) == 0) {
            snprintf(lib32, sizeof(lib32), "%s", alt_lib32);
            snprintf(loader, sizeof(loader), "%s", alt_loader);
            snprintf(helper, sizeof(helper), "%s", alt_helper);
        }
    }

    pid_t pid = fork();
    if (pid < 0) {
        if (err && errlen)
            snprintf(err, errlen, "Could not fork core helper: %s", strerror(errno));
        close(req_pipe[0]); close(req_pipe[1]);
        close(resp_pipe[0]); close(resp_pipe[1]);
        munmap(p, sizeof(TjeCoreShm));
        close(shm_fd);
        return false;
    }
    if (pid == 0) {
        close(req_pipe[1]);
        close(resp_pipe[0]);
        char a_shm[32], a_req[32], a_resp[32];
        snprintf(a_shm, sizeof(a_shm), "%d", shm_fd);
        snprintf(a_req, sizeof(a_req), "%d", req_pipe[0]);
        snprintf(a_resp, sizeof(a_resp), "%d", resp_pipe[1]);
        execl(loader, loader, "--library-path", lib32, helper,
              a_shm, a_req, a_resp, (char *)NULL);
        _exit(127);
    }

    close(req_pipe[0]);
    close(resp_pipe[1]);
    ctx->child_pid = pid;
    ctx->req_fd = req_pipe[1];
    ctx->resp_fd = resp_pipe[0];
    ctx->shm_fd = shm_fd;
    ctx->shm = shm;
    ctx->helper_started = true;
    return true;
}

TjeCore *tje_core_create(const char *core_path, const char *system_dir,
                         const char *save_dir, char *err, size_t errlen)
{
    (void)core_path;
    (void)system_dir;
    (void)save_dir;
    TjeCore *ctx = (TjeCore *)calloc(1, sizeof(TjeCore));
    if (!ctx) {
        if (err && errlen) snprintf(err, errlen, "Out of memory");
        return NULL;
    }
    ctx->volume = 0.8f;
    ctx->display_widescreen = true;
    ctx->display_side_by_side = false;
    ctx->display_netplay_solo = false;
    ctx->display_netplay_player = 0;
    ctx->fps = 59.922751;
    ctx->sample_rate = AUDIO_FREQ;
    ctx->req_fd = ctx->resp_fd = ctx->shm_fd = -1;
    ctx->ring_mutex = SDL_CreateMutex();
    ctx->ring = (int16_t *)calloc(AUDIO_RING_FRAMES, 2 * sizeof(int16_t));
    if (!ctx->ring_mutex || !ctx->ring) {
        if (err && errlen) snprintf(err, errlen, "Failed to allocate core buffers");
        tje_core_destroy(ctx);
        return NULL;
    }

    SDL_AudioSpec spec;
    SDL_zero(spec);
    spec.format = SDL_AUDIO_S16;
    spec.channels = 2;
    spec.freq = AUDIO_FREQ;
    ctx->stream = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, audio_get_cb, ctx);
    if (ctx->stream) {
        SDL_SetAudioStreamGain(ctx->stream, ctx->volume);
        SDL_ResumeAudioStreamDevice(ctx->stream);
        ctx->audio_ok = true;
    }

    if (!spawn_core_helper(ctx, err, errlen)) {
        tje_core_destroy(ctx);
        return NULL;
    }
    return ctx;
}

void tje_core_destroy(TjeCore *ctx)
{
    if (!ctx)
        return;
    if (ctx->helper_started) {
        TjeCoreRequest req;
        TjeCoreResponse resp;
        memset(&req, 0, sizeof(req));
        req.type = TJE_CORE_CMD_SHUTDOWN;
        if (ctx->req_fd >= 0)
            ipc_write_full(ctx->req_fd, &req, sizeof(req));
        if (ctx->resp_fd >= 0)
            ipc_read_full(ctx->resp_fd, &resp, sizeof(resp));
        if (ctx->req_fd >= 0) close(ctx->req_fd);
        if (ctx->resp_fd >= 0) close(ctx->resp_fd);
        if (ctx->child_pid > 0)
            waitpid(ctx->child_pid, NULL, 0);
        if (ctx->shm)
            munmap(ctx->shm, sizeof(TjeCoreShm));
        if (ctx->shm_fd >= 0)
            close(ctx->shm_fd);
        ctx->helper_started = false;
    }
    ctx->loaded = false;
    if (ctx->stream) {
        SDL_DestroyAudioStream(ctx->stream);
        ctx->stream = NULL;
    }
    if (ctx->ring_mutex) {
        SDL_DestroyMutex(ctx->ring_mutex);
        ctx->ring_mutex = NULL;
    }
    free(ctx->ring);
    free(ctx);
}

bool tje_core_load_rom(TjeCore *ctx, const char *rom_path,
                       uint32_t level_maps_addr, uint32_t overlay_maps_addr,
                       char *err, size_t errlen)
{
    (void)level_maps_addr;
    (void)overlay_maps_addr;
    if (!ctx || !rom_path) {
        if (err && errlen) snprintf(err, errlen, "Invalid ROM path");
        return false;
    }
    ctx->loaded = false;
    ctx->frames_run = 0;
    tje_core_reset_audio(ctx);

    TjeRomInfo info;
    if (!tje_rom_identify(rom_path, &info)) {
        if (err && errlen) snprintf(err, errlen, "%s", info.err[0] ? info.err : "Invalid ROM");
        return false;
    }

    TjeCoreRequest req;
    TjeCoreResponse resp;
    memset(&req, 0, sizeof(req));
    req.type = TJE_CORE_CMD_LOAD;
    req.revision = (info.rev_index == 0) ? 0 : 1;
    req.display_widescreen = ctx->display_widescreen ? 1 : 0;
    req.display_side_by_side = ctx->display_side_by_side ? 1 : 0;
    req.display_netplay_solo = ctx->display_netplay_solo ? 1 : 0;
    req.display_netplay_player = ctx->display_netplay_player;
    snprintf(req.rom_path, sizeof(req.rom_path), "%s", rom_path);
    if (!ipc_exchange(ctx, &req, &resp, err, errlen))
        return false;
    if (!resp.ok) {
        if (err && errlen)
            snprintf(err, errlen, "%s", resp.err[0] ? resp.err : "Native core load failed");
        return false;
    }
    ctx->loaded = true;
    ctx->pad[0] = ctx->pad[1] = 0;
    ctx->ws_requested = false;
    snprintf(ctx->rom_sha1, sizeof(ctx->rom_sha1), "%s", info.sha1);
    return true;
}

void tje_core_unload_rom(TjeCore *ctx)
{
    if (!ctx)
        return;
    if (ctx->loaded && ctx->helper_started) {
        TjeCoreRequest req;
        TjeCoreResponse resp;
        memset(&req, 0, sizeof(req));
        req.type = TJE_CORE_CMD_UNLOAD;
        ipc_exchange(ctx, &req, &resp, NULL, 0);
    }
    ctx->loaded = false;
    tje_core_reset_audio(ctx);
}

bool tje_core_is_loaded(const TjeCore *ctx)
{
    return ctx && ctx->loaded;
}

static uint16_t retro_to_game_mask(uint16_t m)
{
    uint16_t g = 0;
    if (m & (1u << 4)) g |= 0x01; /* UP */
    if (m & (1u << 5)) g |= 0x02; /* DOWN */
    if (m & (1u << 6)) g |= 0x04; /* LEFT */
    if (m & (1u << 7)) g |= 0x08; /* RIGHT */
    if (m & (1u << 0)) g |= 0x10; /* B */
    if (m & (1u << 8)) g |= 0x20; /* C */
    if (m & (1u << 1)) g |= 0x40; /* A */
    if (m & (1u << 3)) g |= 0x80; /* START */
    return g;
}

static void core_run_frame_mode(TjeCore *ctx, bool replay)
{
    if (!ctx || !ctx->loaded || !ctx->shm)
        return;
    TjeCoreRequest req;
    TjeCoreResponse resp;
    memset(&req, 0, sizeof(req));
    req.type = TJE_CORE_CMD_FRAME;
    req.pad0 = retro_to_game_mask(ctx->pad[0]);
    req.pad1 = retro_to_game_mask(ctx->pad[1]);
    req.widescreen = ctx->ws_requested ? 1 : 0;
    req.display_widescreen = ctx->display_widescreen ? 1 : 0;
    req.display_side_by_side = ctx->display_side_by_side ? 1 : 0;
    req.display_netplay_solo = ctx->display_netplay_solo ? 1 : 0;
    req.display_netplay_player = ctx->display_netplay_player;
    req.replay = replay ? 1 : 0;
    if (!ipc_exchange(ctx, &req, &resp, NULL, 0) || !resp.ok)
        return;
    if (!replay && ctx->shm->frame_valid && ctx->shm->audio_frames > 0)
        frontend_audio_sink(ctx->shm->audio, ctx->shm->audio_frames, ctx);
    ctx->frames_run++;
}

void tje_core_run_frame(TjeCore *ctx)
{
    core_run_frame_mode(ctx, false);
}

void tje_core_run_frame_replay(TjeCore *ctx)
{
    core_run_frame_mode(ctx, true);
}

bool tje_core_save_state(TjeCore *ctx, const char *path, char *err, size_t errlen)
{
    if (err && errlen) err[0] = 0;
    if (!ctx || !ctx->loaded || !ctx->helper_started || !ctx->shm) {
        if (err && errlen) snprintf(err, errlen, "No game is loaded");
        return false;
    }
    if (!path || !*path) {
        if (err && errlen) snprintf(err, errlen, "Invalid save-state path");
        return false;
    }
    TjeCoreRequest req;
    TjeCoreResponse resp;
    memset(&req, 0, sizeof(req));
    req.type = TJE_CORE_CMD_SAVE_STATE;
    snprintf(req.state_path, sizeof(req.state_path), "%s", path);
    snprintf(req.rom_sha1, sizeof(req.rom_sha1), "%s", ctx->rom_sha1);
    if (!ipc_exchange(ctx, &req, &resp, err, errlen))
        return false;
    if (!resp.ok) {
        if (err && errlen)
            snprintf(err, errlen, "%s", resp.err[0] ? resp.err : "Could not save state");
        return false;
    }
    return true;
}

bool tje_core_load_state(TjeCore *ctx, const char *path, char *err, size_t errlen)
{
    if (err && errlen) err[0] = 0;
    if (!ctx || !ctx->loaded || !ctx->helper_started || !ctx->shm) {
        if (err && errlen) snprintf(err, errlen, "No game is loaded");
        return false;
    }
    if (!path || !*path) {
        if (err && errlen) snprintf(err, errlen, "Invalid save-state path");
        return false;
    }
    TjeCoreRequest req;
    TjeCoreResponse resp;
    memset(&req, 0, sizeof(req));
    req.type = TJE_CORE_CMD_LOAD_STATE;
    snprintf(req.state_path, sizeof(req.state_path), "%s", path);
    snprintf(req.rom_sha1, sizeof(req.rom_sha1), "%s", ctx->rom_sha1);
    if (!ipc_exchange(ctx, &req, &resp, err, errlen))
        return false;
    if (!resp.ok) {
        if (err && errlen)
            snprintf(err, errlen, "%s", resp.err[0] ? resp.err : "Could not load state");
        return false;
    }
    tje_core_reset_audio(ctx);
    return true;
}

const TjeFrameInfo *tje_core_frame(const TjeCore *ctx)
{
    static TjeFrameInfo info;
    if (!ctx || !ctx->loaded || !ctx->shm || !ctx->shm->frame_valid) {
        memset(&info, 0, sizeof(info));
        return &info;
    }
    info.width = ctx->shm->frame_w;
    info.height = ctx->shm->frame_h;
    info.pixels = ctx->shm->frame;
    info.pitch = ctx->shm->frame_w;
    info.valid = true;
    return &info;
}

double tje_core_fps(const TjeCore *ctx) { return ctx ? ctx->fps : 60.0; }
int tje_core_sample_rate(const TjeCore *ctx) { return ctx ? ctx->sample_rate : AUDIO_FREQ; }
uint64_t tje_core_frames_run(const TjeCore *ctx) { return ctx ? ctx->frames_run : 0; }

void tje_core_set_pad(TjeCore *ctx, int port, uint16_t joypad_mask)
{
    if (!ctx || port < 0 || port > 1)
        return;
    ctx->pad[port] = joypad_mask;
}

void tje_core_set_widescreen(TjeCore *ctx, bool enabled)
{
    if (!ctx)
        return;
    ctx->ws_requested = enabled;
}

bool tje_core_widescreen_requested(const TjeCore *ctx)
{
    return ctx ? ctx->ws_requested : false;
}

const uint8_t *tje_core_ram(const TjeCore *ctx, size_t *size)
{
    if (!ctx || !ctx->loaded || !ctx->shm) {
        if (size) *size = 0;
        return NULL;
    }
    if (size) *size = (size_t)(ctx->shm->ram_size > 0 ? ctx->shm->ram_size : 0);
    return ctx->shm->ram;
}

/* Native work RAM uses host little-endian native layout. */
uint8_t tje_ram_read8(const uint8_t *ram, uint16_t addr)
{
    if (!ram) return 0;
    return ram[addr & 0xFFFFu];
}

uint16_t tje_ram_read16(const uint8_t *ram, uint16_t addr)
{
    if (!ram) return 0;
    uint16_t v = 0;
    memcpy(&v, ram + (addr & 0xFFFFu), sizeof(v));
    return v;
}

uint32_t tje_ram_read32(const uint8_t *ram, uint16_t addr)
{
    if (!ram) return 0;
    uint32_t v = 0;
    memcpy(&v, ram + (addr & 0xFFFFu), sizeof(v));
    return v;
}

void tje_core_set_volume(TjeCore *ctx, float volume_0_1)
{
    if (!ctx)
        return;
    if (volume_0_1 < 0.0f) volume_0_1 = 0.0f;
    if (volume_0_1 > 1.0f) volume_0_1 = 1.0f;
    ctx->volume = volume_0_1;
    if (ctx->stream)
        SDL_SetAudioStreamGain(ctx->stream, volume_0_1);
}

void tje_core_reset_audio(TjeCore *ctx)
{
    if (!ctx || !ctx->ring_mutex)
        return;
    SDL_LockMutex(ctx->ring_mutex);
    ctx->ring_read = ctx->ring_write = ctx->ring_count = 0;
    SDL_UnlockMutex(ctx->ring_mutex);
    if (ctx->stream)
        SDL_ClearAudioStream(ctx->stream);
}

size_t tje_core_serialize_size(TjeCore *ctx)
{
    (void)ctx;
    return 0;
}

bool tje_core_serialize(TjeCore *ctx, void *data, size_t size)
{
    (void)ctx; (void)data; (void)size;
    return false;
}

bool tje_core_unserialize(TjeCore *ctx, const void *data, size_t size)
{
    (void)ctx; (void)data; (void)size;
    return false;
}

void tje_core_reset(TjeCore *ctx)
{
    (void)ctx;
}

bool tje_core_elevator_ride(const TjeCore *ctx)
{
    return ctx && ctx->loaded && ctx->shm && ctx->shm->elevator_ride != 0;
}

bool tje_core_scene_widescreen(const TjeCore *ctx)
{
    return ctx && ctx->loaded && ctx->shm && ctx->shm->scene_widescreen != 0;
}

void tje_core_set_display_widescreen(TjeCore *ctx, bool enabled)
{
    if (!ctx)
        return;
    ctx->display_widescreen = enabled;
}

void tje_core_set_display_side_by_side(TjeCore *ctx, bool enabled)
{
    if (!ctx)
        return;
    ctx->display_side_by_side = enabled;
}

void tje_core_set_display_netplay_view(TjeCore *ctx, bool solo_view, int view_player)
{
    if (!ctx)
        return;
    ctx->display_netplay_solo = solo_view;
    ctx->display_netplay_player = view_player ? 1 : 0;
}

static bool core_snapshot_request(TjeCore *ctx, uint32_t cmd, uint32_t slot,
                                  uint32_t tag, char *err, size_t errlen)
{
    if (err && errlen) err[0] = 0;
    if (!ctx || !ctx->loaded || !ctx->helper_started || !ctx->shm) {
        if (err && errlen) snprintf(err, errlen, "No game is loaded");
        return false;
    }
    if (slot >= TJE_IPC_SNAPSHOT_SLOTS) {
        if (err && errlen) snprintf(err, errlen, "Invalid snapshot slot");
        return false;
    }
    TjeCoreRequest req;
    TjeCoreResponse resp;
    memset(&req, 0, sizeof(req));
    req.type = cmd;
    req.snapshot_slot = (int32_t)slot;
    req.snapshot_tag = tag;
    if (!ipc_exchange(ctx, &req, &resp, err, errlen))
        return false;
    if (!resp.ok) {
        if (err && errlen)
            snprintf(err, errlen, "%s", resp.err[0] ? resp.err : "Snapshot command failed");
        return false;
    }
    return true;
}

bool tje_core_snapshot_save(TjeCore *ctx, uint32_t slot, uint32_t tag,
                            char *err, size_t errlen)
{
    return core_snapshot_request(ctx, TJE_CORE_CMD_SNAPSHOT_SAVE, slot, tag, err, errlen);
}

bool tje_core_snapshot_load(TjeCore *ctx, uint32_t slot, uint32_t tag,
                            char *err, size_t errlen)
{
    return core_snapshot_request(ctx, TJE_CORE_CMD_SNAPSHOT_LOAD, slot, tag, err, errlen);
}

bool tje_core_window_fullscreen(const TjeCore *ctx)
{
    if (!ctx || !ctx->loaded || !ctx->shm)
        return false;
    return ctx->shm->window_fullscreen != 0;
}
