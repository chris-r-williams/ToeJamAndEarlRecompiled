/* Thin C adapter around ymfm's YM2612 core (BSD-3-Clause, see third_party/ymfm).
 * It presents the native audio driver with a simple write/register interface
 * and resamples the chip's native 53.267 kHz output to the 48 kHz mixer rate. */
#include "ymfm_opn.h"

#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

namespace {
class TjeYmInterface : public ymfm::ymfm_interface {
};

TjeYmInterface *g_intf = nullptr;
ymfm::ym2612 *g_chip = nullptr;
double g_frac = 0.0;
int32_t g_prev_l = 0, g_prev_r = 0;
int32_t g_next_l = 0, g_next_r = 0;
bool g_inited = false;

constexpr double kYmClock = 7670453.0;
constexpr double kYmNativeRate = kYmClock / 144.0;
constexpr double kOutRate = 48000.0;
constexpr double kRatio = kYmNativeRate / kOutRate;

void generate_native(int32_t *l, int32_t *r)
{
    ymfm::ym2612::output_data out;
    if (g_chip)
        g_chip->generate(&out, 1);
    else
        out.clear();
    *l = out.data[0];
    *r = out.data[1];
}
}

extern "C" {

void tje_ymfm_reset(void)
{
    if (!g_intf)
        g_intf = new TjeYmInterface();
    if (g_chip)
        delete g_chip;
    g_chip = new ymfm::ym2612(*g_intf);
    g_chip->reset();
    g_frac = 0.0;
    generate_native(&g_next_l, &g_next_r);
    g_prev_l = g_next_l;
    g_prev_r = g_next_r;
    g_inited = true;
}

void tje_ymfm_write(int port, unsigned char reg, unsigned char val)
{
    if (!g_chip)
        tje_ymfm_reset();
    unsigned int base = port ? 2u : 0u;
    g_chip->write(base + 0, reg);
    g_chip->write(base + 1, val);
    /* The Z80 PCM player only enables DAC channel 6; make sure channel 6 is
     * routed to both outputs whenever the DAC is enabled. */
    if (!port && reg == 0x2B && (val & 0x80)) {
        g_chip->write(2, 0xB6);
        g_chip->write(3, 0xC0);
    }
}

void tje_ymfm_generate(int16_t *left, int16_t *right, int frames)
{
    if (!g_inited)
        tje_ymfm_reset();
    for (int i = 0; i < frames; ++i) {
        while (g_frac >= 1.0) {
            g_prev_l = g_next_l;
            g_prev_r = g_next_r;
            generate_native(&g_next_l, &g_next_r);
            g_frac -= 1.0;
        }
        double f = g_frac;
        double l = (double)g_prev_l + ((double)g_next_l - (double)g_prev_l) * f;
        double r = (double)g_prev_r + ((double)g_next_r - (double)g_prev_r) * f;
        if (l > 32767.0) l = 32767.0;
        if (l < -32768.0) l = -32768.0;
        if (r > 32767.0) r = 32767.0;
        if (r < -32768.0) r = -32768.0;
        left[i] = (int16_t)l;
        right[i] = (int16_t)r;
        g_frac += kRatio;
    }
}


namespace {
struct YmfmStateHeader {
    uint32_t version;
    uint32_t chip_size;
    double frac;
    int32_t prev_l, prev_r, next_l, next_r;
    uint32_t inited;
};
constexpr uint32_t kYmfmStateVersion = 1;
size_t g_state_size_cache = 0;
}

extern "C" size_t tje_ymfm_state_size(void)
{
    if (!g_chip)
        tje_ymfm_reset();
    if (g_state_size_cache == 0) {
        std::vector<uint8_t> buf;
        ymfm::ymfm_saved_state st(buf, true);
        g_chip->save_restore(st);
        g_state_size_cache = sizeof(YmfmStateHeader) + buf.size();
    }
    return g_state_size_cache;
}

extern "C" int tje_ymfm_save_state(void *dst, size_t cap)
{
    if (!dst || !g_chip)
        return 0;
    std::vector<uint8_t> buf;
    ymfm::ymfm_saved_state st(buf, true);
    g_chip->save_restore(st);
    if (cap < sizeof(YmfmStateHeader) + buf.size())
        return 0;
    YmfmStateHeader h;
    memset(&h, 0, sizeof(h));
    h.version = kYmfmStateVersion;
    h.chip_size = (uint32_t)buf.size();
    h.frac = g_frac;
    h.prev_l = g_prev_l; h.prev_r = g_prev_r;
    h.next_l = g_next_l; h.next_r = g_next_r;
    h.inited = g_inited ? 1u : 0u;
    memcpy(dst, &h, sizeof(h));
    if (!buf.empty())
        memcpy((uint8_t *)dst + sizeof(h), buf.data(), buf.size());
    return 1;
}

extern "C" int tje_ymfm_load_state(const void *src, size_t len)
{
    if (!src || len < sizeof(YmfmStateHeader))
        return 0;
    YmfmStateHeader h;
    memcpy(&h, src, sizeof(h));
    if (h.version != kYmfmStateVersion || len != sizeof(YmfmStateHeader) + h.chip_size)
        return 0;
    if (!g_chip)
        tje_ymfm_reset();
    std::vector<uint8_t> buf(h.chip_size);
    if (h.chip_size)
        memcpy(buf.data(), (const uint8_t *)src + sizeof(h), h.chip_size);
    ymfm::ymfm_saved_state st(buf, false);
    g_chip->save_restore(st);
    g_frac = h.frac;
    g_prev_l = h.prev_l; g_prev_r = h.prev_r;
    g_next_l = h.next_l; g_next_r = h.next_r;
    g_inited = h.inited != 0;
    return 1;
}
}
