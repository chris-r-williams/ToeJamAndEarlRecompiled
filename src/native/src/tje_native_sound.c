/* Native port of the game's 68000 sound sequencer and FM/PSG/PCM scheduler.
 * The 68k sound code is source-ported 1:1 to C; hardware register writes go
 * to the native synthesizer in tje_native_audio.c. */
#include "tje_native_internal.h"
#include "tje_native_hw.h"
#include "sound_types.h"

#include <stdint.h>
#include <string.h>

/* Game data and work-RAM symbols. */
extern unsigned char FMPatches[];
extern unsigned char InstrumentSelectionMaps[14][16];
extern char SongChannelTemplates[][228];
extern char SfxChannelTemplates[];
extern char *SfxChannelTemplatePointers[];
extern unsigned char SfxChannelTemplateCounts[];
extern char MusicInitialState[];
extern char Sfx_JamRecordScratch[];
extern char Sfx_JamClap[];
extern char Sfx_JamBassDrum[];
extern char Sfx_JamSnareDrum[];

extern char gMusicFmChannelOwners[]; /* six 32-bit pointers */
extern unsigned char gFmChannelKeyMasks[6];
extern short gMusicChannelScanCountMinusOne;
extern struct music_channel_reset gMusicChannels[6];
extern char gFmEffectChannels[]; /* three 38-byte records after gMusicChannels */
extern short gMusicAlternateTemplateBankEnabled;
extern short gBoomBoxMusicTemplateHold;
extern char gCurrentMusicSelection;
extern char gMusicAnimationChannel;
extern char gMusicAnimationEvent;
extern short gMusicTemplateRestartState;
extern short gFmEffectTemplateStatus;
extern short gFmChannelReleaseRequested;
extern short gMusicTrackResetRequested;
extern short gPendingFmEffect;
extern long gPendingPcmSample;
extern short gPendingPsgEffect;
extern short gPsgEffectStatus;
extern short gPcmEffectCooldownTicks;
extern short gPcmBlocksSequencer;

#define MC_SIZE 0x26
#define MC_STREAM 0x04
#define MC_CALLBACK 0x08
#define MC_HWCHAN 0x0c
#define MC_PRIORITY 0x0d
#define MC_PATCH 0x0e
#define MC_WAIT 0x0f
#define MC_FREQ_HI 0x10
#define MC_FREQ_LO 0x11
#define MC_NOTE_ACTIVE 0x12
#define MC_SELECTED 0x13
#define MC_LOOP_DEPTH 0x14
#define MC_LOOP_LO_BASE 0x15
#define MC_LOOP_PUSH_HI_BASE 0x16
#define MC_LOOP_PUSH_LO_BASE 0x17

#define FM_CHANNEL_COUNT 6
#define FM_PATCH_SIZE 0x26
#define SFX_CHANNEL_SIZE 0x26
#define SOUND_REQUEST_NONE 0xffff

static inline void *load_ptr(const void *p)
{
    void *v;
    memcpy(&v, p, sizeof(v));
    return v;
}
static inline void store_ptr(void *p, void *v)
{
    memcpy(p, &v, sizeof(v));
}

static inline void store_ptr_offset(void *base, size_t off, void *v)
{
    memcpy((char *)base + off, &v, sizeof(v));
}

static inline void add_byte(char *p, int delta)
{
    *p = (char)(*p + delta);
}

/* Forward declarations for the sequencer helpers. */
void AudioReleaseAllFmChannels(void);
void AudioWriteFmChannelReleaseMask(long channel);
void SetupYM2612(long channel, long patch_index, long freq_hi, long freq_lo);
void YM2612UpdateFrequency(long channel, long freq_hi, long freq_lo);
void AudioLoadPendingChannelTemplateEffect(void);
void AudioSubmitPendingPcmSample(void);
void AudioTrySubmitSequencerPcmSample(const void *sample);
void AudioSubmitPendingIndexedCommand(void);
void MusicClearTrackPointers(void);
void MusicRestoreInitialState(void);
void MusicSelectSongTemplateBank(short selection);
void MusicLoadSongChannelTemplates(int selection);

void LoadSoundDriverToZ80(void)
{
    tje_audio_reset();
    gMusicTemplateRestartState = 2;
}

void MusicRestoreInitialState(void)
{
    /* First 0x2e bytes are the driver globals/owner table; the scan count at
     * 0x2e is stored big-endian in ROM and must be made host-endian. */
    memcpy(gMusicFmChannelOwners, MusicInitialState, 0x2e);
    uint16_t scan = (uint16_t)(((uint8_t)MusicInitialState[0x2e] << 8) |
                               (uint8_t)MusicInitialState[0x2f]);
    memcpy(gMusicFmChannelOwners + 0x2e, &scan, sizeof(scan));
    memcpy(gMusicChannels, MusicInitialState + 0x30, 228);
}

void MusicClearTrackPointers(void)
{
    char *owners = gMusicFmChannelOwners;
    for (int i = 0; i < FM_CHANNEL_COUNT; ++i) {
        store_ptr(owners + i * 4, 0);
        store_ptr((char *)gMusicChannels + i * MC_SIZE + MC_STREAM, 0);
    }
    gMusicTrackResetRequested = 0;
}

void AudioReleaseAllFmChannels(void)
{
    for (int ch = FM_CHANNEL_COUNT - 1; ch >= 0; --ch)
        AudioWriteFmChannelReleaseMask(ch);
    gFmChannelReleaseRequested = 0;
}

void AudioLoadPendingChannelTemplateEffect(void)
{
    char *aux = gFmEffectChannels;
    if (load_ptr(aux + 0 * MC_SIZE + MC_STREAM)) {
        AudioWriteFmChannelReleaseMask(2);
        store_ptr(gMusicFmChannelOwners + 2 * 4, 0);
    }
    if (load_ptr(aux + 1 * MC_SIZE + MC_STREAM)) {
        AudioWriteFmChannelReleaseMask(3);
        store_ptr(gMusicFmChannelOwners + 3 * 4, 0);
    }
    if (load_ptr(aux + 2 * MC_SIZE + MC_STREAM)) {
        AudioWriteFmChannelReleaseMask(1);
        store_ptr(gMusicFmChannelOwners + 1 * 4, 0);
    }
    memset(aux, 0, 3 * MC_SIZE);
    short req = gPendingFmEffect;
    gFmEffectTemplateStatus = req;
    if (req != 0) {
        if (req > 0 && req < 23) {
            int count = SfxChannelTemplateCounts[(unsigned)req];
            const char *src = (const char *)SfxChannelTemplatePointers[(unsigned)req];
            if (src && count > 0)
                memcpy(aux, src, (size_t)count * MC_SIZE);
        }
    }
    gPendingFmEffect = (short)SOUND_REQUEST_NONE;
}

void SetupYM2612(long channel, long patch_index, long freq_hi, long freq_lo)
{
    if ((char)channel == gMusicAnimationChannel)
        gMusicAnimationEvent = 1;
    int ch = (short)channel;
    if (ch >= FM_CHANNEL_COUNT) return;
    int patch = (short)patch_index;
    const uint8_t *p = FMPatches + (unsigned)(patch & 0xFFFF) * FM_PATCH_SIZE;
    gFmChannelKeyMasks[ch] = p[0x25];
    int bank = (ch >= 3) ? 1 : 0;
    int mode = 0;
    if (ch == 2) mode = p[1];
    int ch_in_bank = ch;
    if (bank) ch_in_bank -= 3;

    tje_audio_ym_write(0, 0x22, p[0]);
    tje_audio_ym_write(0, 0x27, (uint8_t)mode);
    const uint8_t *q = p + 2;
    tje_audio_ym_write(bank, (uint8_t)(0xB0 + ch_in_bank), *q++);
    tje_audio_ym_write(bank, (uint8_t)(0xB4 + ch_in_bank), *q++);
    for (int op = 0; op < 4; ++op) {
        int base = op * 4;
        tje_audio_ym_write(bank, (uint8_t)(0x30 + base + ch_in_bank), *q++);
        tje_audio_ym_write(bank, (uint8_t)(0x40 + base + ch_in_bank), *q++);
        tje_audio_ym_write(bank, (uint8_t)(0x50 + base + ch_in_bank), *q++);
        tje_audio_ym_write(bank, (uint8_t)(0x60 + base + ch_in_bank), *q++);
        tje_audio_ym_write(bank, (uint8_t)(0x70 + base + ch_in_bank), *q++);
        tje_audio_ym_write(bank, (uint8_t)(0x80 + base + ch_in_bank), *q++);
        tje_audio_ym_write(bank, (uint8_t)(0x90 + base + ch_in_bank), 0);
    }
    /* q now points at the channel-3 frequency tail (8 bytes). */
    if (mode != 0) {
        tje_audio_ym_write(bank, 0xA6, q[1]);
        tje_audio_ym_write(bank, 0xA2, q[0]);
        tje_audio_ym_write(bank, 0xAC, q[3]);
        tje_audio_ym_write(bank, 0xA8, q[2]);
        tje_audio_ym_write(bank, 0xAD, q[5]);
        tje_audio_ym_write(bank, 0xA9, q[4]);
        tje_audio_ym_write(bank, 0xAE, q[7]);
        tje_audio_ym_write(bank, 0xAA, q[6]);
    } else {
        tje_audio_ym_write(bank, (uint8_t)(0xA4 + ch_in_bank), (uint8_t)freq_hi);
        tje_audio_ym_write(bank, (uint8_t)(0xA0 + ch_in_bank), (uint8_t)freq_lo);
    }
    uint8_t key = (uint8_t)((p[0x24] << 4) | (ch >= 3 ? (ch + 1) : ch));
    key &= 0xF7; /* channel code */
    tje_audio_ym_write(0, 0x28, key);
    tje_audio_ym_write(0, 0x2A, 0);
}

void AudioWriteFmChannelReleaseMask(long channel)
{
    int ch = (short)channel;
    if (ch >= FM_CHANNEL_COUNT) return;
    uint8_t mask = gFmChannelKeyMasks[ch];
    int code = ch;
    if (code >= 3) code++;
    uint8_t val = (uint8_t)(((mask << 4) & 0xF0) | (code & 7));
    tje_audio_ym_write(0, 0x28, val);
    tje_audio_ym_write(0, 0x2A, 0);
}

void YM2612UpdateFrequency(long channel, long freq_hi, long freq_lo)
{
    int ch = (short)channel;
    if (ch >= FM_CHANNEL_COUNT) return;
    int bank = (ch >= 3);
    int c = bank ? ch - 3 : ch;
    tje_audio_ym_write(bank, (uint8_t)(0xA4 + c), (uint8_t)freq_hi);
    tje_audio_ym_write(bank, (uint8_t)(0xA0 + c), (uint8_t)freq_lo);
    tje_audio_ym_write(0, 0x2A, 0);
}

static void audio_try_submit_sequencer_pcm(const void *sample)
{
    if (gPcmEffectCooldownTicks) return;
    if (gMusicAlternateTemplateBankEnabled) return;
    if (tje_audio_psg_active()) return;
    tje_audio_pcm_start(sample, 2);
}

void AudioSubmitPendingPcmSample(void)
{
    const char *sample = (const char *)gPendingPcmSample;
    if (!sample) return;
    tje_audio_pcm_start(sample, 2);
    uint16_t len = (uint16_t)(((uint8_t)sample[0] << 8) | (uint8_t)sample[1]);
    gPcmEffectCooldownTicks = (short)(len / 0x8a + 5);
    gPendingPsgEffect = (short)SOUND_REQUEST_NONE;
    gPendingPcmSample = 0;
}

void AudioTrySubmitSequencerPcmSample(const void *sample)
{
    audio_try_submit_sequencer_pcm(sample);
}

void AudioSubmitPendingIndexedCommand(void)
{
    short effect = gPendingPsgEffect;
    if (effect >= 0)
        tje_audio_psg_effect((uint8_t)effect);
    gPsgEffectStatus = 15;
    gPendingPsgEffect = (short)SOUND_REQUEST_NONE;
}

void AudioRetryPendingPcmMailbox(void) {}
void AudioRetryPendingPsgMailbox(void) {}

void MusicSelectSongTemplateBank(short selection)
{
    gMusicTemplateRestartState = 2;
    if (gMusicAlternateTemplateBankEnabled)
        selection = (short)(selection + 7);
    MusicLoadSongChannelTemplates(selection);
}

void MusicLoadSongChannelTemplates(int selection)
{
    AudioReleaseAllFmChannels();
    MusicRestoreInitialState();
    uint32_t offset = (uint32_t)((uint16_t)selection) * 228u;
    const char *src = &SongChannelTemplates[0][0] + offset;
    memcpy(gMusicChannels, src, 228);
}

void MusicProcessTemplateRestartHook(void *record)
{
    (void)record;
    /* Callback is invoked with the channel record pointer on the stack. */
    char *rec = (char *)record;
    store_ptr(rec + MC_CALLBACK, 0);
    unsigned sel = (unsigned char)gCurrentMusicSelection;
    --gMusicTemplateRestartState;
    if (gMusicTemplateRestartState == 0)
        goto schedule_next;
    if (gMusicTemplateRestartState == (short)-2) {
        if (gMusicAlternateTemplateBankEnabled) return;
        MusicSelectSongTemplateBank((short)sel);
        return;
    }
    return;
schedule_next:
    if (gBoomBoxMusicTemplateHold) {
        gMusicTemplateRestartState = 1;
        return;
    }
    sel = (sel + 7) & 0xFF;
    MusicLoadSongChannelTemplates((int)sel);
}

void MusicUpdateSequencer(void)
{
    if (gFmChannelReleaseRequested)
        AudioReleaseAllFmChannels();
    if (gMusicTrackResetRequested)
        MusicClearTrackPointers();
    if (gPendingFmEffect >= 0)
        AudioLoadPendingChannelTemplateEffect();
    if (gPendingPcmSample != 0)
        AudioSubmitPendingPcmSample();
    else if (gPendingPsgEffect >= 0)
        AudioSubmitPendingIndexedCommand();
    if (gPsgEffectStatus)
        --gPsgEffectStatus;
    if (gPcmEffectCooldownTicks) {
        --gPcmEffectCooldownTicks;
        if (gPcmBlocksSequencer) {
            if (gPcmEffectCooldownTicks)
                return;
            gPcmBlocksSequencer = 0;
        }
    }

    int count = gMusicChannelScanCountMinusOne;
    if (count < 0) count = 0;
    if (count > 8) count = 8;
    char *chan = (char *)gMusicChannels;
    char **owners = (char **)(void *)gMusicFmChannelOwners;

    /* Choose one owner for each FM channel by signed priority. */
    for (int i = 0; i <= count; ++i) {
        char *rec = chan + i * MC_SIZE;
        if (!load_ptr(rec + MC_STREAM)) continue;
        int hw = (unsigned char)rec[MC_HWCHAN];
        if (hw >= FM_CHANNEL_COUNT) hw &= 7;
        if (hw >= FM_CHANNEL_COUNT) continue;
        signed char pri = (signed char)rec[MC_PRIORITY];
        char *owner = owners[hw];
        if (!owner) {
            rec[MC_SELECTED] = 1;
            owners[hw] = rec;
        } else {
            signed char owner_pri = (signed char)owner[MC_PRIORITY];
            if (pri >= owner_pri) {
                owner[MC_SELECTED] = 0;
                rec[MC_SELECTED] = 1;
                owners[hw] = rec;
            } else {
                rec[MC_SELECTED] = 0;
                owner[MC_SELECTED] = 1;
            }
        }
    }

    /* Process each live stream. */
    for (int i = 0; i <= count; ++i) {
        char *rec = chan + i * MC_SIZE;
        uint8_t *stream = (uint8_t *)load_ptr(rec + MC_STREAM);
        if (!stream) continue;
        int do_tick = 0;
        if ((signed char)rec[MC_WAIT] > 0) {
            do_tick = 1;
        } else {
            for (;;) {
                int8_t op = (int8_t)*stream++;
                if (op < 0) {
                    rec[MC_WAIT] = (char)(op & 0x7f);
                    store_ptr(rec + MC_STREAM, stream);
                    do_tick = 1;
                    break;
                }
                if (op == 0) {
                    if (rec[MC_SELECTED]) {
                        int hw = (unsigned char)rec[MC_HWCHAN];
                        if (hw < FM_CHANNEL_COUNT) {
                            owners[hw] = 0;
                            AudioWriteFmChannelReleaseMask(hw);
                        }
                    }
                    store_ptr(rec + MC_STREAM, 0);
                    store_ptr(rec + MC_CALLBACK, 0);
                    rec[MC_NOTE_ACTIVE] = 0;
                    rec[MC_SELECTED] = 0;
                    gFmEffectTemplateStatus = 0;
                    do_tick = 0;
                    break;
                }
                if (op == 1) {
                    uint8_t hi = *stream++;
                    uint8_t lo = *stream++;
                    rec[MC_FREQ_HI] = (char)hi;
                    rec[MC_FREQ_LO] = (char)lo;
                    rec[MC_NOTE_ACTIVE] = 1;
                    if (rec[MC_SELECTED])
                        SetupYM2612((unsigned char)rec[MC_HWCHAN],
                                    (unsigned char)rec[MC_PATCH], hi, lo);
                } else if (op == 2) {
                    if (rec[MC_SELECTED])
                        AudioWriteFmChannelReleaseMask((unsigned char)rec[MC_HWCHAN]);
                    rec[MC_NOTE_ACTIVE] = 0;
                } else if (op == 3) {
                    uint8_t hi = *stream++;
                    uint8_t lo = *stream++;
                    rec[MC_FREQ_HI] = (char)hi;
                    rec[MC_FREQ_LO] = (char)lo;
                    if (rec[MC_SELECTED])
                        YM2612UpdateFrequency((unsigned char)rec[MC_HWCHAN], hi, lo);
                } else if (op == 4) {
                    int idx = (int)(int8_t)*stream++;
                    int sel = (int)(int8_t)gCurrentMusicSelection;
                    int idx2 = (int16_t)((sel << 4) + idx);
                    uint8_t patch = InstrumentSelectionMaps[0][0];
                    if (idx2 >= 0 && idx2 < 14 * 16) {
                        patch = ((const uint8_t *)InstrumentSelectionMaps)[idx2];
                    } else {
                        patch = ((const uint8_t *)InstrumentSelectionMaps)[idx2 & 0xFF];
                    }
                    rec[MC_PATCH] = (char)patch;
                } else if (op == 5) {
                    int depth = (int)(int8_t)rec[MC_LOOP_DEPTH];
                    int off = depth * 2;
                    rec[MC_LOOP_PUSH_HI_BASE + off] = (char)*stream++;
                    rec[MC_LOOP_PUSH_LO_BASE + off] = (char)*stream++;
                    rec[MC_LOOP_DEPTH] = (char)(depth + 1);
                } else if (op == 6) {
                    int disp = (int16_t)(((uint16_t)stream[0] << 8) | stream[1]);
                    stream += 2;
                    int depth = (int)(int8_t)rec[MC_LOOP_DEPTH];
                    int off = 2 * depth;
                    int counter = (int16_t)(((uint16_t)(uint8_t)rec[MC_LOOP_DEPTH + off] << 8) |
                                            (uint8_t)rec[MC_LOOP_LO_BASE + off]);
                    counter = (int16_t)(counter - 1);
                    if (counter > 0) {
                        rec[MC_LOOP_DEPTH + off] = (char)((uint16_t)counter >> 8);
                        rec[MC_LOOP_LO_BASE + off] = (char)(counter & 0xFF);
                        stream = (uint8_t *)((uintptr_t)stream + 3 + (intptr_t)disp);
                    }
                } else if (op == 7) {
                    if ((uintptr_t)stream & 1u) stream++;
                    memcpy(rec + MC_CALLBACK, stream, 4);
                    stream += 4;
                } else if (op == 8) {
                    int disp = (int16_t)(((uint16_t)stream[0] << 8) | stream[1]);
                    stream += 2;
                    stream = (uint8_t *)((uintptr_t)stream + (intptr_t)disp);
                } else if (op == 9) {
                    audio_try_submit_sequencer_pcm(Sfx_JamRecordScratch);
                } else if (op == 10) {
                    audio_try_submit_sequencer_pcm(Sfx_JamClap);
                } else if (op == 11) {
                    audio_try_submit_sequencer_pcm(Sfx_JamBassDrum);
                    gMusicAnimationEvent = 1;
                } else if (op == 12) {
                    audio_try_submit_sequencer_pcm(Sfx_JamSnareDrum);
                }
                store_ptr(rec + MC_STREAM, stream);
            }
        }
        if (do_tick) {
            rec[MC_WAIT] = (char)(rec[MC_WAIT] - 1);
            void *cb = load_ptr(rec + MC_CALLBACK);
            if (cb) {
                void (*fn)(void *) = (void (*)(void *))cb;
                fn(rec);
            }
        }
    }
}
