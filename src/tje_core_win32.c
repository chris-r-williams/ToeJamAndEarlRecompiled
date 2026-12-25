/* Windows/native direct TjeCore wrapper: 32-bit Windows build links the
 * decompiled game code and frontend directly in one i386 PE process. */
#include "tje_core.h"
#include "native/src/tje_native_core.h"
#include "rom.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define AUDIO_FREQ 48000
#define AUDIO_RING_FRAMES 65536
#define MAX_FRAME_W 424
#define MAX_FRAME_H 224

struct TjeCore {
    bool loaded;

    uint16_t pad[2];
    bool ws_requested;
    bool display_widescreen;
    bool display_side_by_side;
    bool display_netplay_solo;
    int display_netplay_player;

    uint16_t *frame_buf;
    int frame_w;
    int frame_h;
    bool frame_valid;

    uint8_t *ram;
    size_t ram_size;
    double fps;
    int sample_rate;
    uint64_t frames_run;

    SDL_AudioStream *stream;
    SDL_Mutex *ring_mutex;
    int16_t *ring;
    uint32_t ring_read;
    uint32_t ring_write;
    uint32_t ring_count;
    float volume;
    bool audio_ok;
    bool replay;
    char rom_sha1[64];
};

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

static void native_audio_sink(const int16_t *samples, int frames, void *user)
{
    TjeCore *ctx = (TjeCore *)user;
    if (!ctx || !samples || !ctx->ring_mutex || !ctx->ring || frames <= 0 || ctx->replay)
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
    ctx->ring_mutex = SDL_CreateMutex();
    ctx->ring = (int16_t *)calloc(AUDIO_RING_FRAMES, 2 * sizeof(int16_t));
    ctx->frame_buf = (uint16_t *)calloc((size_t)MAX_FRAME_W * MAX_FRAME_H, sizeof(uint16_t));
    if (!ctx->ring_mutex || !ctx->ring || !ctx->frame_buf) {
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
    return ctx;
}

void tje_core_destroy(TjeCore *ctx)
{
    if (!ctx)
        return;
    if (ctx->loaded)
        tje_native_stop();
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
    free(ctx->frame_buf);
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
    if (ctx->loaded) {
        tje_native_stop();
        ctx->loaded = false;
    }
    ctx->frame_valid = false;
    ctx->frames_run = 0;
    ctx->ram = NULL;
    ctx->ram_size = 0;
    ctx->rom_sha1[0] = 0;
    tje_core_reset_audio(ctx);

    TjeRomInfo info;
    if (!tje_rom_identify(rom_path, &info)) {
        if (err && errlen) snprintf(err, errlen, "%s", info.err[0] ? info.err : "Invalid ROM");
        return false;
    }
    uint8_t *data = NULL;
    size_t size = 0;
    if (!tje_rom_read_file(rom_path, &data, &size, err, errlen))
        return false;
    TjeNativeCallbacks cb;
    memset(&cb, 0, sizeof(cb));
    cb.audio_sink = native_audio_sink;
    cb.user = ctx;
    int rev = (info.rev_index == 0) ? 0 : 1;
    if (!tje_native_start(data, size, rev, &cb, err, errlen)) {
        free(data);
        return false;
    }
    free(data);
    ctx->loaded = true;
    ctx->pad[0] = ctx->pad[1] = 0;
    ctx->ws_requested = false;
    ctx->ram = tje_native_ram(&ctx->ram_size);
    snprintf(ctx->rom_sha1, sizeof(ctx->rom_sha1), "%s", info.sha1);
    return true;
}

void tje_core_unload_rom(TjeCore *ctx)
{
    if (!ctx)
        return;
    if (ctx->loaded) {
        tje_native_stop();
        ctx->loaded = false;
    }
    ctx->ram = NULL;
    ctx->ram_size = 0;
    ctx->frame_valid = false;
    ctx->rom_sha1[0] = 0;
    tje_core_reset_audio(ctx);
}

bool tje_core_is_loaded(const TjeCore *ctx)
{
    return ctx && ctx->loaded;
}

static uint16_t retro_to_game_mask(uint16_t m)
{
    uint16_t g = 0;
    if (m & (1u << 4)) g |= 0x01;
    if (m & (1u << 5)) g |= 0x02;
    if (m & (1u << 6)) g |= 0x04;
    if (m & (1u << 7)) g |= 0x08;
    if (m & (1u << 0)) g |= 0x10;
    if (m & (1u << 8)) g |= 0x20;
    if (m & (1u << 1)) g |= 0x40;
    if (m & (1u << 3)) g |= 0x80;
    return g;
}

void tje_core_run_frame(TjeCore *ctx)
{
    if (!ctx || !ctx->loaded)
        return;
    uint16_t p0 = retro_to_game_mask(ctx->pad[0]);
    uint16_t p1 = retro_to_game_mask(ctx->pad[1]);
    if (!tje_native_run_frame(p0, p1, ctx->ws_requested ? 1 : 0))
        return;
    int w = 0, h = 0;
    const uint16_t *src = tje_native_frame(&w, &h);
    if (w > MAX_FRAME_W) w = MAX_FRAME_W;
    if (h > MAX_FRAME_H) h = MAX_FRAME_H;
    if (src && w > 0 && h > 0) {
        for (int y = 0; y < h; ++y)
            memcpy(ctx->frame_buf + (size_t)y * (size_t)w,
                   src + (size_t)y * (size_t)w,
                   (size_t)w * sizeof(uint16_t));
        ctx->frame_w = w;
        ctx->frame_h = h;
        ctx->frame_valid = true;
    }
    ctx->frames_run++;
}

void tje_core_run_frame_replay(TjeCore *ctx)
{
    if (!ctx)
        return;
    bool old = ctx->replay;
    ctx->replay = true;
    tje_core_run_frame(ctx);
    ctx->replay = old;
}

bool tje_core_save_state(TjeCore *ctx, const char *path, char *err, size_t errlen)
{
    if (err && errlen) err[0] = 0;
    if (!ctx || !ctx->loaded) {
        if (err && errlen) snprintf(err, errlen, "No game is loaded");
        return false;
    }
    if (!path || !*path) {
        if (err && errlen) snprintf(err, errlen, "Invalid save-state path");
        return false;
    }
    return tje_native_save_state(path, ctx->rom_sha1, err, errlen) != 0;
}

bool tje_core_load_state(TjeCore *ctx, const char *path, char *err, size_t errlen)
{
    if (err && errlen) err[0] = 0;
    if (!ctx || !ctx->loaded) {
        if (err && errlen) snprintf(err, errlen, "No game is loaded");
        return false;
    }
    if (!path || !*path) {
        if (err && errlen) snprintf(err, errlen, "Invalid save-state path");
        return false;
    }
    if (!tje_native_load_state(path, ctx->rom_sha1, err, errlen))
        return false;
    tje_core_reset_audio(ctx);
    return true;
}

bool tje_core_snapshot_save(TjeCore *ctx, uint32_t slot, uint32_t tag,
                            char *err, size_t errlen)
{
    if (err && errlen) err[0] = 0;
    if (!ctx || !ctx->loaded) {
        if (err && errlen) snprintf(err, errlen, "No game is loaded");
        return false;
    }
    if (slot >= TJE_CORE_SNAPSHOT_SLOTS) {
        if (err && errlen) snprintf(err, errlen, "Invalid snapshot slot");
        return false;
    }
    return tje_native_snapshot_save((int)slot, tag, err, errlen) != 0;
}

bool tje_core_snapshot_load(TjeCore *ctx, uint32_t slot, uint32_t tag,
                            char *err, size_t errlen)
{
    if (err && errlen) err[0] = 0;
    if (!ctx || !ctx->loaded) {
        if (err && errlen) snprintf(err, errlen, "No game is loaded");
        return false;
    }
    if (slot >= TJE_CORE_SNAPSHOT_SLOTS) {
        if (err && errlen) snprintf(err, errlen, "Invalid snapshot slot");
        return false;
    }
    return tje_native_snapshot_load((int)slot, tag, err, errlen) != 0;
}

const TjeFrameInfo *tje_core_frame(const TjeCore *ctx)
{
    static TjeFrameInfo info;
    if (!ctx || !ctx->frame_valid || !ctx->frame_buf) {
        memset(&info, 0, sizeof(info));
        return &info;
    }
    info.width = ctx->frame_w;
    info.height = ctx->frame_h;
    info.pixels = ctx->frame_buf;
    info.pitch = ctx->frame_w;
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
    if (size) *size = ctx ? ctx->ram_size : 0;
    return ctx ? ctx->ram : NULL;
}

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
    return ctx && ctx->loaded && tje_native_elevator_ride_active();
}

bool tje_core_scene_widescreen(const TjeCore *ctx)
{
    return ctx && ctx->loaded && tje_native_scene_widescreen() != 0;
}

void tje_core_set_display_widescreen(TjeCore *ctx, bool enabled)
{
    if (!ctx) return;
    ctx->display_widescreen = enabled;
    tje_native_set_display_widescreen(enabled ? 1 : 0);
}

void tje_core_set_display_side_by_side(TjeCore *ctx, bool enabled)
{
    if (!ctx) return;
    ctx->display_side_by_side = enabled;
    tje_native_set_display_side_by_side(enabled ? 1 : 0);
}

void tje_core_set_display_netplay_view(TjeCore *ctx, bool solo_view, int view_player)
{
    if (!ctx) return;
    ctx->display_netplay_solo = solo_view;
    ctx->display_netplay_player = view_player ? 1 : 0;
    tje_native_set_netplay_view(solo_view ? 1 : 0, view_player ? 1 : 0);
}

bool tje_core_window_fullscreen(const TjeCore *ctx)
{
    if (!ctx || !ctx->loaded)
        return false;
    return tje_native_window_fullscreen() != 0;
}
