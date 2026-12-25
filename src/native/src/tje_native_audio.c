/* Native audio driver for the ToeJam & Earl source port.
 *
 * FM/DAC: ymfm's YM2612 core (third_party/ymfm) renders the register stream
 *         produced by the ported music sequencer.
 * PSG:    native SN76489 model driven by a native transcription of the Z80
 *         sound driver's PSG effect routines (sound_driver.s), with the
 *         original Z80 wait-loop timing. No Z80 interpreter is used.
 * PCM:    unsigned 8-bit samples streamed through the YM2612 channel-6 DAC
 *         at the original Z80 driver's sample rate. */
#include "tje_native_internal.h"
#include "tje_native_hw.h"

#include <math.h>
#include <stdint.h>
#include <string.h>

extern void tje_ymfm_reset(void);
extern void tje_ymfm_write(int port, unsigned char reg, unsigned char val);
extern void tje_ymfm_generate(int16_t *left, int16_t *right, int frames);

#define AUDIO_RATE 48000.0
#define Z80_CLOCK 3579545.0
#define PSG_CHIP_CLOCK 3579545.0
#define WAIT_SPIN_LOOPS 84u          /* 0x54 */
#define WAIT_UNIT_CYCLES 3374.0      /* 84 * 40 + 14 Z80 T-states */
#define PCM_SAMPLE_RATE 8688.0       /* Z80 driver sample loop at 3.579545 MHz */

/* ------------------------------------------------------------------------- */
/* SN76489-compatible PSG (Genesis integrated clone: 15-bit noise)            */
/* ------------------------------------------------------------------------- */

static const float psg_vol_tab[16] = {
    1.000000f, 0.794328f, 0.630957f, 0.501187f,
    0.398107f, 0.316228f, 0.251189f, 0.199526f,
    0.158489f, 0.125893f, 0.100000f, 0.079433f,
    0.063096f, 0.050119f, 0.039811f, 0.0f
};

typedef struct {
    int tone_period[3];       /* 10-bit period registers */
    int tone_out[3];          /* square state 0/1 */
    double tone_acc[3];       /* PSG counter ticks */
    int volume[4];            /* 0 loudest .. 15 off */
    int noise_ctrl;           /* bits 0-1 rate, bit2 white noise */
    uint32_t lfsr;            /* bit15 feedback, bit0 output */
    double noise_acc;
    int last_tone2;
    int latch_reg;
} NativePsgChip;

static NativePsgChip psg_chip;

static void psg_chip_reset(void)
{
    memset(&psg_chip, 0, sizeof(psg_chip));
    for (int i = 0; i < 4; ++i) psg_chip.volume[i] = 15;
    psg_chip.lfsr = 0x8000u;
    psg_chip.latch_reg = 0;
}

static void psg_chip_write(uint8_t b)
{
    if (b & 0x80) {
        int reg = (b >> 4) & 7;
        int data = b & 0x0F;
        psg_chip.latch_reg = reg;
        if (reg < 6) {
            int ch = reg >> 1;
            if ((reg & 1) == 0)
                psg_chip.tone_period[ch] = (psg_chip.tone_period[ch] & 0x3F0) | data;
            else
                psg_chip.volume[ch] = data;
        } else if (reg == 6) {
            psg_chip.noise_ctrl = data & 7;
            if ((data & 3) != 3) psg_chip.lfsr = 0x8000u;
        } else {
            psg_chip.volume[3] = data;
        }
    } else {
        int reg = psg_chip.latch_reg;
        if (reg < 6) {
            int ch = reg >> 1;
            if ((reg & 1) == 0)
                psg_chip.tone_period[ch] = (psg_chip.tone_period[ch] & 0x00F) | ((b & 0x3F) << 4);
            else
                psg_chip.volume[ch] = b & 0x0F;
        } else if (reg == 7) {
            psg_chip.volume[3] = b & 0x0F;
        }
    }
}

static void psg_noise_clock(void)
{
    int white = (psg_chip.noise_ctrl >> 2) & 1;
    int out = psg_chip.lfsr & 1;
    int fb;
    if (white)
        fb = ((psg_chip.lfsr & 1) ^ ((psg_chip.lfsr >> 3) & 1)) & 1;
    else
        fb = out;
    psg_chip.lfsr = (psg_chip.lfsr >> 1) | ((uint32_t)fb << 15);
}

static float psg_chip_sample(void)
{
    const double tone_tick = (PSG_CHIP_CLOCK / 16.0) / AUDIO_RATE;
    for (int i = 0; i < 3; ++i) {
        int period = psg_chip.tone_period[i] ? psg_chip.tone_period[i] : 1024;
        psg_chip.tone_acc[i] += tone_tick;
        while (psg_chip.tone_acc[i] >= (double)period) {
            psg_chip.tone_acc[i] -= (double)period;
            psg_chip.tone_out[i] ^= 1;
        }
    }
    /* Tone 2 output edges clock the noise shift register in rate mode 3. */
    if (psg_chip.tone_out[2] != psg_chip.last_tone2) {
        psg_chip.last_tone2 = psg_chip.tone_out[2];
        if ((psg_chip.noise_ctrl & 3) == 3)
            psg_noise_clock();
    }
    int nfreq = psg_chip.noise_ctrl & 3;
    if (nfreq != 3) {
        double rate = (PSG_CHIP_CLOCK / (16.0 * (16 << nfreq))) / AUDIO_RATE;
        psg_chip.noise_acc += rate;
        while (psg_chip.noise_acc >= 1.0) {
            psg_chip.noise_acc -= 1.0;
            psg_noise_clock();
        }
    }

    float sum = 0.0f;
    for (int i = 0; i < 3; ++i) {
        if (psg_chip.volume[i] < 15)
            sum += (psg_chip.tone_out[i] ? 1.0f : -1.0f) * psg_vol_tab[psg_chip.volume[i]];
    }
    if (psg_chip.volume[3] < 15)
        sum += ((psg_chip.lfsr & 1) ? 1.0f : -1.0f) * psg_vol_tab[psg_chip.volume[3]];
    /* Comparable in level to one FM channel pair; calibrated against the YM2612
     * output scale in this driver. */
    return sum * 2800.0f;
}

/* ------------------------------------------------------------------------- */
/* PSG effect program builder (transcribed from z80/sound_driver.s)           */
/* ------------------------------------------------------------------------- */

#define PSG_MAX_EVENTS 4096
typedef struct {
    uint32_t wait_after_cycles;
    uint8_t byte;
} PsgEvent;

static PsgEvent pprog[PSG_MAX_EVENTS];
static int pprog_len;
static uint32_t pprog_pending;
static int psg_restore_noise;
static int psg_stuck_active;

static void prog_init(void)
{
    pprog_len = 0;
    pprog_pending = 0;
}

static void prog_wait_c(int c)
{
    if (c < 0) c = 0;
    pprog_pending += (uint32_t)((double)c * WAIT_UNIT_CYCLES + 10.0);
}

static void prog_byte(uint8_t b)
{
    if (pprog_len >= PSG_MAX_EVENTS) return;
    if (pprog_pending && pprog_len > 0) {
        pprog[pprog_len - 1].wait_after_cycles += pprog_pending;
        pprog_pending = 0;
    }
    pprog[pprog_len].wait_after_cycles = 0;
    pprog[pprog_len].byte = b;
    pprog_len++;
}

static void prog_silence(void)
{
    prog_byte(0x9F); prog_byte(0xBF); prog_byte(0xDF); prog_byte(0xFF);
}

static void prog_finish(void)
{
    if (pprog_pending && pprog_len > 0)
        pprog[pprog_len - 1].wait_after_cycles += pprog_pending;
    pprog_pending = 0;
}

static void build_psg_effect(int id)
{
    switch (id) {
    case 0x00: /* table entry points at SilencePSG */
        prog_silence();
        break;
    case 0x0f: { /* DualToneFade */
        prog_byte(0x84); prog_byte(0x0a);
        int d = 0x90;
        for (;;) {
            prog_byte((uint8_t)d);
            prog_byte(0xa0); prog_byte(0x0a); prog_byte(0xbb);
            prog_wait_c(0x72);
            d++;
            if (d == 0x9f) break;
        }
        prog_byte(0x9f); prog_byte(0xbf);
        break;
    }
    case 0x08: { /* NoiseRise */
        prog_byte(0xe7);
        int b = 0xf0;
        prog_byte((uint8_t)b);
        int d = 0xc0, e = 2;
        do {
            prog_byte((uint8_t)d);
            prog_byte((uint8_t)e);
            d++;
            if (d == 0xcf) {
                d = 0xc0;
                e++;
                if (!(e & 1)) {
                    b++;
                    prog_byte((uint8_t)b);
                }
            }
            prog_wait_c(0x12);
        } while (e != 6);
        prog_byte(0xff);
        break;
    }
    case 0x09: { /* ToneSweep */
        prog_byte(0x90);
        int d = 0x80, e = 1;
        do {
            prog_byte((uint8_t)d);
            prog_byte((uint8_t)e);
            prog_wait_c(0x18);
            d++;
        } while (d != 0x8f);
        prog_byte(0x9f);
        break;
    }
    case 0x0a: { /* NoiseFade */
        prog_byte(0xe4);
        int d = 0xf0, e = 0x0f;
        for (;;) {
            prog_byte((uint8_t)d);
            prog_wait_c(e);
            e += 0x0f;
            d++;
            if (d == 0xff) break;
        }
        prog_byte((uint8_t)d);
        break;
    }
    case 0x0b: { /* NoiseFade (rate 2, slower) */
        prog_byte(0xe6);
        int d = 0xf0, e = 8;
        for (;;) {
            prog_byte((uint8_t)d);
            prog_wait_c(e);
            e += 0x0c;
            d++;
            if (d == 0xff) break;
        }
        prog_byte((uint8_t)d);
        break;
    }
    case 0x0c: { /* NoiseRise */
        prog_byte(0xe7);
        int b = 0xf0;
        prog_byte((uint8_t)b);
        int d = 0xc0, e = 0;
        do {
            prog_byte((uint8_t)d);
            prog_byte((uint8_t)e);
            d++;
            if (d == 0xcf) {
                d = 0xc0;
                e++;
                if (!(e & 1)) {
                    b++;
                    prog_byte((uint8_t)b);
                }
            }
            prog_wait_c(0x0a);
        } while (e != 0x0c);
        prog_byte(0xff);
        break;
    }
    case 0x0d: { /* NoiseFade */
        prog_byte(0xe4);
        int d = 0xf0, e = 0x12;
        for (;;) {
            prog_byte((uint8_t)d);
            prog_wait_c(e);
            e += 5;
            d++;
            if (d == 0xff) break;
        }
        prog_byte((uint8_t)d);
        break;
    }
    case 0x03: { /* NoiseSweep */
        prog_byte(0xe7);
        int b = 0xf0;
        prog_byte((uint8_t)b);
        int d = 0xc0, e = 0;
        for (;;) {
            prog_byte((uint8_t)d);
            prog_byte((uint8_t)e);
            if (d == 0xcf) {
                d = 0xbf;
                e++;
                if (!(e & 1)) {
                    b++;
                    prog_byte((uint8_t)b);
                }
            }
            d++;
            prog_wait_c(0x0a);
            if (b == 0xfc) break;
        }
        break;
    }
    case 0x04: { /* NoiseFall */
        prog_byte(0xe7);
        prog_byte(0xf3);
        int d = 0xcf, e = 6;
        for (;;) {
            prog_byte((uint8_t)d);
            prog_byte((uint8_t)e);
            prog_wait_c(2);
            d--;
            if (d == 0xbf) {
                d = 0xcf;
                e--;
                if (e == 0) break;
            }
        }
        prog_silence();
        break;
    }
    case 0x02: { /* DoubleToneSweep */
        prog_byte(0x94);
        int d = 0x80, e = 1;
        for (;;) {
            prog_byte((uint8_t)d);
            prog_byte((uint8_t)e);
            prog_wait_c(8);
            d++;
            if (d == 0x8f) break;
        }
        d = 0x80; e = 2;
        for (;;) {
            prog_byte((uint8_t)d);
            prog_byte((uint8_t)e);
            prog_wait_c(8);
            d++;
            if (d == 0x8f) break;
        }
        prog_byte(0x9f);
        break;
    }
    case 0x05: { /* StartBackgroundNoise */
        psg_restore_noise = 1;
        prog_byte(0xe7);
        int b = 0xf0;
        prog_byte((uint8_t)b);
        int d = 0xc0, e = 0;
        for (;;) {
            prog_byte((uint8_t)d);
            prog_byte((uint8_t)e);
            if (d == 0xcf) {
                d = 0xbf;
                e++;
                if (!(e & 1)) {
                    b++;
                    prog_byte((uint8_t)b);
                }
            }
            d++;
            prog_wait_c(0x0a);
            if (b == 0xf4) break;
        }
        break;
    }
    case 0x06: { /* StopBackgroundNoise */
        psg_restore_noise = 0;
        prog_silence();
        break;
    }
    case 0x07: { /* TonePulse */
        prog_byte(0xac); prog_byte(0x08); prog_byte(0xb2);
        prog_wait_c(0x0a);
        prog_silence();
        break;
    }
    case 0x01: { /* DoubleTonePulse */
        prog_byte(0xa0); prog_byte(0x0a); prog_byte(0xb1);
        prog_wait_c(0x0f);
        prog_silence();
        prog_wait_c(0x0a);
        prog_byte(0xac); prog_byte(0x08); prog_byte(0xb1);
        prog_wait_c(0x1e);
        prog_silence();
        break;
    }
    case 0x0e: { /* TwoNotes */
        prog_byte(0xa0); prog_byte(0x0f); prog_byte(0xb0);
        prog_wait_c(0x0a);
        prog_byte(0xbf);
        prog_wait_c(0x0a);
        prog_byte(0xac); prog_byte(0x0a); prog_byte(0xb0);
        prog_wait_c(0x14);
        prog_silence();
        break;
    }
    case 0x10: { /* NoiseFade */
        prog_byte(0xe6);
        int d = 0xf0;
        for (;;) {
            prog_byte((uint8_t)d);
            prog_wait_c(0x1b);
            d++;
            if (d == 0xff) break;
        }
        prog_byte((uint8_t)d);
        break;
    }
    case 0x11: { /* GatedToneSweep */
        int d = 0xac, e = 0x18;
        for (;;) {
            prog_byte(0xb0);
            prog_byte((uint8_t)d);
            prog_byte((uint8_t)e);
            prog_wait_c(0x0f);
            prog_byte(0xbf);
            prog_wait_c(0x1e);
            e--;
            if (e == 0) break;
        }
        prog_silence();
        break;
    }
    case 0x12: { /* ToneNoiseBursts */
        int e = 9;
        prog_byte(0xe4); prog_byte(0xa0); prog_byte(0x38);
        do {
            prog_byte(0xb3); prog_byte(0xf0);
            prog_wait_c(6);
            prog_byte(0xbf); prog_byte(0xff);
            prog_wait_c(6);
            e--;
        } while (e != 0);
        break;
    }
    case 0x13: { /* NoiseCrescendo */
        prog_byte(0xe4); prog_byte(0xa0); prog_byte(0x38); prog_byte(0xb2);
        int d = 0xff;
        for (;;) {
            prog_byte((uint8_t)d);
            prog_wait_c(0x1b);
            d--;
            if (d == 0xf0) break;
        }
        prog_byte(0xbf);
        prog_wait_c(0x23);
        prog_silence();
        break;
    }
    case 0x14: { /* TonePhrase */
        prog_byte(0xa0); prog_byte(0x08); prog_byte(0xb2); prog_wait_c(0x1b);
        prog_byte(0xa0); prog_byte(0x06); prog_byte(0xb1); prog_wait_c(0x1b);
        prog_byte(0xa0); prog_byte(0x04); prog_byte(0xb0); prog_wait_c(0x1b);
        prog_byte(0xa0); prog_byte(0x06); prog_byte(0xb1); prog_wait_c(0x1b);
        int d = 0xb2;
        for (;;) {
            prog_byte(0xa0); prog_byte(0x08); prog_byte((uint8_t)d);
            prog_wait_c(0x1b);
            d++;
            if (d == 0xb7) break;
        }
        prog_silence();
        break;
    }
    case 0x15: { /* ToneRise */
        int d = 0xac, e = 0x18;
        prog_byte(0xb0);
        for (;;) {
            prog_byte((uint8_t)d);
            prog_byte((uint8_t)e);
            prog_wait_c(0x0c);
            e--;
            if (e == 6) break;
        }
        prog_silence();
        break;
    }
    case 0x16: { /* ToneRise long */
        int d = 0xac, e = 0x28;
        prog_byte(0xb2);
        for (;;) {
            prog_byte((uint8_t)d);
            prog_byte((uint8_t)e);
            prog_wait_c(0x0c);
            e--;
            if (e == 6) break;
        }
        prog_silence();
        break;
    }
    case 0x17: { /* NoiseCrescendo */
        prog_byte(0xe4);
        int d = 0xff;
        for (;;) {
            prog_byte((uint8_t)d);
            prog_wait_c(8);
            d--;
            if (d == 0xf1) break;
        }
        prog_wait_c(0x0f);
        prog_silence();
        break;
    }
    case 0x18: { /* NoiseAccent */
        prog_byte(0xe4);
        int d = 0xff;
        for (;;) {
            prog_byte((uint8_t)d);
            prog_wait_c(0x0c);
            d--;
            if (d == 0xf2) break;
        }
        prog_wait_c(0x10);
        prog_byte(0xf7);
        prog_wait_c(7);
        prog_byte(0xf0);
        prog_wait_c(5);
        prog_silence();
        break;
    }
    case 0x19: { /* PeriodicNoise */
        prog_byte(0xe2); prog_byte(0xf0);
        prog_wait_c(0xc8);
        prog_silence();
        break;
    }
    case 0x1a: { /* PeriodicTone2Noise */
        prog_byte(0xe3); prog_byte(0xf0); prog_byte(0xc0); prog_byte(0x05);
        prog_wait_c(0xc8);
        prog_silence();
        break;
    }
    case 0x1b: case 0x1c: case 0x1d:
        prog_silence();
        break;
    default:
        break;
    }
}

static int psg_prog_active;
static int psg_prog_pos;
static int psg_prog_len;
static double psg_prog_acc;
static double psg_prog_wait;

static void psg_prog_start_event(void)
{
    if (psg_prog_pos >= psg_prog_len) {
        psg_prog_active = 0;
        return;
    }
    PsgEvent *e = &pprog[psg_prog_pos++];
    psg_chip_write(e->byte);
    psg_prog_wait = (double)e->wait_after_cycles;
}

static void psg_prog_tick(double cycles)
{
    if (!psg_prog_active) return;
    psg_prog_acc += cycles;
    /* Execute all due events. Events with zero wait execute immediately. */
    for (;;) {
        if (psg_prog_pos >= psg_prog_len && psg_prog_wait <= 0.0) {
            if (!psg_stuck_active) psg_prog_active = 0;
            return;
        }
        if (psg_prog_wait > psg_prog_acc) {
            psg_prog_wait -= psg_prog_acc;
            psg_prog_acc = 0.0;
            return;
        }
        psg_prog_acc -= psg_prog_wait;
        psg_prog_wait = 0.0;
        if (psg_prog_pos >= psg_prog_len) {
            if (!psg_stuck_active) psg_prog_active = 0;
            return;
        }
        psg_prog_start_event();
        if (psg_prog_wait <= 0.0 && psg_prog_pos >= psg_prog_len) {
            if (!psg_stuck_active) psg_prog_active = 0;
            return;
        }
        if (psg_prog_wait > 0.0) {
            /* consume remaining time on next call */
            if (psg_prog_wait > psg_prog_acc) {
                psg_prog_wait -= psg_prog_acc;
                psg_prog_acc = 0.0;
                return;
            }
        }
    }
}

/* ------------------------------------------------------------------------- */
/* PCM stream through YM2612 DAC                                              */
/* ------------------------------------------------------------------------- */

static struct {
    const uint8_t *data;
    int len;
    int pos;
    double acc;
    int active;
} pcm;

static void pcm_stop_dac(void)
{
    if (pcm.active) {
        pcm.active = 0;
        tje_ymfm_write(0, 0x2A, 0x80);
        tje_ymfm_write(0, 0x2B, 0x00);
    }
}

static void pcm_tick(void)
{
    if (!pcm.active) return;
    pcm.acc += PCM_SAMPLE_RATE / AUDIO_RATE;
    while (pcm.acc >= 1.0) {
        pcm.acc -= 1.0;
        if (pcm.pos < pcm.len && pcm.data) {
            uint8_t s = pcm.data[pcm.pos++];
            tje_ymfm_write(0, 0x2A, s);
        } else {
            pcm_stop_dac();
            break;
        }
    }
}

/* ------------------------------------------------------------------------- */
/* Public interface                                                           */
/* ------------------------------------------------------------------------- */

void tje_audio_reset(void)
{
    tje_ymfm_reset();
    psg_chip_reset();
    memset(&pcm, 0, sizeof(pcm));
    psg_prog_active = 0;
    psg_prog_pos = psg_prog_len = 0;
    psg_prog_acc = psg_prog_wait = 0.0;
    psg_restore_noise = 0;
    psg_stuck_active = 0;
}

void tje_audio_ym_write(int port, uint8_t reg, uint8_t val)
{
    if (port > 1) port = 0;
    tje_ymfm_write(port, reg, val);
}

void tje_audio_psg_effect(uint8_t id)
{
    pcm_stop_dac();
    prog_init();
    prog_silence(); /* dispatch always calls SilencePSG first */
    psg_stuck_active = 0;
    if (id >= 30) {
        /* Original driver bug: invalid IDs leave Z80PSGActive set. */
        psg_stuck_active = 1;
    } else {
        build_psg_effect(id);
        if (psg_restore_noise) {
            prog_byte(0xE7); prog_byte(0xCF); prog_byte(0x07); prog_byte(0xF4);
        }
        prog_finish();
    }
    psg_prog_len = pprog_len;
    psg_prog_pos = 0;
    psg_prog_acc = 0.0;
    psg_prog_wait = 0.0;
    psg_prog_active = (psg_prog_len > 0 || psg_stuck_active);
    /* Execute zero-delay writes at dispatch time, matching the Z80 servicing
     * the mailbox immediately. PSG_SILENCE finishes here and clears active
     * instead of blocking a same-frame music percussion PCM request. */
    if (psg_prog_active)
        psg_prog_tick(0.0);
}

void tje_audio_pcm_start(const void *pcm_header, uint8_t command)
{
    (void)command;
    if (!pcm_header) return;
    const uint8_t *p = (const uint8_t *)pcm_header;
    int len = ((int)p[0] << 8) | p[1];
    if (len <= 0 || len > 200000) return;
    pcm_stop_dac();
    pcm.data = p + 2;
    pcm.len = len;
    pcm.pos = 0;
    pcm.acc = 0.0;
    pcm.active = 1;
    /* Enable the YM2612 DAC; ymfm routes channel 6 to both outputs. */
    tje_ymfm_write(0, 0x2B, 0x80);
}

void tje_audio_z80_command(uint8_t cmd) { (void)cmd; }

int tje_audio_psg_active(void)
{
    /* Mirrors Z80PSGActive: PCM playback is not part of this status. A new
     * percussion command may preempt an already-running PCM sample. */
    return psg_prog_active;
}

int tje_audio_psg_status(void)
{
    return psg_prog_active ? 1 : 0;
}

int16_t *tje_native_audio_buffer(int *max_frames);

void tje_audio_frame_tick(int samples)
{
    int maxf = 0;
    int16_t *buf = tje_native_audio_buffer(&maxf);
    if (!buf) return;
    if (samples > maxf) samples = maxf;
    const double z80_per_sample = Z80_CLOCK / AUDIO_RATE;

    for (int i = 0; i < samples; ++i) {
        pcm_tick();
        psg_prog_tick(z80_per_sample);

        int16_t fl = 0, fr = 0;
        tje_ymfm_generate(&fl, &fr, 1);
        float psg = psg_chip_sample();

        int32_t l = (int32_t)fl + (int32_t)psg;
        int32_t r = (int32_t)fr + (int32_t)psg;
        if (l > 32767) l = 32767;
        if (l < -32768) l = -32768;
        if (r > 32767) r = 32767;
        if (r < -32768) r = -32768;
        buf[i * 2 + 0] = (int16_t)l;
        buf[i * 2 + 1] = (int16_t)r;
    }
}


/* ------------------------------------------------------------------------- */
/* Save-state serialization for the native audio driver                       */
/* ------------------------------------------------------------------------- */

typedef struct {
    NativePsgChip psg;
    PsgEvent prog[PSG_MAX_EVENTS];
    int32_t pprog_len;
    uint32_t pprog_pending;
    int32_t restore_noise;
    int32_t stuck_active;
    int32_t prog_active;
    int32_t prog_pos;
    int32_t prog_len;
    double prog_acc;
    double prog_wait;
    uint32_t pcm_data_addr;
    int32_t pcm_len;
    int32_t pcm_pos;
    double pcm_acc;
    int32_t pcm_active;
} TjeAudioState;

size_t tje_audio_state_size(void)
{
    return sizeof(TjeAudioState) + tje_ymfm_state_size();
}

void tje_audio_save_state(void *dst)
{
    if (!dst) return;
    TjeAudioState st;
    memset(&st, 0, sizeof(st));
    st.psg = psg_chip;
    memcpy(st.prog, pprog, sizeof(pprog));
    st.pprog_len = pprog_len;
    st.pprog_pending = pprog_pending;
    st.restore_noise = psg_restore_noise;
    st.stuck_active = psg_stuck_active;
    st.prog_active = psg_prog_active;
    st.prog_pos = psg_prog_pos;
    st.prog_len = psg_prog_len;
    st.prog_acc = psg_prog_acc;
    st.prog_wait = psg_prog_wait;
    st.pcm_data_addr = (uint32_t)(uintptr_t)pcm.data;
    st.pcm_len = pcm.len;
    st.pcm_pos = pcm.pos;
    st.pcm_acc = pcm.acc;
    st.pcm_active = pcm.active;
    memcpy(dst, &st, sizeof(st));
    tje_ymfm_save_state((uint8_t *)dst + sizeof(st), tje_ymfm_state_size());
}

int tje_audio_load_state(const void *src, size_t len)
{
    if (!src || len < sizeof(TjeAudioState))
        return 0;
    TjeAudioState st;
    memcpy(&st, src, sizeof(st));
    if (!tje_ymfm_load_state((const uint8_t *)src + sizeof(st), len - sizeof(st)))
        return 0;
    psg_chip = st.psg;
    memcpy(pprog, st.prog, sizeof(pprog));
    pprog_len = st.pprog_len;
    pprog_pending = st.pprog_pending;
    psg_restore_noise = st.restore_noise;
    psg_stuck_active = st.stuck_active;
    psg_prog_active = st.prog_active;
    psg_prog_pos = st.prog_pos;
    psg_prog_len = st.prog_len;
    psg_prog_acc = st.prog_acc;
    psg_prog_wait = st.prog_wait;
    pcm.data = (const uint8_t *)(uintptr_t)st.pcm_data_addr;
    pcm.len = st.pcm_len;
    pcm.pos = st.pcm_pos;
    pcm.acc = st.pcm_acc;
    pcm.active = st.pcm_active;
    return 1;
}
