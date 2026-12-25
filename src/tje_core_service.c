/* 32-bit native game-core service process.
 *
 * The decompiled game/layout/ROM-pointer ABI requires 32-bit pointers and
 * longs. This helper hosts that ABI in its own process and exposes frames,
 * audio, work RAM and core queries to the 64-bit frontend through a small
 * shared-memory region and pipe RPC. */
#include "tje_core_ipc.h"
#include "native/src/tje_native_core.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

static TjeCoreShm *g_shm = NULL;
static int g_suppress_audio = 0;

static int read_full(int fd, void *buf, size_t n)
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

static int write_full(int fd, const void *buf, size_t n)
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

static void service_audio_sink(const int16_t *samples, int frames, void *user)
{
    (void)user;
    if (!g_shm || !samples || frames <= 0 || g_suppress_audio)
        return;
    int have = g_shm->audio_frames;
    if (have < 0)
        have = 0;
    for (int i = 0; i < frames && have < TJE_IPC_MAX_AUDIO_FRAMES; ++i) {
        g_shm->audio[have * 2 + 0] = samples[i * 2 + 0];
        g_shm->audio[have * 2 + 1] = samples[i * 2 + 1];
        have++;
    }
    g_shm->audio_frames = have;
}

static void clear_status(TjeCoreShm *shm)
{
    shm->frame_w = 0;
    shm->frame_h = 0;
    shm->frame_valid = 0;
    shm->audio_frames = 0;
    shm->ram_size = 0;
    shm->window_fullscreen = 0;
    shm->elevator_ride = 0;
    shm->scene_widescreen = 0;
    memset(shm->audio, 0, sizeof(shm->audio));
}

static void set_error(TjeCoreResponse *resp, const char *msg)
{
    resp->ok = 0;
    snprintf(resp->err, sizeof(resp->err), "%s", msg ? msg : "Core error");
}

static void cmd_load(const TjeCoreRequest *req, TjeCoreResponse *resp)
{
    TjeCoreShm *shm = g_shm;
    if (shm->loaded) {
        tje_native_stop();
        shm->loaded = 0;
    }
    clear_status(shm);

    FILE *f = fopen(req->rom_path, "rb");
    if (!f) {
        char msg[256];
        snprintf(msg, sizeof(msg), "Cannot open ROM: %s", strerror(errno));
        set_error(resp, msg);
        return;
    }
    if (fseek(f, 0, SEEK_END) != 0) {
        fclose(f);
        set_error(resp, "Cannot seek ROM");
        return;
    }
    long sz = ftell(f);
    if (sz != 0x100000L) {
        fclose(f);
        set_error(resp, "Unsupported ROM size (expected 1 MiB)");
        return;
    }
    rewind(f);
    size_t rom_size = (size_t)sz;
    uint8_t *rom = (uint8_t *)malloc(rom_size);
    if (!rom) {
        fclose(f);
        set_error(resp, "Out of memory reading ROM");
        return;
    }
    if (fread(rom, 1, rom_size, f) != rom_size) {
        free(rom);
        fclose(f);
        set_error(resp, "Short read on ROM");
        return;
    }
    fclose(f);

    TjeNativeCallbacks cb;
    memset(&cb, 0, sizeof(cb));
    cb.audio_sink = service_audio_sink;
    cb.user = NULL;
    char err[256] = "";
    int rev = req->revision ? 1 : 0;
    if (!tje_native_start(rom, rom_size, rev, &cb, err, sizeof(err))) {
        free(rom);
        set_error(resp, err[0] ? err : "Native core failed to start");
        return;
    }
    free(rom);
    tje_native_set_display_widescreen(req->display_widescreen ? 1 : 0);
    tje_native_set_display_side_by_side(req->display_side_by_side ? 1 : 0);
    tje_native_set_netplay_view(req->display_netplay_solo ? 1 : 0,
                                req->display_netplay_player ? 1 : 0);
    shm->loaded = 1;
    shm->ram_size = (int32_t)TJE_IPC_RAM_SIZE;
    memset(shm->ram, 0, sizeof(shm->ram));
    resp->ok = 1;
}

static void cmd_unload(TjeCoreResponse *resp)
{
    if (g_shm->loaded) {
        tje_native_stop();
        g_shm->loaded = 0;
    }
    clear_status(g_shm);
    resp->ok = 1;
}

static void cmd_frame(const TjeCoreRequest *req, TjeCoreResponse *resp)
{
    TjeCoreShm *shm = g_shm;
    if (!shm->loaded) {
        set_error(resp, "Native core is not loaded");
        return;
    }
    shm->audio_frames = 0;
    tje_native_set_display_widescreen(req->display_widescreen ? 1 : 0);
    tje_native_set_display_side_by_side(req->display_side_by_side ? 1 : 0);
    tje_native_set_netplay_view(req->display_netplay_solo ? 1 : 0,
                                req->display_netplay_player ? 1 : 0);
    int old_suppress = g_suppress_audio;
    g_suppress_audio = req->replay ? 1 : 0;
    int frame_ok = tje_native_run_frame((uint16_t)req->pad0, (uint16_t)req->pad1,
                                        req->widescreen ? 1 : 0);
    g_suppress_audio = old_suppress;
    if (!frame_ok) {
        set_error(resp, "Native frame failed");
        return;
    }

    int w = 0, h = 0;
    const uint16_t *src = tje_native_frame(&w, &h);
    if (!src || w <= 0 || h <= 0 || w > TJE_IPC_MAX_FRAME_W || h > TJE_IPC_MAX_FRAME_H) {
        set_error(resp, "Invalid native frame size");
        return;
    }
    for (int y = 0; y < h; ++y)
        memcpy(shm->frame + (size_t)y * (size_t)w, src + (size_t)y * (size_t)w,
               (size_t)w * sizeof(uint16_t));
    shm->frame_w = w;
    shm->frame_h = h;
    shm->frame_valid = 1;

    size_t ramsize = 0;
    const uint8_t *ram = tje_native_ram(&ramsize);
    if (ram) {
        if (ramsize > TJE_IPC_RAM_SIZE)
            ramsize = TJE_IPC_RAM_SIZE;
        memcpy(shm->ram, ram, ramsize);
        shm->ram_size = (int32_t)ramsize;
    }
    shm->window_fullscreen = tje_native_window_fullscreen() ? 1 : 0;
    shm->elevator_ride = tje_native_elevator_ride_active() ? 1 : 0;
    shm->scene_widescreen = tje_native_scene_widescreen();
    resp->ok = 1;
}

static void copy_restored_status(TjeCoreShm *shm)
{
    shm->audio_frames = 0;
    int w = 0, h = 0;
    const uint16_t *src = tje_native_frame(&w, &h);
    if (src && w > 0 && h > 0 && w <= TJE_IPC_MAX_FRAME_W && h <= TJE_IPC_MAX_FRAME_H) {
        for (int y = 0; y < h; ++y)
            memcpy(shm->frame + (size_t)y * (size_t)w, src + (size_t)y * (size_t)w,
                   (size_t)w * sizeof(uint16_t));
        shm->frame_w = w;
        shm->frame_h = h;
        shm->frame_valid = 1;
    } else {
        shm->frame_w = 0;
        shm->frame_h = 0;
        shm->frame_valid = 0;
    }
    size_t ramsize = 0;
    const uint8_t *ram = tje_native_ram(&ramsize);
    if (ram) {
        if (ramsize > TJE_IPC_RAM_SIZE)
            ramsize = TJE_IPC_RAM_SIZE;
        memcpy(shm->ram, ram, ramsize);
        shm->ram_size = (int32_t)ramsize;
    }
    shm->window_fullscreen = tje_native_window_fullscreen() ? 1 : 0;
    shm->elevator_ride = tje_native_elevator_ride_active() ? 1 : 0;
    shm->scene_widescreen = tje_native_scene_widescreen();
}

static void cmd_snapshot_save(const TjeCoreRequest *req, TjeCoreResponse *resp)
{
    if (!g_shm->loaded) {
        set_error(resp, "Native core is not loaded");
        return;
    }
    char err[256] = "";
    if (!tje_native_snapshot_save((int)req->snapshot_slot, req->snapshot_tag,
                                  err, sizeof(err))) {
        set_error(resp, err[0] ? err : "Could not save rollback snapshot");
        return;
    }
    resp->ok = 1;
}

static void cmd_snapshot_load(const TjeCoreRequest *req, TjeCoreResponse *resp)
{
    if (!g_shm->loaded) {
        set_error(resp, "Native core is not loaded");
        return;
    }
    char err[256] = "";
    if (!tje_native_snapshot_load((int)req->snapshot_slot, req->snapshot_tag,
                                  err, sizeof(err))) {
        set_error(resp, err[0] ? err : "Could not load rollback snapshot");
        return;
    }
    copy_restored_status(g_shm);
    resp->ok = 1;
}

static void cmd_save_state(const TjeCoreRequest *req, TjeCoreResponse *resp)
{
    if (!g_shm->loaded) {
        set_error(resp, "Native core is not loaded");
        return;
    }
    char err[256] = "";
    if (!tje_native_save_state(req->state_path, req->rom_sha1, err, sizeof(err))) {
        set_error(resp, err[0] ? err : "Could not save state");
        return;
    }
    resp->ok = 1;
}

static void cmd_load_state(const TjeCoreRequest *req, TjeCoreResponse *resp)
{
    if (!g_shm->loaded) {
        set_error(resp, "Native core is not loaded");
        return;
    }
    char err[256] = "";
    if (!tje_native_load_state(req->state_path, req->rom_sha1, err, sizeof(err))) {
        set_error(resp, err[0] ? err : "Could not load state");
        return;
    }
    copy_restored_status(g_shm);
    resp->ok = 1;
}

int main(int argc, char **argv)
{
    if (argc < 4) {
        fprintf(stderr, "tje_core32: expected shm_fd req_fd resp_fd\n");
        return 2;
    }
    int shm_fd = atoi(argv[1]);
    int req_fd = atoi(argv[2]);
    int resp_fd = atoi(argv[3]);
    void *p = mmap(NULL, sizeof(TjeCoreShm), PROT_READ | PROT_WRITE, MAP_SHARED, shm_fd, 0);
    if (p == MAP_FAILED) {
        fprintf(stderr, "tje_core32: mmap failed: %s\n", strerror(errno));
        return 1;
    }
    g_shm = (TjeCoreShm *)p;
    if (g_shm->magic != TJE_CORE_SHM_MAGIC || g_shm->version != TJE_CORE_SHM_VERSION) {
        fprintf(stderr, "tje_core32: shared-memory protocol mismatch\n");
        munmap(p, sizeof(TjeCoreShm));
        return 1;
    }

    for (;;) {
        TjeCoreRequest req;
        TjeCoreResponse resp;
        memset(&resp, 0, sizeof(resp));
        if (!read_full(req_fd, &req, sizeof(req)))
            break;
        req.rom_path[TJE_IPC_ROM_PATH_MAX - 1] = 0;
        req.state_path[TJE_IPC_ROM_PATH_MAX - 1] = 0;
        req.rom_sha1[sizeof(req.rom_sha1) - 1] = 0;
        if (req.type == TJE_CORE_CMD_LOAD) {
            cmd_load(&req, &resp);
        } else if (req.type == TJE_CORE_CMD_UNLOAD) {
            cmd_unload(&resp);
        } else if (req.type == TJE_CORE_CMD_FRAME) {
            cmd_frame(&req, &resp);
        } else if (req.type == TJE_CORE_CMD_SAVE_STATE) {
            cmd_save_state(&req, &resp);
        } else if (req.type == TJE_CORE_CMD_LOAD_STATE) {
            cmd_load_state(&req, &resp);
        } else if (req.type == TJE_CORE_CMD_SNAPSHOT_SAVE) {
            cmd_snapshot_save(&req, &resp);
        } else if (req.type == TJE_CORE_CMD_SNAPSHOT_LOAD) {
            cmd_snapshot_load(&req, &resp);
        } else if (req.type == TJE_CORE_CMD_SHUTDOWN) {
            if (g_shm->loaded) {
                tje_native_stop();
                g_shm->loaded = 0;
            }
            clear_status(g_shm);
            resp.ok = 1;
            write_full(resp_fd, &resp, sizeof(resp));
            break;
        } else {
            set_error(&resp, "Unknown core command");
        }
        if (!write_full(resp_fd, &resp, sizeof(resp)))
            break;
    }

    if (g_shm->loaded) {
        tje_native_stop();
        g_shm->loaded = 0;
    }
    munmap(p, sizeof(TjeCoreShm));
    return 0;
}
