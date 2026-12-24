/* Save-state file serialization for the native game core.
 *
 * The decompiled game's state is split across work RAM, the converted ROM
 * data window (some assets are patched at runtime), the VDP, the native audio
 * driver, and the cooperative game thread's stack/context. This module writes
 * and reads those pieces; runtime.c owns the game-thread context switch. */
#include "tje_native_internal.h"
#include "native_meta.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define TJE_STATE_MAGIC "TJESTAT1"
#define TJE_STATE_VERSION 2u
#define TJE_STATE_RAM_SIZE 0x10000u
#define TJE_STATE_EXT_SIZE TJE_EXT_SIZE
#define TJE_STATE_DATA_SIZE 0x100000u
#define TJE_STATE_AUDIO_MAX (4u * 1024u * 1024u)
#define TJE_STATE_SHA_SIZE 64u

extern void tje_native_wait_frame(void);
extern int16_t *tje_native_audio_buffer(int *max_frames);
extern void ShowShipPieces();

static uint32_t state_code_tag(void)
{
    const uintptr_t words[] = {
        (uintptr_t)&tje_native_wait_frame,
        (uintptr_t)&tje_native_audio_buffer,
        (uintptr_t)&tje_vdp,
        (uintptr_t)&ShowShipPieces,
        (uintptr_t)sizeof(TjeVdp)
    };
    uint32_t h = 2166136261u;
    for (size_t i = 0; i < sizeof(words) / sizeof(words[0]); ++i) {
        uint32_t v = (uint32_t)words[i];
        for (int b = 0; b < 4; ++b) {
            h ^= (uint8_t)(v >> (b * 8));
            h *= 16777619u;
        }
    }
    return h;
}

static void state_err(char *err, size_t errlen, const char *msg)
{
    if (err && errlen)
        snprintf(err, errlen, "%s", msg ? msg : "Save-state error");
}

static int write_bytes(FILE *f, const void *p, size_t n)
{
    return n == 0 || fwrite(p, 1, n, f) == n;
}

static int write_u32(FILE *f, uint32_t v)
{
    uint8_t b[4];
    b[0] = (uint8_t)v;
    b[1] = (uint8_t)(v >> 8);
    b[2] = (uint8_t)(v >> 16);
    b[3] = (uint8_t)(v >> 24);
    return write_bytes(f, b, 4);
}

static int read_bytes(FILE *f, void *p, size_t n)
{
    return n == 0 || fread(p, 1, n, f) == n;
}

static int read_u32(FILE *f, uint32_t *out)
{
    uint8_t b[4];
    if (!read_bytes(f, b, 4))
        return 0;
    *out = (uint32_t)b[0] | ((uint32_t)b[1] << 8) |
           ((uint32_t)b[2] << 16) | ((uint32_t)b[3] << 24);
    return 1;
}

int tje_native_state_save(const char *path, const char *rom_sha1,
                          const void *uc_buf, size_t uc_size,
                          const void *stack_data, uint32_t stack_addr, uint32_t stack_size,
                          double audio_accum, int scene_wide,
                          char *err, size_t errlen)
{
    if (!path || !*path || !uc_buf || !stack_data || stack_size == 0) {
        state_err(err, errlen, "Invalid save-state arguments");
        return 0;
    }
    if (uc_size > 0x10000u || stack_size > 0x400000u) {
        state_err(err, errlen, "Save-state context is too large");
        return 0;
    }
    size_t audio_size = tje_audio_state_size();
    if (audio_size == 0 || audio_size > TJE_STATE_AUDIO_MAX) {
        state_err(err, errlen, "Invalid audio state size");
        return 0;
    }

    char tmp[1200];
    if (snprintf(tmp, sizeof(tmp), "%s.tmp", path) >= (int)sizeof(tmp)) {
        state_err(err, errlen, "Save-state path is too long");
        return 0;
    }
    FILE *f = fopen(tmp, "wb");
    if (!f) {
        state_err(err, errlen, "Could not create save-state file");
        return 0;
    }
    uint8_t *audio = (uint8_t *)malloc(audio_size);
    if (!audio) {
        fclose(f);
        remove(tmp);
        state_err(err, errlen, "Out of memory saving audio state");
        return 0;
    }
    tje_audio_save_state(audio);

    char sha[TJE_STATE_SHA_SIZE];
    memset(sha, 0, sizeof(sha));
    if (rom_sha1)
        snprintf(sha, sizeof(sha), "%s", rom_sha1);

    int ok = 1;
    ok = ok && write_bytes(f, TJE_STATE_MAGIC, 8);
    ok = ok && write_u32(f, TJE_STATE_VERSION);
    ok = ok && write_u32(f, (uint32_t)sizeof(void *));
    ok = ok && write_u32(f, state_code_tag());
    ok = ok && write_bytes(f, sha, sizeof(sha));
    ok = ok && write_u32(f, TJE_STATE_RAM_SIZE);
    ok = ok && write_u32(f, TJE_STATE_DATA_SIZE);
    ok = ok && write_u32(f, TJE_STATE_EXT_SIZE);
    ok = ok && write_u32(f, (uint32_t)sizeof(TjeVdp));
    ok = ok && write_u32(f, (uint32_t)audio_size);
    ok = ok && write_bytes(f, (const void *)(uintptr_t)TJE_RAM_BASE, TJE_STATE_RAM_SIZE);
    ok = ok && write_bytes(f, (const void *)(uintptr_t)TJE_DATA_BASE, TJE_STATE_DATA_SIZE);
    ok = ok && write_bytes(f, (const void *)(uintptr_t)TJE_EXT_BASE, TJE_STATE_EXT_SIZE);
    ok = ok && write_bytes(f, &tje_vdp, sizeof(TjeVdp));
    ok = ok && write_bytes(f, audio, audio_size);
    ok = ok && write_bytes(f, &audio_accum, sizeof(audio_accum));
    ok = ok && write_u32(f, (uint32_t)scene_wide);
    ok = ok && write_u32(f, (uint32_t)uc_size);
    ok = ok && write_bytes(f, uc_buf, uc_size);
    ok = ok && write_u32(f, stack_addr);
    ok = ok && write_u32(f, stack_size);
    ok = ok && write_bytes(f, stack_data, stack_size);

    free(audio);
    if (fclose(f) != 0)
        ok = 0;
    if (!ok) {
        remove(tmp);
        state_err(err, errlen, "Could not write save-state file");
        return 0;
    }
    remove(path);
    if (rename(tmp, path) != 0) {
        remove(tmp);
        state_err(err, errlen, "Could not finalize save-state file");
        return 0;
    }
    return 1;
}

int tje_native_state_load(const char *path, const char *rom_sha1,
                          void *uc_buf, size_t uc_size,
                          uint8_t **stack_data_out, uint32_t *stack_addr_out,
                          uint32_t *stack_size_out, double *audio_accum_out,
                          int *scene_wide_out,
                          uint32_t stack_base, uint32_t stack_top,
                          char *err, size_t errlen)
{
    if (!path || !*path || !uc_buf || !stack_data_out || !stack_addr_out ||
        !stack_size_out || !audio_accum_out || !scene_wide_out) {
        state_err(err, errlen, "Invalid load-state arguments");
        return 0;
    }
    FILE *f = fopen(path, "rb");
    if (!f) {
        state_err(err, errlen, "Save-state file not found");
        return 0;
    }
    char magic[8];
    uint32_t version = 0, arch = 0, code_tag = 0, ram_size = 0, data_size = 0;
    uint32_t ext_size = 0;
    uint32_t vdp_size = 0, audio_size = 0, scene = 0, file_uc_size = 0;
    uint32_t stack_addr = 0, stack_size = 0;
    double audio_accum = 0.0;
    char sha[TJE_STATE_SHA_SIZE];
    uint8_t *ram = NULL, *data = NULL, *ext = NULL, *vdp = NULL, *audio = NULL;
    uint8_t *uc_tmp = NULL, *stack_tmp = NULL;
    int ok = 1;

    ok = ok && read_bytes(f, magic, 8) && memcmp(magic, TJE_STATE_MAGIC, 8) == 0;
    ok = ok && read_u32(f, &version) && version == TJE_STATE_VERSION;
    ok = ok && read_u32(f, &arch) && arch == (uint32_t)sizeof(void *);
    ok = ok && read_u32(f, &code_tag) && code_tag == state_code_tag();
    ok = ok && read_bytes(f, sha, sizeof(sha));
    if (ok) {
        sha[sizeof(sha) - 1] = 0;
        if (!rom_sha1 || strcmp(sha, rom_sha1) != 0) {
            state_err(err, errlen, "Save state belongs to a different ROM");
            ok = 0;
        }
    }
    ok = ok && read_u32(f, &ram_size) && ram_size == TJE_STATE_RAM_SIZE;
    ok = ok && read_u32(f, &data_size) && data_size == TJE_STATE_DATA_SIZE;
    ok = ok && read_u32(f, &ext_size) && ext_size == TJE_STATE_EXT_SIZE;
    ok = ok && read_u32(f, &vdp_size) && vdp_size == (uint32_t)sizeof(TjeVdp);
    ok = ok && read_u32(f, &audio_size) && audio_size > 0 && audio_size <= TJE_STATE_AUDIO_MAX;
    if (ok) {
        ram = (uint8_t *)malloc(ram_size);
        data = (uint8_t *)malloc(data_size);
        ext = (uint8_t *)malloc(ext_size);
        vdp = (uint8_t *)malloc(vdp_size);
        audio = (uint8_t *)malloc(audio_size);
        if (!ram || !data || !ext || !vdp || !audio)
            ok = 0;
    }
    ok = ok && read_bytes(f, ram, ram_size);
    ok = ok && read_bytes(f, data, data_size);
    ok = ok && read_bytes(f, ext, ext_size);
    ok = ok && read_bytes(f, vdp, vdp_size);
    ok = ok && read_bytes(f, audio, audio_size);
    ok = ok && read_bytes(f, &audio_accum, sizeof(audio_accum));
    ok = ok && read_u32(f, &scene);
    ok = ok && read_u32(f, &file_uc_size) && file_uc_size == (uint32_t)uc_size;
    if (ok) {
        uc_tmp = (uint8_t *)malloc(file_uc_size);
        if (!uc_tmp)
            ok = 0;
    }
    ok = ok && read_bytes(f, uc_tmp, file_uc_size);
    ok = ok && read_u32(f, &stack_addr);
    ok = ok && read_u32(f, &stack_size);
    if (ok) {
        if (stack_size == 0 || stack_addr < stack_base ||
            (uint64_t)stack_addr + (uint64_t)stack_size > (uint64_t)stack_top)
            ok = 0;
    }
    if (ok) {
        stack_tmp = (uint8_t *)malloc(stack_size);
        if (!stack_tmp)
            ok = 0;
    }
    ok = ok && read_bytes(f, stack_tmp, stack_size);
    if (ok && fgetc(f) != EOF)
        ok = 0;
    fclose(f);

    if (!ok) {
        free(ram); free(data); free(ext); free(vdp); free(audio);
        free(uc_tmp); free(stack_tmp);
        state_err(err, errlen, "Invalid or corrupt save-state file");
        return 0;
    }

    if (!tje_audio_load_state(audio, audio_size)) {
        free(ram); free(data); free(ext); free(vdp); free(audio);
        free(uc_tmp); free(stack_tmp);
        state_err(err, errlen, "Save-state audio data is invalid");
        return 0;
    }
    memcpy((void *)(uintptr_t)TJE_RAM_BASE, ram, ram_size);
    memcpy((void *)(uintptr_t)TJE_DATA_BASE, data, data_size);
    memcpy((void *)(uintptr_t)TJE_EXT_BASE, ext, ext_size);
    memcpy(&tje_vdp, vdp, sizeof(TjeVdp));
    tje_vdp_scene_widescreen_set((int)scene);
    memcpy(uc_buf, uc_tmp, file_uc_size);
    *stack_data_out = stack_tmp;
    *stack_addr_out = stack_addr;
    *stack_size_out = stack_size;
    *audio_accum_out = audio_accum;
    *scene_wide_out = (int)scene;

    free(ram); free(data); free(ext); free(vdp); free(audio); free(uc_tmp);
    return 1;
}

/* ------------------------------------------------------------------------- */
/* In-memory rollback snapshots                                               */
/* ------------------------------------------------------------------------- */

typedef struct {
    int valid;
    uint32_t tag;
    uint8_t *ram;
    size_t ram_cap;
    uint8_t *data;
    size_t data_cap;
    uint8_t *ext;
    size_t ext_cap;
    uint8_t *vdp;
    size_t vdp_cap;
    uint8_t *audio;
    size_t audio_size;
    size_t audio_cap;
    uint8_t *stack;
    size_t stack_cap;
    uint32_t stack_addr;
    uint32_t stack_size;
    uint8_t *uc;
    size_t uc_size;
    size_t uc_cap;
    double audio_accum;
    int scene;
} TjeMemSnapshot;

static TjeMemSnapshot g_snapshots[TJE_SNAPSHOT_SLOTS];

static int snap_ensure(uint8_t **ptr, size_t *cap, size_t need)
{
    if (*cap >= need && *ptr)
        return 1;
    uint8_t *p = (uint8_t *)realloc(*ptr, need);
    if (!p)
        return 0;
    *ptr = p;
    *cap = need;
    return 1;
}

void tje_snapshot_clear(void)
{
    for (int i = 0; i < TJE_SNAPSHOT_SLOTS; ++i) {
        g_snapshots[i].valid = 0;
        g_snapshots[i].tag = 0;
    }
}

int tje_snapshot_store(int slot, uint32_t tag,
                       const void *uc_buf, size_t uc_size,
                       const void *stack_data, uint32_t stack_addr, uint32_t stack_size,
                       double audio_accum, int scene_wide,
                       char *err, size_t errlen)
{
    if (slot < 0 || slot >= TJE_SNAPSHOT_SLOTS || !uc_buf || uc_size == 0 ||
        uc_size > 0x10000u || !stack_data || stack_size == 0 ||
        stack_size > 0x400000u) {
        state_err(err, errlen, "Invalid snapshot arguments");
        return 0;
    }
    size_t audio_size = tje_audio_state_size();
    if (audio_size == 0 || audio_size > TJE_STATE_AUDIO_MAX) {
        state_err(err, errlen, "Invalid audio state size");
        return 0;
    }
    TjeMemSnapshot *s = &g_snapshots[slot];
    if (!snap_ensure(&s->ram, &s->ram_cap, TJE_STATE_RAM_SIZE) ||
        !snap_ensure(&s->data, &s->data_cap, TJE_STATE_DATA_SIZE) ||
        !snap_ensure(&s->ext, &s->ext_cap, TJE_STATE_EXT_SIZE) ||
        !snap_ensure(&s->vdp, &s->vdp_cap, sizeof(TjeVdp)) ||
        !snap_ensure(&s->audio, &s->audio_cap, audio_size) ||
        !snap_ensure(&s->stack, &s->stack_cap, stack_size) ||
        !snap_ensure(&s->uc, &s->uc_cap, uc_size)) {
        s->valid = 0;
        state_err(err, errlen, "Out of memory for rollback snapshot");
        return 0;
    }
    s->valid = 0;
    memcpy(s->ram, (const void *)(uintptr_t)TJE_RAM_BASE, TJE_STATE_RAM_SIZE);
    memcpy(s->data, (const void *)(uintptr_t)TJE_DATA_BASE, TJE_STATE_DATA_SIZE);
    memcpy(s->ext, (const void *)(uintptr_t)TJE_EXT_BASE, TJE_STATE_EXT_SIZE);
    memcpy(s->vdp, &tje_vdp, sizeof(TjeVdp));
    tje_audio_save_state(s->audio);
    s->audio_size = audio_size;
    memcpy(s->stack, stack_data, stack_size);
    s->stack_addr = stack_addr;
    s->stack_size = stack_size;
    memcpy(s->uc, uc_buf, uc_size);
    s->uc_size = uc_size;
    s->audio_accum = audio_accum;
    s->scene = scene_wide;
    s->tag = tag;
    s->valid = 1;
    return 1;
}

int tje_snapshot_restore(int slot, uint32_t tag,
                         void *uc_buf, size_t uc_size,
                         uint8_t **stack_data_out, uint32_t *stack_addr_out,
                         uint32_t *stack_size_out, double *audio_accum_out,
                         int *scene_wide_out,
                         uint32_t stack_base, uint32_t stack_top,
                         char *err, size_t errlen)
{
    if (slot < 0 || slot >= TJE_SNAPSHOT_SLOTS || !uc_buf || !stack_data_out ||
        !stack_addr_out || !stack_size_out || !audio_accum_out || !scene_wide_out) {
        state_err(err, errlen, "Invalid snapshot restore arguments");
        return 0;
    }
    TjeMemSnapshot *s = &g_snapshots[slot];
    if (!s->valid || s->tag != tag || s->uc_size != uc_size ||
        s->audio_size == 0 || s->audio_size > TJE_STATE_AUDIO_MAX ||
        s->audio_size != tje_audio_state_size() || s->stack_size == 0 ||
        s->stack_addr < stack_base ||
        (uint64_t)s->stack_addr + (uint64_t)s->stack_size > (uint64_t)stack_top) {
        state_err(err, errlen, "Rollback snapshot is missing or incompatible");
        return 0;
    }
    uint8_t *stack_tmp = (uint8_t *)malloc(s->stack_size);
    if (!stack_tmp) {
        state_err(err, errlen, "Out of memory restoring rollback snapshot");
        return 0;
    }
    memcpy(stack_tmp, s->stack, s->stack_size);
    if (!tje_audio_load_state(s->audio, s->audio_size)) {
        free(stack_tmp);
        state_err(err, errlen, "Rollback snapshot audio state is invalid");
        return 0;
    }
    memcpy((void *)(uintptr_t)TJE_RAM_BASE, s->ram, TJE_STATE_RAM_SIZE);
    memcpy((void *)(uintptr_t)TJE_DATA_BASE, s->data, TJE_STATE_DATA_SIZE);
    memcpy((void *)(uintptr_t)TJE_EXT_BASE, s->ext, TJE_STATE_EXT_SIZE);
    memcpy(&tje_vdp, s->vdp, sizeof(TjeVdp));
    tje_vdp_scene_widescreen_set(s->scene);
    memcpy(uc_buf, s->uc, s->uc_size);
    *stack_data_out = stack_tmp;
    *stack_addr_out = s->stack_addr;
    *stack_size_out = s->stack_size;
    *audio_accum_out = s->audio_accum;
    *scene_wide_out = s->scene;
    return 1;
}
