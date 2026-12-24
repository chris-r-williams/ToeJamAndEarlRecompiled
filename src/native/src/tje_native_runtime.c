#define _GNU_SOURCE
/* Native runtime: memory map, ROM data conversion/relocation, frame pump. */
#include "tje_native_core.h"
#include "tje_native_internal.h"
#include "tje_native_hw.h"
#include "native_meta.h"

#include <errno.h>
#include <pthread.h>
#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <windows.h>
#else
#include <sys/mman.h>
#include <ucontext.h>
#endif

extern void VDPInitialisation(void);
extern void HandleVBlank(void);
extern int tje_irq_enabled;

uint16_t tje_native_input_pads[2];

static pthread_t g_thread;
static int g_started = 0;
static pthread_mutex_t g_mtx = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_cv = PTHREAD_COND_INITIALIZER;
static unsigned g_permits = 0;
static uint64_t g_completed = 0;
static int g_quit = 0;
static int g_game_exited = 0;
static int g_game_ready = 0;
static uint16_t g_pending_pad0 = 0, g_pending_pad1 = 0;
static int g_pending_wide = 0;
static TjeNativeCallbacks g_cb;
static int g_revision = 1;
static const TjeRevisionMeta *g_meta = NULL;
static jmp_buf g_reset_env;
static int g_reset_active = 0;
static double g_audio_accum = 0.0;
static int16_t g_audio_buf[4096 * 2];

static uint8_t *g_data_base = NULL;
static uint8_t *g_ram_base = NULL;
static uint8_t *g_ext_base = NULL;

static const TjeRevisionMeta *g_ptr_meta = NULL;
static const TjeRevisionMeta *g_conv_meta = NULL;
static int g_rev00_canon = 0;

/* Save-state game-thread context and command handshake. */
#define TJE_STATE_PATH_MAX 1024
#define TJE_STATE_SHA_MAX 64
enum {
    TJE_STATE_CMD_NONE = 0,
    TJE_STATE_CMD_SAVE = 1,
    TJE_STATE_CMD_LOAD = 2,
    TJE_STATE_CMD_SAVE_SNAPSHOT = 3,
    TJE_STATE_CMD_LOAD_SNAPSHOT = 4
};
static int g_state_cmd = TJE_STATE_CMD_NONE;
static int g_state_cmd_done = 0;
static int g_state_cmd_result = 0;
static char g_state_cmd_err[256];
static char g_state_cmd_path[TJE_STATE_PATH_MAX];
static char g_state_cmd_sha1[TJE_STATE_SHA_MAX];
static int g_state_cmd_slot = 0;
static uint32_t g_state_cmd_tag = 0;

static void tje_state_finish_command(int result, const char *err)
{
    pthread_mutex_lock(&g_mtx);
    g_state_cmd_result = result;
    if (err && *err)
        snprintf(g_state_cmd_err, sizeof(g_state_cmd_err), "%s", err);
    else
        g_state_cmd_err[0] = 0;
    g_state_cmd_done = 1;
    pthread_cond_broadcast(&g_cv);
    pthread_mutex_unlock(&g_mtx);
}

#define TJE_GAME_STACK_SIZE 1048576
#define TJE_RESTORE_STACK_SIZE 131072
static uint8_t g_game_stack[TJE_GAME_STACK_SIZE] __attribute__((aligned(16)));
void *tje_game_stack_limit = NULL;
static uint8_t g_restore_stack[TJE_RESTORE_STACK_SIZE]
    __attribute__((used, aligned(16)));
static uint8_t *g_restore_stack_data = NULL;
static uint32_t g_restore_stack_addr = 0;
static uint32_t g_restore_stack_size = 0;

#ifndef _WIN32
static ucontext_t g_state_uc;

static void tje_state_restore_trampoline(void)
{
    if (g_restore_stack_data && g_restore_stack_size)
        memcpy((void *)(uintptr_t)g_restore_stack_addr, g_restore_stack_data,
               g_restore_stack_size);
    free(g_restore_stack_data);
    g_restore_stack_data = NULL;
    g_state_uc.uc_mcontext.gregs[REG_EAX] = 1;
    g_state_uc.uc_mcontext.fpregs = &g_state_uc.__fpregs_mem;
    {
        unsigned short seg;
        __asm__ volatile("movw %%gs,%0" : "=r"(seg));
        g_state_uc.uc_mcontext.gregs[REG_GS] = seg;
        __asm__ volatile("movw %%fs,%0" : "=r"(seg));
        g_state_uc.uc_mcontext.gregs[REG_FS] = seg;
        __asm__ volatile("movw %%es,%0" : "=r"(seg));
        g_state_uc.uc_mcontext.gregs[REG_ES] = seg;
        __asm__ volatile("movw %%ds,%0" : "=r"(seg));
        g_state_uc.uc_mcontext.gregs[REG_DS] = seg;
    }
    setcontext(&g_state_uc);
}

static void tje_state_switch_to_restore(void)
{
    ucontext_t tmp;
    if (getcontext(&tmp) != 0)
        return;
    tmp.uc_stack.ss_sp = g_restore_stack;
    tmp.uc_stack.ss_size = sizeof(g_restore_stack);
    tmp.uc_stack.ss_flags = 0;
    tmp.uc_link = NULL;
    makecontext(&tmp, tje_state_restore_trampoline, 0);
    setcontext(&tmp);
}
#else
/* Win32 build (i686): the decompiled game still runs on its own cooperative
 * thread, but winpthreads has no ucontext implementation. Save/restore the
 * cdecl continuation with a tiny context switch and copy the snapshot back
 * while executing on a separate static restore stack. The fixed PE image base
 * (--disable-dynamicbase) keeps g_game_stack addresses identical across runs,
 * so persistent save states can be loaded in a fresh process. */
typedef struct {
    uint32_t esp;
    uint32_t eip;
    uint32_t ebp;
    uint32_t ebx;
    uint32_t esi;
    uint32_t edi;
    uint32_t eflags;
} TjeWinContext;

static TjeWinContext g_win_state_ctx;
static volatile uint32_t g_win_teb_stack_base = 0;
static volatile uint32_t g_win_teb_stack_limit = 0;

/* Capture cdecl callee-saved state and return address; returns 0 initially
 * and 1 when resumed through tje_win_ctx_restore. */
static int __attribute__((naked, noinline, returns_twice, used))
tje_win_ctx_capture(TjeWinContext *ctx)
{
    __asm__ volatile(
        "movl 4(%esp), %ecx\n\t"
        "leal 4(%esp), %edx\n\t"
        "movl %edx, 0(%ecx)\n\t"
        "movl 0(%esp), %edx\n\t"
        "movl %edx, 4(%ecx)\n\t"
        "movl %ebp, 8(%ecx)\n\t"
        "movl %ebx, 12(%ecx)\n\t"
        "movl %esi, 16(%ecx)\n\t"
        "movl %edi, 20(%ecx)\n\t"
        "pushfl\n\t"
        "popl %edx\n\t"
        "movl %edx, 24(%ecx)\n\t"
        "xorl %eax, %eax\n\t"
        "ret\n\t"
    );
}

static void __attribute__((naked, noinline, noreturn, used))
tje_win_ctx_restore(const TjeWinContext *ctx, int value)
{
    __asm__ volatile(
        "movl 4(%esp), %ecx\n\t"
        "movl 8(%esp), %eax\n\t"
        "movl 4(%ecx), %edx\n\t"
        "pushl 24(%ecx)\n\t"
        "popfl\n\t"
        "movl 0(%ecx), %esp\n\t"
        "movl 8(%ecx), %ebp\n\t"
        "movl 12(%ecx), %ebx\n\t"
        "movl 16(%ecx), %esi\n\t"
        "movl 20(%ecx), %edi\n\t"
        "jmp *%edx\n\t"
    );
}

static void __attribute__((used, noinline, noreturn))
tje_state_restore_trampoline_win(void)
{
    if (g_restore_stack_data && g_restore_stack_size)
        memcpy((void *)(uintptr_t)g_restore_stack_addr, g_restore_stack_data,
               g_restore_stack_size);
    free(g_restore_stack_data);
    g_restore_stack_data = NULL;
    g_restore_stack_size = 0;
    tje_win_ctx_restore(&g_win_state_ctx, 1);
}

static void __attribute__((naked, noinline, noreturn, used))
tje_state_switch_to_restore(void)
{
    __asm__ volatile(
        "movl $_g_restore_stack + 131072, %esp\n\t"
        "call _tje_state_restore_trampoline_win\n\t"
        "ud2\n\t"
    );
}
#endif

static int tje_state_request_ex(int cmd, const char *path, const char *rom_sha1,
                                int slot, uint32_t tag, char *err, size_t errlen)
{
    if (err && errlen) err[0] = 0;
    if (!g_started) {
        if (err && errlen) snprintf(err, errlen, "Game core is not started");
        return 0;
    }
    int needs_path = (cmd == TJE_STATE_CMD_SAVE || cmd == TJE_STATE_CMD_LOAD);
    if (needs_path && (!path || !*path)) {
        if (err && errlen) snprintf(err, errlen, "Invalid save-state path");
        return 0;
    }
    if (!needs_path && (slot < 0 || slot >= TJE_SNAPSHOT_SLOTS)) {
        if (err && errlen) snprintf(err, errlen, "Invalid snapshot slot");
        return 0;
    }
    pthread_mutex_lock(&g_mtx);
    while (g_state_cmd != TJE_STATE_CMD_NONE && !g_quit)
        pthread_cond_wait(&g_cv, &g_mtx);
    if (g_quit) {
        pthread_mutex_unlock(&g_mtx);
        if (err && errlen) snprintf(err, errlen, "Game core is stopping");
        return 0;
    }
    g_state_cmd = cmd;
    g_state_cmd_result = 0;
    g_state_cmd_done = 0;
    g_state_cmd_err[0] = 0;
    g_state_cmd_slot = slot;
    g_state_cmd_tag = tag;
    if (needs_path)
        snprintf(g_state_cmd_path, sizeof(g_state_cmd_path), "%s", path);
    else
        g_state_cmd_path[0] = 0;
    snprintf(g_state_cmd_sha1, sizeof(g_state_cmd_sha1), "%s", rom_sha1 ? rom_sha1 : "");
    pthread_cond_broadcast(&g_cv);
    while (!g_state_cmd_done && !g_quit)
        pthread_cond_wait(&g_cv, &g_mtx);
    int result = g_state_cmd_done ? g_state_cmd_result : 0;
    if (!result && err && errlen)
        snprintf(err, errlen, "%s", g_state_cmd_err[0] ? g_state_cmd_err : "Save-state command cancelled");
    g_state_cmd = TJE_STATE_CMD_NONE;
    g_state_cmd_done = 0;
    pthread_mutex_unlock(&g_mtx);
    return result;
}

static int tje_state_request(int cmd, const char *path, const char *rom_sha1,
                             char *err, size_t errlen)
{
    return tje_state_request_ex(cmd, path, rom_sha1, 0, 0, err, errlen);
}

int tje_native_save_state(const char *path, const char *rom_sha1,
                          char *err, size_t errlen)
{
    return tje_state_request(TJE_STATE_CMD_SAVE, path, rom_sha1, err, errlen);
}

int tje_native_load_state(const char *path, const char *rom_sha1,
                          char *err, size_t errlen)
{
    return tje_state_request(TJE_STATE_CMD_LOAD, path, rom_sha1, err, errlen);
}

int tje_native_snapshot_save(int slot, uint32_t tag, char *err, size_t errlen)
{
    return tje_state_request_ex(TJE_STATE_CMD_SAVE_SNAPSHOT, NULL, NULL, slot, tag,
                                err, errlen);
}

int tje_native_snapshot_load(int slot, uint32_t tag, char *err, size_t errlen)
{
    return tje_state_request_ex(TJE_STATE_CMD_LOAD_SNAPSHOT, NULL, NULL, slot, tag,
                                err, errlen);
}

/* Return containing unit index or 0xFFFFFFFF. */
static uint32_t find_unit_index(const TjeRevisionMeta *m, uint32_t addr)
{
    uint32_t lo = 0, hi = m->unit_count;
    while (lo < hi) {
        uint32_t mid = (lo + hi) >> 1;
        uint32_t a = m->units[mid].addr;
        if (addr < a) hi = mid;
        else lo = mid + 1;
    }
    if (lo == 0) return 0xFFFFFFFFu;
    const TjeDataUnit *u = &m->units[lo - 1];
    if (addr >= u->addr && addr < u->addr + u->size)
        return lo - 1;
    return 0xFFFFFFFFu;
}

static int map_data_target(uint32_t orig, uint32_t *canonical_addr)
{
    uint32_t i0 = find_unit_index(g_ptr_meta, orig);
    if (i0 == 0xFFFFFFFFu) return 0;
    uint32_t delta = orig - g_ptr_meta->units[i0].addr;
    if (g_rev00_canon) {
        uint32_t j = tje_rev00_to_rev02[i0];
        *canonical_addr = g_conv_meta->units[j].addr + delta;
    } else {
        *canonical_addr = orig;
    }
    return 1;
}

static uint32_t relocate_pointer(const TjeRevisionMeta *m, uint32_t orig)
{
    (void)m;
    if (!orig) return 0;
    uint32_t canonical = 0;
    if (map_data_target(orig, &canonical))
        return TJE_DATA_BASE + canonical;
    if (orig >= 0xFF0000u && orig < 0x1000000u)
        return TJE_RAM_BASE + (orig - 0xFF0000u);
    for (uint32_t i = 0; i < g_ptr_meta->code_count; ++i) {
        if (g_ptr_meta->code[i].orig_addr == orig)
            return (uint32_t)(uintptr_t)g_ptr_meta->code[i].host_ptr;
    }
    fprintf(stderr, "tje native: unresolved ROM pointer 0x%06X\n", orig);
    return 0;
}

static uint16_t rd_be16(const uint8_t *p) { return (uint16_t)(((uint16_t)p[0] << 8) | p[1]); }
static uint32_t rd_be32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}
static void wr_le16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static void wr_le32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24);
}

static uint32_t reloc_code_lookup(const TjeRevisionMeta *m, uint32_t orig)
{
    (void)m;
    for (uint32_t i = 0; i < g_ptr_meta->code_count; ++i)
        if (g_ptr_meta->code[i].orig_addr == orig)
            return (uint32_t)(uintptr_t)g_ptr_meta->code[i].host_ptr;
    return 0;
}

static void convert_rom_data(const TjeRevisionMeta *m)
{
    uint8_t *base = g_data_base;
    for (uint32_t ui = 0; ui < m->unit_count; ++ui) {
        const TjeDataUnit *u = &m->units[ui];
        uint8_t *p = base + u->addr;
        switch (u->kind) {
        case TJE_UNIT_VALUES16:
        case TJE_UNIT_PALETTE:
            for (uint32_t o = 0; o + 2 <= u->size; o += 2) {
                uint16_t v = rd_be16(p + o);
                wr_le16(p + o, v);
            }
            break;
        case TJE_UNIT_VALUES32:
            for (uint32_t o = 0; o + 4 <= u->size; o += 4) {
                uint32_t v = rd_be32(p + o);
                wr_le32(p + o, v);
            }
            break;
        case TJE_UNIT_POINTER_TABLE: {
            uint32_t ew = u->aux0 ? u->aux0 : 4;
            if (ew != 4) break;
            for (uint32_t o = 0; o + 4 <= u->size; o += 4) {
                uint32_t orig = rd_be32(p + o);
                uint32_t host = relocate_pointer(m, orig);
                wr_le32(p + o, host);
            }
            break;
        }
        case TJE_UNIT_RECORDS: {
            uint32_t stride = u->aux2;
            if (!stride) break;
            const TjeRecordField *fields = &m->fields[u->aux0];
            uint32_t count = u->size / stride;
            for (uint32_t r = 0; r < count; ++r) {
                uint8_t *rec = p + (size_t)r * stride;
                for (uint32_t fi = 0; fi < u->aux1; ++fi) {
                    const TjeRecordField *f = &fields[fi];
                    uint8_t *fp = rec + f->offset;
                    if (f->width == 2) {
                        uint16_t v = rd_be16(fp);
                        wr_le16(fp, v);
                    } else if (f->width == 4) {
                        uint32_t v = rd_be32(fp);
                        if (f->is_pointer) v = relocate_pointer(m, v);
                        wr_le32(fp, v);
                    }
                }
            }
            break;
        }
        case TJE_UNIT_METASPRITE: {
            uint32_t prefix = u->aux0;
            uint32_t stride = u->aux1;
            if (!stride) break;
            for (uint32_t o = prefix; o + stride <= u->size; o += stride) {
                uint32_t orig = rd_be32(p + o + 6);
                uint32_t host = relocate_pointer(m, orig);
                wr_le32(p + o + 6, host);
            }
            break;
        }
        case TJE_UNIT_MUSIC: {
            /* Absolute callback addresses can occur at any even operand
             * alignment inside the otherwise byte-oriented VM streams. */
            for (uint32_t o = 0; o + 4 <= u->size; ++o) {
                uint32_t v = rd_be32(p + o);
                uint32_t host = reloc_code_lookup(m, v);
                if (host) {
                    wr_le32(p + o, host);
                    o += 3;
                }
            }
            break;
        }
        default:
            break;
        }
    }
}

static void *native_map_fixed(uint32_t addr, size_t size)
{
#ifdef _WIN32
    return VirtualAlloc((void *)(uintptr_t)addr, size,
                        MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
#else
    void *p = mmap((void *)(uintptr_t)addr, size, PROT_READ | PROT_WRITE,
                   MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0);
    return p == MAP_FAILED ? NULL : p;
#endif
}

static int setup_memory(const uint8_t *rom, size_t rom_size, int revision, char *err, size_t errlen)
{
    long pagesz = 4096;
    (void)pagesz;
    if (rom_size != 0x100000u) {
        snprintf(err, errlen, "Unsupported ROM size %zu (expected 1 MiB)", rom_size);
        return 0;
    }
    if (!g_data_base) {
        void *p = native_map_fixed(TJE_DATA_BASE, 0x100000u);
        if (!p) {
            snprintf(err, errlen, "Could not map ROM data window at 0x%08X",
                     (unsigned)TJE_DATA_BASE);
            return 0;
        }
        g_data_base = (uint8_t *)p;
    }
    if (!g_ram_base) {
        void *p = native_map_fixed(TJE_RAM_BASE, 0x10000u);
        if (!p) {
            snprintf(err, errlen, "Could not map work RAM at 0x%08X",
                     (unsigned)TJE_RAM_BASE);
            return 0;
        }
        g_ram_base = (uint8_t *)p;
    }
    if (!g_ext_base) {
        void *p = native_map_fixed(TJE_EXT_BASE, TJE_EXT_SIZE);
        if (!p) {
            snprintf(err, errlen, "Could not map native extension RAM at 0x%08X",
                     (unsigned)TJE_EXT_BASE);
            return 0;
        }
        g_ext_base = (uint8_t *)p;
    }
    memset(g_data_base, 0, 0x100000u);
    memset(g_ram_base, 0, 0x10000u);
    memset(g_ext_base, 0, TJE_EXT_SIZE);
    tje_native_meta_code_init();

    if (revision == 0) {
        /* Canonicalise REV 00 data into the REV 02 engine layout. */
        const TjeRevisionMeta *m0 = &tje_revision_meta[0];
        const TjeRevisionMeta *m2 = &tje_revision_meta[1];
        if (m0->unit_count != tje_rev00_to_rev02_count) {
            snprintf(err, errlen, "Internal REV 00 unit mapping mismatch");
            return 0;
        }
        g_ptr_meta = m0;
        g_conv_meta = m2;
        g_rev00_canon = 1;
        for (uint32_t i = 0; i < m0->unit_count; ++i) {
            uint32_t j = tje_rev00_to_rev02[i];
            uint32_t sz = m0->units[i].size < m2->units[j].size
                        ? m0->units[i].size : m2->units[j].size;
            memcpy(g_data_base + m2->units[j].addr,
                   rom + m0->units[i].addr, sz);
        }
        g_meta = m2;
        g_revision = revision;
        convert_rom_data(g_meta);
        return 1;
    }
    memcpy(g_data_base, rom, rom_size);
    g_ptr_meta = &tje_revision_meta[1];
    g_conv_meta = &tje_revision_meta[1];
    g_rev00_canon = 0;
    g_revision = revision;
    g_meta = &tje_revision_meta[1];
    convert_rom_data(g_meta);
    return 1;
}

void tje_native_request_reset(void)
{
    if (g_reset_active)
        longjmp(g_reset_env, 1);
}

int16_t *tje_native_audio_buffer(int *max_frames)
{
    if (max_frames) *max_frames = 4096;
    return g_audio_buf;
}

static void emit_audio_frame(void)
{
    g_audio_accum += 48000.0 / 59.922751;
    int n = (int)g_audio_accum;
    if (n > 0) g_audio_accum -= (double)n;
    if (n > 4096) n = 4096;
    if (n > 0) {
        tje_audio_frame_tick(n);
        if (g_cb.audio_sink)
            g_cb.audio_sink(g_audio_buf, n, g_cb.user);
    }
}

void tje_native_wait_frame(void)
{
    uint16_t p0 = 0, p1 = 0;
    int wide = 0;
    for (;;) {
        int cmd = TJE_STATE_CMD_NONE;
        char path[TJE_STATE_PATH_MAX];
        char sha1[TJE_STATE_SHA_MAX];
        pthread_mutex_lock(&g_mtx);
        if (g_state_cmd != TJE_STATE_CMD_NONE && !g_state_cmd_done) {
            cmd = g_state_cmd;
            snprintf(path, sizeof(path), "%s", g_state_cmd_path);
            snprintf(sha1, sizeof(sha1), "%s", g_state_cmd_sha1);
            int snap_slot = g_state_cmd_slot;
            uint32_t snap_tag = g_state_cmd_tag;
            pthread_mutex_unlock(&g_mtx);

            if (cmd == TJE_STATE_CMD_SAVE) {
                char lerr[256] = "";
                int result = 0;
#ifndef _WIN32
                volatile int resumed = getcontext(&g_state_uc);
                if (resumed != 0) {
                    tje_state_finish_command(1, "");
                    /* Resumed after loading a save state at this checkpoint. */
                    continue;
                }
                uintptr_t sp_val = 0;
                __asm__ volatile("movl %%esp, %0" : "=r"(sp_val));
                uint32_t stack_base = (uint32_t)(uintptr_t)g_game_stack;
                uint32_t stack_top = (uint32_t)(uintptr_t)tje_game_stack_limit;
                if (stack_top <= stack_base ||
                    stack_top > stack_base + (uint32_t)sizeof(g_game_stack)) {
                    snprintf(lerr, sizeof(lerr), "Game thread stack limit is unavailable");
                } else if (sp_val < stack_base || sp_val >= stack_top) {
                    snprintf(lerr, sizeof(lerr), "Game thread stack is outside save-state range");
                } else {
                    result = tje_native_state_save(
                        path, sha1, &g_state_uc, sizeof(g_state_uc),
                        (const void *)sp_val, (uint32_t)sp_val,
                        stack_top - (uint32_t)sp_val,
                        g_audio_accum, tje_vdp_scene_widescreen_get(),
                        lerr, sizeof(lerr));
                }
#else
                volatile int resumed = tje_win_ctx_capture(&g_win_state_ctx);
                if (resumed != 0) {
                    tje_state_finish_command(1, "");
                    /* Resumed after loading a save state at this checkpoint. */
                    continue;
                }
                uintptr_t sp_val = 0;
                __asm__ volatile("movl %%esp, %0" : "=r"(sp_val));
                uint32_t stack_base = (uint32_t)(uintptr_t)g_game_stack;
                uint32_t stack_top = (uint32_t)(uintptr_t)tje_game_stack_limit;
                if (stack_top <= stack_base ||
                    stack_top > stack_base + (uint32_t)sizeof(g_game_stack)) {
                    snprintf(lerr, sizeof(lerr), "Game thread stack limit is unavailable");
                } else if (sp_val < stack_base || sp_val >= stack_top) {
                    snprintf(lerr, sizeof(lerr), "Game thread stack is outside save-state range");
                } else {
                    result = tje_native_state_save(
                        path, sha1, &g_win_state_ctx, sizeof(g_win_state_ctx),
                        (const void *)sp_val, (uint32_t)sp_val,
                        stack_top - (uint32_t)sp_val,
                        g_audio_accum, tje_vdp_scene_widescreen_get(),
                        lerr, sizeof(lerr));
                }
#endif
                tje_state_finish_command(result, result ? "" : lerr);
            } else if (cmd == TJE_STATE_CMD_LOAD) {
                char lerr[256] = "";
                int result = 0;
#ifndef _WIN32
                uint8_t *stack_tmp = NULL;
                uint32_t stack_addr = 0, stack_size = 0;
                double audio_accum = 0.0;
                int scene = 0;
                uint32_t stack_base = (uint32_t)(uintptr_t)g_game_stack;
                uint32_t stack_top = (uint32_t)(uintptr_t)tje_game_stack_limit;
                if (stack_top <= stack_base ||
                    stack_top > stack_base + (uint32_t)sizeof(g_game_stack)) {
                    snprintf(lerr, sizeof(lerr), "Game thread stack limit is unavailable");
                } else {
                    result = tje_native_state_load(
                        path, sha1, &g_state_uc, sizeof(g_state_uc),
                        &stack_tmp, &stack_addr, &stack_size, &audio_accum, &scene,
                        stack_base, stack_top, lerr, sizeof(lerr));
                }
                if (result) {
                    g_audio_accum = audio_accum;
                    g_restore_stack_data = stack_tmp;
                    g_restore_stack_addr = stack_addr;
                    g_restore_stack_size = stack_size;
                    tje_state_switch_to_restore();
                    /* Only reached if switching stacks failed. */
                    free(g_restore_stack_data);
                    g_restore_stack_data = NULL;
                    result = 0;
                    snprintf(lerr, sizeof(lerr), "Could not switch to loaded game context");
                }
#else
                uint8_t *stack_tmp = NULL;
                uint32_t stack_addr = 0, stack_size = 0;
                double audio_accum = 0.0;
                int scene = 0;
                uint32_t stack_base = (uint32_t)(uintptr_t)g_game_stack;
                uint32_t stack_top = (uint32_t)(uintptr_t)tje_game_stack_limit;
                if (stack_top <= stack_base ||
                    stack_top > stack_base + (uint32_t)sizeof(g_game_stack)) {
                    snprintf(lerr, sizeof(lerr), "Game thread stack limit is unavailable");
                } else {
                    result = tje_native_state_load(
                        path, sha1, &g_win_state_ctx, sizeof(g_win_state_ctx),
                        &stack_tmp, &stack_addr, &stack_size, &audio_accum, &scene,
                        stack_base, stack_top, lerr, sizeof(lerr));
                }
                if (result) {
                    g_audio_accum = audio_accum;
                    g_restore_stack_data = stack_tmp;
                    g_restore_stack_addr = stack_addr;
                    g_restore_stack_size = stack_size;
                    tje_state_switch_to_restore();
                    free(g_restore_stack_data);
                    g_restore_stack_data = NULL;
                    result = 0;
                    snprintf(lerr, sizeof(lerr), "Could not switch to loaded game context");
                }
#endif
                if (result) continue;
                tje_state_finish_command(0, lerr);
            } else if (cmd == TJE_STATE_CMD_SAVE_SNAPSHOT) {
                char lerr[256] = "";
                int result = 0;
#ifndef _WIN32
                volatile int resumed = getcontext(&g_state_uc);
                if (resumed != 0) {
                    tje_state_finish_command(1, "");
                    /* Resumed after loading a rollback snapshot here. */
                    continue;
                }
                uintptr_t sp_val = 0;
                __asm__ volatile("movl %%esp, %0" : "=r"(sp_val));
                uint32_t stack_base = (uint32_t)(uintptr_t)g_game_stack;
                uint32_t stack_top = (uint32_t)(uintptr_t)tje_game_stack_limit;
                if (stack_top <= stack_base ||
                    stack_top > stack_base + (uint32_t)sizeof(g_game_stack)) {
                    snprintf(lerr, sizeof(lerr), "Game thread stack limit is unavailable");
                } else if (sp_val < stack_base || sp_val >= stack_top) {
                    snprintf(lerr, sizeof(lerr), "Game thread stack is outside snapshot range");
                } else {
                    result = tje_snapshot_store(
                        snap_slot, snap_tag, &g_state_uc, sizeof(g_state_uc),
                        (const void *)sp_val, (uint32_t)sp_val,
                        stack_top - (uint32_t)sp_val,
                        g_audio_accum, tje_vdp_scene_widescreen_get(),
                        lerr, sizeof(lerr));
                }
#else
                volatile int resumed = tje_win_ctx_capture(&g_win_state_ctx);
                if (resumed != 0) {
                    tje_state_finish_command(1, "");
                    /* Resumed after loading a rollback snapshot here. */
                    continue;
                }
                uintptr_t sp_val = 0;
                __asm__ volatile("movl %%esp, %0" : "=r"(sp_val));
                uint32_t stack_base = (uint32_t)(uintptr_t)g_game_stack;
                uint32_t stack_top = (uint32_t)(uintptr_t)tje_game_stack_limit;
                if (stack_top <= stack_base ||
                    stack_top > stack_base + (uint32_t)sizeof(g_game_stack)) {
                    snprintf(lerr, sizeof(lerr), "Game thread stack limit is unavailable");
                } else if (sp_val < stack_base || sp_val >= stack_top) {
                    snprintf(lerr, sizeof(lerr), "Game thread stack is outside snapshot range");
                } else {
                    result = tje_snapshot_store(
                        snap_slot, snap_tag, &g_win_state_ctx, sizeof(g_win_state_ctx),
                        (const void *)sp_val, (uint32_t)sp_val,
                        stack_top - (uint32_t)sp_val,
                        g_audio_accum, tje_vdp_scene_widescreen_get(),
                        lerr, sizeof(lerr));
                }
#endif
                tje_state_finish_command(result, result ? "" : lerr);
            } else if (cmd == TJE_STATE_CMD_LOAD_SNAPSHOT) {
                char lerr[256] = "";
                int result = 0;
#ifndef _WIN32
                uint8_t *stack_tmp = NULL;
                uint32_t stack_addr = 0, stack_size = 0;
                double audio_accum = 0.0;
                int scene = 0;
                uint32_t stack_base = (uint32_t)(uintptr_t)g_game_stack;
                uint32_t stack_top = (uint32_t)(uintptr_t)tje_game_stack_limit;
                if (stack_top <= stack_base ||
                    stack_top > stack_base + (uint32_t)sizeof(g_game_stack)) {
                    snprintf(lerr, sizeof(lerr), "Game thread stack limit is unavailable");
                } else {
                    result = tje_snapshot_restore(
                        snap_slot, snap_tag, &g_state_uc, sizeof(g_state_uc),
                        &stack_tmp, &stack_addr, &stack_size, &audio_accum, &scene,
                        stack_base, stack_top, lerr, sizeof(lerr));
                }
                if (result) {
                    g_audio_accum = audio_accum;
                    g_restore_stack_data = stack_tmp;
                    g_restore_stack_addr = stack_addr;
                    g_restore_stack_size = stack_size;
                    tje_state_switch_to_restore();
                    free(g_restore_stack_data);
                    g_restore_stack_data = NULL;
                    result = 0;
                    snprintf(lerr, sizeof(lerr), "Could not switch to rollback game context");
                }
#else
                uint8_t *stack_tmp = NULL;
                uint32_t stack_addr = 0, stack_size = 0;
                double audio_accum = 0.0;
                int scene = 0;
                uint32_t stack_base = (uint32_t)(uintptr_t)g_game_stack;
                uint32_t stack_top = (uint32_t)(uintptr_t)tje_game_stack_limit;
                if (stack_top <= stack_base ||
                    stack_top > stack_base + (uint32_t)sizeof(g_game_stack)) {
                    snprintf(lerr, sizeof(lerr), "Game thread stack limit is unavailable");
                } else {
                    result = tje_snapshot_restore(
                        snap_slot, snap_tag, &g_win_state_ctx, sizeof(g_win_state_ctx),
                        &stack_tmp, &stack_addr, &stack_size, &audio_accum, &scene,
                        stack_base, stack_top, lerr, sizeof(lerr));
                }
                if (result) {
                    g_audio_accum = audio_accum;
                    g_restore_stack_data = stack_tmp;
                    g_restore_stack_addr = stack_addr;
                    g_restore_stack_size = stack_size;
                    tje_state_switch_to_restore();
                    free(g_restore_stack_data);
                    g_restore_stack_data = NULL;
                    result = 0;
                    snprintf(lerr, sizeof(lerr), "Could not switch to rollback game context");
                }
#endif
                if (result) continue;
                tje_state_finish_command(0, lerr);
            }
            continue;
        }
        if (g_permits > 0 || g_quit) {
            if (g_quit) {
                pthread_mutex_unlock(&g_mtx);
                pthread_exit(NULL);
            }
            g_permits--;
            p0 = g_pending_pad0;
            p1 = g_pending_pad1;
            wide = g_pending_wide;
            pthread_mutex_unlock(&g_mtx);
            break;
        }
        pthread_cond_wait(&g_cv, &g_mtx);
        pthread_mutex_unlock(&g_mtx);
    }

    tje_native_input_pads[0] = p0;
    tje_native_input_pads[1] = p1;
    HandleVBlank();
    tje_vdp_render_frame(wide);
    emit_audio_frame();

    pthread_mutex_lock(&g_mtx);
    g_completed++;
    pthread_cond_broadcast(&g_cv);
    pthread_mutex_unlock(&g_mtx);
}

void *game_thread_main(void *arg);
#ifndef _WIN32
static void * __attribute__((naked)) game_thread_entry(void *arg)
{
    (void)arg;
    __asm__ volatile(
        "movl %esp, tje_game_stack_limit\n\t"
        "jmp game_thread_main\n\t"
    );
}
#else
/* Run game_thread_main on the fixed-address static stack so save states and
 * rollback snapshots have stable stack bounds across process runs. Update the
 * TEB stack limits for Windows stack probes/unwind bookkeeping as well. */
static void * __attribute__((naked, used)) game_thread_entry_win(void *arg)
{
    (void)arg;
    __asm__ volatile(
        "movl $_g_game_stack + 1048576, %esp\n\t"
        "movl %esp, _tje_game_stack_limit\n\t"
        "movl _g_win_teb_stack_base, %eax\n\t"
        "movl %eax, %fs:0x04\n\t"
        "movl _g_win_teb_stack_limit, %eax\n\t"
        "movl %eax, %fs:0x08\n\t"
        "jmp _game_thread_main\n\t"
    );
}
#endif

void *game_thread_main(void *arg)
{
    (void)arg;
    for (;;) {
        tje_snapshot_clear();
        g_reset_active = 1;
        if (setjmp(g_reset_env) == 0) {
            memset(g_ram_base, 0, 0x10000u);
            if (g_ext_base) memset(g_ext_base, 0, TJE_EXT_SIZE);
            tje_vdp_init();
            tje_audio_reset();
            pthread_mutex_lock(&g_mtx);
            g_game_ready = 1;
            pthread_cond_broadcast(&g_cv);
            pthread_mutex_unlock(&g_mtx);
            VDPInitialisation();
            /* The game loop is infinite; if it returns, treat as exit. */
        } else {
            /* Soft reset requested by RestartFromResetEntry. */
            continue;
        }
        break;
    }
    g_reset_active = 0;
    pthread_mutex_lock(&g_mtx);
    g_game_exited = 1;
    pthread_cond_broadcast(&g_cv);
    pthread_mutex_unlock(&g_mtx);
    return NULL;
}

int tje_native_start(const uint8_t *rom, size_t rom_size, int revision_index,
                     const TjeNativeCallbacks *cb, char *err, size_t errlen)
{
    if (g_started) tje_native_stop();
    if (err && errlen) err[0] = 0;
    if (!rom || !cb) {
        if (err) snprintf(err, errlen, "Invalid native runtime arguments");
        return 0;
    }
    if (!setup_memory(rom, rom_size, revision_index, err, errlen))
        return 0;
    g_cb = *cb;
    g_quit = 0;
    g_permits = 0;
    g_completed = 0;
    g_game_exited = 0;
    g_game_ready = 0;
    g_audio_accum = 0.0;
    tje_snapshot_clear();
    tje_native_input_pads[0] = tje_native_input_pads[1] = 0;
    tje_native_meta_code_init();
    tje_irq_enabled = 1;

    pthread_mutex_lock(&g_mtx);
    g_permits = 0;
    g_completed = 0;
    g_game_exited = 0;
    pthread_mutex_unlock(&g_mtx);
#ifndef _WIN32
    {
        pthread_attr_t attr;
        int created;
        pthread_attr_init(&attr);
        if (pthread_attr_setstack(&attr, g_game_stack, sizeof(g_game_stack)) != 0) {
            pthread_attr_destroy(&attr);
            if (err && errlen) snprintf(err, errlen, "Could not configure game thread stack");
            return 0;
        }
        created = pthread_create(&g_thread, &attr, game_thread_entry, NULL);
        pthread_attr_destroy(&attr);
        if (created != 0) {
            if (err && errlen) snprintf(err, errlen, "Could not create game thread");
            return 0;
        }
    }
#else
    {
        uint32_t game_lo = (uint32_t)(uintptr_t)g_game_stack;
        uint32_t game_hi = game_lo + (uint32_t)sizeof(g_game_stack);
        uint32_t restore_lo = (uint32_t)(uintptr_t)g_restore_stack;
        uint32_t restore_hi = restore_lo + (uint32_t)sizeof(g_restore_stack);
        g_win_teb_stack_limit = game_lo < restore_lo ? game_lo : restore_lo;
        g_win_teb_stack_base = game_hi > restore_hi ? game_hi : restore_hi;
    }
    if (pthread_create(&g_thread, NULL, game_thread_entry_win, NULL) != 0) {
        if (err && errlen) snprintf(err, errlen, "Could not create game thread");
        return 0;
    }
#endif
    g_started = 1;

    /* Wait until the thread has initialized memory / VDP and entered the game
     * (the game immediately runs init up to its first VBlank wait). */
    return 1;
}

void tje_native_stop(void)
{
    if (!g_started) return;
    pthread_mutex_lock(&g_mtx);
    g_quit = 1;
    g_permits++;
    pthread_cond_broadcast(&g_cv);
    pthread_mutex_unlock(&g_mtx);
    pthread_join(g_thread, NULL);
    g_started = 0;
}

int tje_native_run_frame(uint16_t game_pad0, uint16_t game_pad1, int widescreen)
{
    if (!g_started) return 0;
    pthread_mutex_lock(&g_mtx);
    g_pending_pad0 = game_pad0;
    g_pending_pad1 = game_pad1;
    g_pending_wide = widescreen ? 1 : 0;
    uint64_t target = g_completed + 1;
    g_permits++;
    pthread_cond_broadcast(&g_cv);
    while (g_completed < target && !g_game_exited)
        pthread_cond_wait(&g_cv, &g_mtx);
    int ok = (g_completed >= target);
    pthread_mutex_unlock(&g_mtx);
    return ok;
}

const uint16_t *tje_native_frame(int *width, int *height)
{
    if (width) *width = tje_vdp.frame_w;
    if (height) *height = tje_vdp.frame_h;
    return tje_vdp.frame;
}

uint8_t *tje_native_ram(size_t *size)
{
    if (size) *size = 0x10000u;
    return (uint8_t *)(uintptr_t)TJE_RAM_BASE;
}

int tje_native_window_fullscreen(void)
{
    return tje_vdp_window_fullscreen();
}
