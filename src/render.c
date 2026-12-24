#include "render.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    int i0, i1;
    uint16_t w0, w1; /* weights 0..256 (w0 + w1 == 256) */
} Tap;

struct TjeRenderer {
    SDL_Renderer *sdl;

    uint32_t *src_rgba;
    size_t src_cap;
    uint32_t *scaled;
    size_t scaled_cap;
    uint32_t *aux;
    size_t aux_cap;
    uint32_t *out;
    size_t out_cap;

    uint32_t *winbuf;
    size_t winbuf_cap;
    uint32_t *expand;
    size_t expand_cap;
    SDL_Texture *wintex;
    int wintex_w, wintex_h;

    Tap *xtaps;
    size_t xtaps_cap;
    Tap *ytaps;
    size_t ytaps_cap;
    int tap_sw, tap_sh, tap_dw, tap_dh;
    double tap_sharp;
    bool tap_valid;
    uint16_t *xgrid;
    size_t xgrid_cap;
    uint16_t *ygrid;
    size_t ygrid_cap;
    uint16_t scan_lut[256];
};

static void *ensure_buf(void **ptr, size_t *cap, size_t need)
{
    if (*cap >= need)
        return *ptr;
    void *n = realloc(*ptr, need);
    if (!n)
        return NULL;
    *ptr = n;
    *cap = need;
    return n;
}

const char *tje_scale_mode_name(TjeScaleMode mode)
{
    switch (mode) {
    case TJE_SCALE_NEAREST: return "Nearest";
    case TJE_SCALE_BILINEAR: return "Bilinear";
    case TJE_SCALE_SHARP: return "Sharp";
    case TJE_SCALE_SCALE2X: return "Scale2x";
    case TJE_SCALE_SCALE3X: return "Scale3x";
    case TJE_SCALE_EAGLE2X: return "Eagle 2x";
    case TJE_SCALE_CRT: return "CRT";
    case TJE_SCALE_LCD: return "LCD Grid";
    case TJE_SCALE_PIXELART: return "Pixel Art";
    default: return "Unknown";
    }
}

TjeScaleMode tje_scale_mode_from_string(const char *s)
{
    if (!s) return TJE_SCALE_NEAREST;
    char buf[64];
    size_t n = 0;
    for (const char *p = s; *p && n + 1 < sizeof(buf); ++p) {
        if (*p != ' ' && *p != '-' && *p != '_')
            buf[n++] = (char)((*p >= 'A' && *p <= 'Z') ? *p - 'A' + 'a' : *p);
    }
    buf[n] = 0;
    if (!strcmp(buf, "nearest") || !strcmp(buf, "sharpnearest") || !strcmp(buf, "pixelperfect")) return TJE_SCALE_NEAREST;
    if (!strcmp(buf, "bilinear") || !strcmp(buf, "linear") || !strcmp(buf, "smooth")) return TJE_SCALE_BILINEAR;
    if (!strcmp(buf, "sharp") || !strcmp(buf, "sharpbilinear")) return TJE_SCALE_SHARP;
    if (!strcmp(buf, "scale2x") || !strcmp(buf, "epx") || !strcmp(buf, "scale2xepx") || !strcmp(buf, "advmame2x")) return TJE_SCALE_SCALE2X;
    if (!strcmp(buf, "scale3x") || !strcmp(buf, "scale3xepx") || !strcmp(buf, "advmame3x")) return TJE_SCALE_SCALE3X;
    if (!strcmp(buf, "eagle") || !strcmp(buf, "eagle2x") || !strcmp(buf, "eagle2")) return TJE_SCALE_EAGLE2X;
    if (!strcmp(buf, "crt") || !strcmp(buf, "scanlines") || !strcmp(buf, "crtscanlines")) return TJE_SCALE_CRT;
    if (!strcmp(buf, "lcd") || !strcmp(buf, "lcdgrid")) return TJE_SCALE_LCD;
    if (!strcmp(buf, "pixelart") || !strcmp(buf, "sdlpixelart")) return TJE_SCALE_PIXELART;
    int v = atoi(buf);
    if (v >= 0 && v < TJE_SCALE_COUNT) return (TjeScaleMode)v;
    return TJE_SCALE_NEAREST;
}

TjeRenderer *tje_renderer_create(SDL_Renderer *sdl)
{
    TjeRenderer *r = (TjeRenderer *)calloc(1, sizeof(TjeRenderer));
    if (!r)
        return NULL;
    r->sdl = sdl;
    for (int i = 0; i < 256; ++i) {
        double frac = (i + 0.5) / 256.0;
        double s = sin(M_PI * frac);
        int v = (int)(0.74 * 256.0 + 0.26 * 256.0 * s + 0.5);
        if (v < 0) v = 0;
        if (v > 256) v = 256;
        r->scan_lut[i] = (uint16_t)v;
    }
    return r;
}

void tje_renderer_destroy(TjeRenderer *r)
{
    if (!r)
        return;
    if (r->wintex)
        SDL_DestroyTexture(r->wintex);
    free(r->src_rgba);
    free(r->scaled);
    free(r->aux);
    free(r->out);
    free(r->winbuf);
    free(r->expand);
    free(r->xtaps);
    free(r->ytaps);
    free(r->xgrid);
    free(r->ygrid);
    free(r);
}

static void convert_rgb565(const uint16_t *src, int w, int h, uint32_t *dst)
{
    size_t n = (size_t)w * h;
    for (size_t i = 0; i < n; ++i) {
        uint16_t p = src[i];
        uint32_t r5 = (p >> 11) & 31u;
        uint32_t g6 = (p >> 5) & 63u;
        uint32_t b5 = p & 31u;
        uint32_t r = (r5 << 3) | (r5 >> 2);
        uint32_t g = (g6 << 2) | (g6 >> 4);
        uint32_t b = (b5 << 3) | (b5 >> 2);
        dst[i] = 0xFF000000u | (r << 16) | (g << 8) | b;
    }
}

static void compute_dest_rect(int sw, int sh, int ww, int wh, int filter_factor,
                              bool integer_scale, int *out_x, int *out_y,
                              int *out_w, int *out_h)
{
    bool wide = sw > 320;
    double aspect = wide ? (16.0 / 9.0) : (4.0 / 3.0);
    if (integer_scale && filter_factor > 0) {
        int uw = sw * filter_factor;
        int uh = sh * filter_factor;
        int k = ww / uw;
        int ky = wh / uh;
        if (ky < k) k = ky;
        if (k < 1) k = 1;
        int dw = uw * k;
        int dh = uh * k;
        *out_x = (ww - dw) / 2;
        *out_y = (wh - dh) / 2;
        *out_w = dw;
        *out_h = dh;
        return;
    }
    int dw = (int)((double)wh * aspect + 0.5);
    int dh = wh;
    if (dw > ww) {
        dw = ww;
        dh = (int)((double)ww / aspect + 0.5);
    }
    if (dw < 1) dw = 1;
    if (dh < 1) dh = 1;
    *out_x = (ww - dw) / 2;
    *out_y = (wh - dh) / 2;
    *out_w = dw;
    *out_h = dh;
}

/* Choose an intermediate effect/sampling surface: exact 2x/4x/8x integer
 * steps for common 1080p/1440p/4K fullscreen modes. */
static void compute_effect_size(int dw, int dh, int *ew_out, int *eh_out)
{
    int max_w = 1280, max_h = 720;
    if (dw > 1280 || dh > 720) { max_w = 960; max_h = 540; }
    if (dh > 1200) { max_w = 640; max_h = 360; }
    if (dh >= 1800) { max_w = 480; max_h = 270; }
    int ew = dw, eh = dh;
    if (ew > max_w) {
        eh = (int)((long long)eh * max_w / ew);
        ew = max_w;
    }
    if (eh > max_h) {
        ew = (int)((long long)ew * max_h / eh);
        eh = max_h;
    }
    if (ew < 1) ew = 1;
    if (eh < 1) eh = 1;
    *ew_out = ew;
    *eh_out = eh;
}

static void render_quadrant2x(const uint32_t *src, int w, int h, uint32_t *dst, const uint32_t *neighbors)
{
    /* neighbors: 0=up(A), 1=right(B), 2=left(C), 3=down(D) */
    const uint32_t P = src[0];
    const uint32_t A = neighbors[0];
    const uint32_t B = neighbors[1];
    const uint32_t C = neighbors[2];
    const uint32_t D = neighbors[3];
    uint32_t e0 = P, e1 = P, e2 = P, e3 = P;
    if (C == A && C != D && A != B) e0 = A;
    if (A == B && A != C && B != D) e1 = B;
    if (D == C && D != B && C != A) e2 = C;
    if (B == D && B != A && D != C) e3 = D;
    dst[0] = e0;
    dst[1] = e1;
    dst[w * 2] = e2;
    dst[w * 2 + 1] = e3;
}

static void scale2x(const uint32_t *src, int w, int h, uint32_t *dst)
{
    int dw = w * 2;
    for (int y = 0; y < h; ++y) {
        int ym = y > 0 ? y - 1 : 0;
        int yp = y + 1 < h ? y + 1 : h - 1;
        for (int x = 0; x < w; ++x) {
            int xm = x > 0 ? x - 1 : 0;
            int xp = x + 1 < w ? x + 1 : w - 1;
            uint32_t nb[4] = {
                src[ym * w + x], src[y * w + xp],
                src[y * w + xm], src[yp * w + x]
            };
            render_quadrant2x(src + y * w + x, w, h, dst + (y * 2) * dw + x * 2, nb);
        }
    }
}

static void scale3x(const uint32_t *src, int w, int h, uint32_t *dst)
{
    int dw = w * 3;
    for (int y = 0; y < h; ++y) {
        int ym = y > 0 ? y - 1 : 0;
        int yp = y + 1 < h ? y + 1 : h - 1;
        for (int x = 0; x < w; ++x) {
            int xm = x > 0 ? x - 1 : 0;
            int xp = x + 1 < w ? x + 1 : w - 1;
            const uint32_t E = src[y * w + x];
            const uint32_t B = src[ym * w + x];
            const uint32_t D = src[y * w + xm];
            const uint32_t F = src[y * w + xp];
            const uint32_t H = src[yp * w + x];
            const uint32_t A = src[ym * w + xm];
            const uint32_t C = src[ym * w + xp];
            const uint32_t G = src[yp * w + xm];
            const uint32_t I = src[yp * w + xp];
            uint32_t o[9];
            for (int i = 0; i < 9; ++i) o[i] = E;
            if (D == B && D != H && B != F) o[0] = D;
            if ((D == B && D != H && B != F && E != C) ||
                (B == F && B != D && F != H && E != A)) o[1] = B;
            if (B == F && B != D && F != H) o[2] = F;
            if ((H == D && H != F && D != B && E != A) ||
                (D == B && D != H && B != F && E != G)) o[3] = D;
            o[4] = E;
            if ((B == F && B != D && F != H && E != I) ||
                (F == H && F != B && H != D && E != C)) o[5] = F;
            if (H == D && H != F && D != B) o[6] = D;
            if ((F == H && F != B && H != D && E != G) ||
                (H == D && H != F && D != B && E != I)) o[7] = H;
            if (F == H && F != B && H != D) o[8] = F;
            uint32_t *d = dst + (y * 3) * dw + x * 3;
            for (int ry = 0; ry < 3; ++ry)
                for (int rx = 0; rx < 3; ++rx)
                    d[ry * dw + rx] = o[ry * 3 + rx];
        }
    }
}

static void eagle2x(const uint32_t *src, int w, int h, uint32_t *dst)
{
    int dw = w * 2;
    for (int y = 0; y < h; ++y) {
        int ym = y > 0 ? y - 1 : 0;
        int yp = y + 1 < h ? y + 1 : h - 1;
        for (int x = 0; x < w; ++x) {
            int xm = x > 0 ? x - 1 : 0;
            int xp = x + 1 < w ? x + 1 : w - 1;
            const uint32_t C = src[y * w + x];
            const uint32_t S = src[ym * w + xm];
            const uint32_t T = src[ym * w + x];
            const uint32_t U = src[ym * w + xp];
            const uint32_t V = src[y * w + xm];
            const uint32_t W = src[y * w + xp];
            const uint32_t X = src[yp * w + xm];
            const uint32_t Y = src[yp * w + x];
            const uint32_t Z = src[yp * w + xp];
            uint32_t tl = C, tr = C, bl = C, br = C;
            if (V == S && S == T) tl = S;
            if (T == U && U == W) tr = U;
            if (V == X && X == Y) bl = X;
            if (W == Z && Z == Y) br = Z;
            uint32_t *d = dst + (y * 2) * dw + x * 2;
            d[0] = tl;
            d[1] = tr;
            d[dw] = bl;
            d[dw + 1] = br;
        }
    }
}

static bool build_taps(TjeRenderer *r, int sw, int sh, int dw, int dh, double sharp)
{
    if (r->tap_valid && r->tap_sw == sw && r->tap_sh == sh &&
        r->tap_dw == dw && r->tap_dh == dh && r->tap_sharp == sharp)
        return true;
    if (!ensure_buf((void **)&r->xtaps, &r->xtaps_cap, (size_t)dw * sizeof(Tap)))
        return false;
    if (!ensure_buf((void **)&r->ytaps, &r->ytaps_cap, (size_t)dh * sizeof(Tap)))
        return false;
    for (int x = 0; x < dw; ++x) {
        double sx = ((double)x + 0.5) * (double)sw / (double)dw - 0.5;
        int ix = (int)floor(sx);
        double fx = sx - (double)ix;
        double t = (sharp <= 1.0) ? fx : (fx - 0.5) * sharp + 0.5;
        if (t < 0.0) t = 0.0;
        if (t > 1.0) t = 1.0;
        int i0 = ix < 0 ? 0 : (ix >= sw ? sw - 1 : ix);
        int i1 = ix + 1 < 0 ? 0 : (ix + 1 >= sw ? sw - 1 : ix + 1);
        r->xtaps[x].i0 = i0;
        r->xtaps[x].i1 = i1;
        r->xtaps[x].w1 = (uint16_t)(t * 256.0 + 0.5);
        r->xtaps[x].w0 = (uint16_t)(256 - r->xtaps[x].w1);
    }
    for (int y = 0; y < dh; ++y) {
        double sy = ((double)y + 0.5) * (double)sh / (double)dh - 0.5;
        int iy = (int)floor(sy);
        double fy = sy - (double)iy;
        double t = (sharp <= 1.0) ? fy : (fy - 0.5) * sharp + 0.5;
        if (t < 0.0) t = 0.0;
        if (t > 1.0) t = 1.0;
        int i0 = iy < 0 ? 0 : (iy >= sh ? sh - 1 : iy);
        int i1 = iy + 1 < 0 ? 0 : (iy + 1 >= sh ? sh - 1 : iy + 1);
        r->ytaps[y].i0 = i0;
        r->ytaps[y].i1 = i1;
        r->ytaps[y].w1 = (uint16_t)(t * 256.0 + 0.5);
        r->ytaps[y].w0 = (uint16_t)(256 - r->ytaps[y].w1);
    }
    r->tap_sw = sw; r->tap_sh = sh; r->tap_dw = dw; r->tap_dh = dh;
    r->tap_sharp = sharp; r->tap_valid = true;
    return true;
}

static void scale_taps_rect(const uint32_t *src, int sw, int dw, int dh,
                            uint32_t *dst, int dst_stride, const Tap *xt, const Tap *yt)
{
    for (int y = 0; y < dh; ++y) {
        const Tap ty = yt[y];
        const uint32_t *row0 = src + (size_t)ty.i0 * sw;
        const uint32_t *row1 = src + (size_t)ty.i1 * sw;
        uint32_t *drow = dst + (size_t)y * dst_stride;
        int wy0 = ty.w0, wy1 = ty.w1;
        if (wy1 == 0) {
            for (int x = 0; x < dw; ++x) {
                const Tap tx = xt[x];
                uint32_t a = row0[tx.i0], b = row0[tx.i1];
                int r = (((a >> 16) & 255) * tx.w0 + ((b >> 16) & 255) * tx.w1) >> 8;
                int g = (((a >> 8) & 255) * tx.w0 + ((b >> 8) & 255) * tx.w1) >> 8;
                int bl = ((a & 255) * tx.w0 + (b & 255) * tx.w1) >> 8;
                drow[x] = 0xFF000000u | ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)bl;
            }
        } else if (wy0 == 0) {
            for (int x = 0; x < dw; ++x) {
                const Tap tx = xt[x];
                uint32_t a = row1[tx.i0], b = row1[tx.i1];
                int r = (((a >> 16) & 255) * tx.w0 + ((b >> 16) & 255) * tx.w1) >> 8;
                int g = (((a >> 8) & 255) * tx.w0 + ((b >> 8) & 255) * tx.w1) >> 8;
                int bl = ((a & 255) * tx.w0 + (b & 255) * tx.w1) >> 8;
                drow[x] = 0xFF000000u | ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)bl;
            }
        } else {
            for (int x = 0; x < dw; ++x) {
                const Tap tx = xt[x];
                uint32_t a0 = row0[tx.i0], b0 = row0[tx.i1];
                uint32_t a1 = row1[tx.i0], b1 = row1[tx.i1];
                int r0 = (((a0 >> 16) & 255) * tx.w0 + ((b0 >> 16) & 255) * tx.w1) >> 8;
                int g0 = (((a0 >> 8) & 255) * tx.w0 + ((b0 >> 8) & 255) * tx.w1) >> 8;
                int bl0 = ((a0 & 255) * tx.w0 + (b0 & 255) * tx.w1) >> 8;
                int r1 = (((a1 >> 16) & 255) * tx.w0 + ((b1 >> 16) & 255) * tx.w1) >> 8;
                int g1 = (((a1 >> 8) & 255) * tx.w0 + ((b1 >> 8) & 255) * tx.w1) >> 8;
                int bl1 = ((a1 & 255) * tx.w0 + (b1 & 255) * tx.w1) >> 8;
                int r = (r0 * wy0 + r1 * wy1) >> 8;
                int g = (g0 * wy0 + g1 * wy1) >> 8;
                int bl = (bl0 * wy0 + bl1 * wy1) >> 8;
                drow[x] = 0xFF000000u | ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)bl;
            }
        }
    }
}

static void scale_taps(const uint32_t *src, int sw, int sh, uint32_t *dst,
                       int dw, int dh, const Tap *xt, const Tap *yt)
{
    for (int y = 0; y < dh; ++y) {
        const Tap ty = yt[y];
        const uint32_t *row0 = src + (size_t)ty.i0 * sw;
        const uint32_t *row1 = src + (size_t)ty.i1 * sw;
        uint32_t *drow = dst + (size_t)y * dw;
        int wy0 = ty.w0, wy1 = ty.w1;
        if (wy1 == 0) {
            for (int x = 0; x < dw; ++x) {
                const Tap tx = xt[x];
                uint32_t a = row0[tx.i0], b = row0[tx.i1];
                int r = (((a >> 16) & 255) * tx.w0 + ((b >> 16) & 255) * tx.w1) >> 8;
                int g = (((a >> 8) & 255) * tx.w0 + ((b >> 8) & 255) * tx.w1) >> 8;
                int bl = ((a & 255) * tx.w0 + (b & 255) * tx.w1) >> 8;
                drow[x] = 0xFF000000u | ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)bl;
            }
        } else if (wy0 == 0) {
            for (int x = 0; x < dw; ++x) {
                const Tap tx = xt[x];
                uint32_t a = row1[tx.i0], b = row1[tx.i1];
                int r = (((a >> 16) & 255) * tx.w0 + ((b >> 16) & 255) * tx.w1) >> 8;
                int g = (((a >> 8) & 255) * tx.w0 + ((b >> 8) & 255) * tx.w1) >> 8;
                int bl = ((a & 255) * tx.w0 + (b & 255) * tx.w1) >> 8;
                drow[x] = 0xFF000000u | ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)bl;
            }
        } else {
            for (int x = 0; x < dw; ++x) {
                const Tap tx = xt[x];
                uint32_t a0 = row0[tx.i0], b0 = row0[tx.i1];
                uint32_t a1 = row1[tx.i0], b1 = row1[tx.i1];
                int r0 = (((a0 >> 16) & 255) * tx.w0 + ((b0 >> 16) & 255) * tx.w1) >> 8;
                int g0 = (((a0 >> 8) & 255) * tx.w0 + ((b0 >> 8) & 255) * tx.w1) >> 8;
                int bl0 = ((a0 & 255) * tx.w0 + (b0 & 255) * tx.w1) >> 8;
                int r1 = (((a1 >> 16) & 255) * tx.w0 + ((b1 >> 16) & 255) * tx.w1) >> 8;
                int g1 = (((a1 >> 8) & 255) * tx.w0 + ((b1 >> 8) & 255) * tx.w1) >> 8;
                int bl1 = ((a1 & 255) * tx.w0 + (b1 & 255) * tx.w1) >> 8;
                int r = (r0 * wy0 + r1 * wy1) >> 8;
                int g = (g0 * wy0 + g1 * wy1) >> 8;
                int bl = (bl0 * wy0 + bl1 * wy1) >> 8;
                drow[x] = 0xFF000000u | ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)bl;
            }
        }
    }
}

static void crt_post(TjeRenderer *r, const uint32_t *base, int dw, int dh, int sh, uint32_t *out)
{
    if (!ensure_buf((void **)&r->xgrid, &r->xgrid_cap, (size_t)dw * sizeof(uint16_t)))
        return;
    for (int x = 0; x < dw; ++x) {
        double nx = ((double)x + 0.5) / (double)dw * 2.0 - 1.0;
        int v = (int)((1.0 - 0.08 * nx * nx) * 256.0);
        if (v < 0) v = 0;
        if (v > 256) v = 256;
        r->xgrid[x] = (uint16_t)v;
    }
    for (int y = 0; y < dh; ++y) {
        double ny = ((double)y + 0.5) / (double)dh * 2.0 - 1.0;
        int yvig = (int)((1.0 - 0.08 * ny * ny) * 256.0);
        int phase = (int)(((long long)y * sh * 256 / dh) & 255);
        int scan = r->scan_lut[phase];
        const uint32_t *row = base + (size_t)y * dw;
        uint32_t *drow = out + (size_t)y * dw;
        int m = 0;
        for (int x = 0; x < dw; ++x) {
            uint32_t c = row[x];
            uint32_t l = row[x > 0 ? x - 1 : x];
            uint32_t rr = row[x + 1 < dw ? x + 1 : x];
            int R = (int)((c >> 16) & 255), G = (int)((c >> 8) & 255), B = (int)(c & 255);
            int LR = (int)((l >> 16) & 255), LG = (int)((l >> 8) & 255), LB = (int)(l & 255);
            int RR = (int)((rr >> 16) & 255), RG = (int)((rr >> 8) & 255), RB = (int)(rr & 255);
            R = (R * 208 + (LR + RR) * 24) >> 8;
            G = (G * 208 + (LG + RG) * 24) >> 8;
            B = (B * 208 + (LB + RB) * 24) >> 8;
            int vig = (r->xgrid[x] * yvig) >> 8;
            int mr = (m == 0) ? 276 : 232;
            int mg = (m == 1) ? 276 : 232;
            int mb = (m == 2) ? 276 : 232;
            if (++m == 3) m = 0;
            int sg = (scan * vig) >> 8;
            R = (R * sg) >> 8;
            G = (G * sg) >> 8;
            B = (B * sg) >> 8;
            R = (R * mr) >> 8;
            G = (G * mg) >> 8;
            B = (B * mb) >> 8;
            if (R > 255) R = 255;
            if (G > 255) G = 255;
            if (B > 255) B = 255;
            if (R < 0) R = 0;
            if (G < 0) G = 0;
            if (B < 0) B = 0;
            drow[x] = 0xFF000000u | ((uint32_t)R << 16) | ((uint32_t)G << 8) | (uint32_t)B;
        }
    }
}

static void lcd_post(TjeRenderer *r, const uint32_t *base, int dw, int dh, int sw, int sh, uint32_t *out)
{
    if (!ensure_buf((void **)&r->xgrid, &r->xgrid_cap, (size_t)dw * sizeof(uint16_t)) ||
        !ensure_buf((void **)&r->ygrid, &r->ygrid_cap, (size_t)dh * sizeof(uint16_t)))
        return;
    for (int x = 0; x < dw; ++x) {
        double pos = ((double)x + 0.5) * (double)sw / (double)dw;
        double fr = pos - floor(pos);
        double edge = fabs(fr - 0.5) * 2.0;
        double t = (edge - 0.55) / 0.45;
        if (t < 0.0) t = 0.0;
        if (t > 1.0) t = 1.0;
        double f = 1.02 - 0.32 * t * t * (3.0 - 2.0 * t);
        r->xgrid[x] = (uint16_t)(f * 256.0 + 0.5);
    }
    for (int y = 0; y < dh; ++y) {
        double pos = ((double)y + 0.5) * (double)sh / (double)dh;
        double fr = pos - floor(pos);
        double edge = fabs(fr - 0.5) * 2.0;
        double t = (edge - 0.55) / 0.45;
        if (t < 0.0) t = 0.0;
        if (t > 1.0) t = 1.0;
        double f = 1.02 - 0.32 * t * t * (3.0 - 2.0 * t);
        r->ygrid[y] = (uint16_t)(f * 256.0 + 0.5);
    }
    for (int y = 0; y < dh; ++y) {
        const uint32_t *row = base + (size_t)y * dw;
        uint32_t *drow = out + (size_t)y * dw;
        int gy = r->ygrid[y];
        for (int x = 0; x < dw; ++x) {
            uint32_t c = row[x];
            int f = (r->xgrid[x] * gy) >> 8;
            int R = (int)(((c >> 16) & 255) * f) >> 8;
            int G = (int)(((c >> 8) & 255) * f) >> 8;
            int B = (int)((c & 255) * f) >> 8;
            if (R > 255) R = 255;
            if (G > 255) G = 255;
            if (B > 255) B = 255;
            drow[x] = 0xFF000000u | ((uint32_t)R << 16) | ((uint32_t)G << 8) | (uint32_t)B;
        }
    }
}

/* Scale a source image directly into the full-window software framebuffer.
 * This avoids SDL's per-pixel scaled-texture path, which is very slow with
 * SDL's software renderer at fullscreen resolutions. */
static void blit_nearest_window(TjeRenderer *r, int win_w, int win_h,
                                const uint32_t *src, int sw, int sh,
                                int dx, int dy, int dw, int dh)
{
    if (dw <= 0 || dh <= 0 || sw <= 0 || sh <= 0)
        return;
    if (dx != 0 || dy != 0 || dw != win_w || dh != win_h)
        memset(r->winbuf, 0, (size_t)win_w * (size_t)win_h * sizeof(uint32_t));
    if (!ensure_buf((void **)&r->expand, &r->expand_cap, (size_t)sh * (size_t)dw * sizeof(uint32_t))) {
        uint32_t xstep = (uint32_t)(((uint64_t)sw << 16) / (uint64_t)dw);
        uint32_t ystep = (uint32_t)(((uint64_t)sh << 16) / (uint64_t)dh);
        uint32_t yacc = 0;
        for (int y = 0; y < dh; ++y) {
            int sy = (int)(yacc >> 16);
            if (sy >= sh) sy = sh - 1;
            yacc += ystep;
            const uint32_t *srow = src + (size_t)sy * sw;
            uint32_t *drow = r->winbuf + (size_t)(dy + y) * win_w + dx;
            uint32_t xacc = 0;
            for (int x = 0; x < dw; ++x) {
                int sx = (int)(xacc >> 16);
                if (sx >= sw) sx = sw - 1;
                xacc += xstep;
                drow[x] = srow[sx];
            }
        }
        return;
    }
    /* Expand each source row to destination width once, then copy rows. */
    uint32_t xstep = (uint32_t)(((uint64_t)sw << 16) / (uint64_t)dw);
    for (int sy = 0; sy < sh; ++sy) {
        const uint32_t *srow = src + (size_t)sy * sw;
        uint32_t *erow = r->expand + (size_t)sy * dw;
        uint32_t xacc = 0;
        for (int x = 0; x < dw; ++x) {
            int sx = (int)(xacc >> 16);
            if (sx >= sw) sx = sw - 1;
            xacc += xstep;
            erow[x] = srow[sx];
        }
    }
    uint32_t ystep = (uint32_t)(((uint64_t)sh << 16) / (uint64_t)dh);
    uint32_t yacc = 0;
    for (int y = 0; y < dh; ++y) {
        int sy = (int)(yacc >> 16);
        if (sy >= sh) sy = sh - 1;
        yacc += ystep;
        memcpy(r->winbuf + (size_t)(dy + y) * win_w + dx,
               r->expand + (size_t)sy * dw, (size_t)dw * sizeof(uint32_t));
    }
}

/* Separable bilinear upscale into the window buffer: horizontally scale each
 * source row once, then blend two expanded rows per destination row. */
static bool blit_bilinear_window(TjeRenderer *r, int win_w, int win_h,
                                 const uint32_t *src, int sw, int sh,
                                 int dx, int dy, int dw, int dh)
{
    if (dw <= 0 || dh <= 0 || sw <= 0 || sh <= 0)
        return false;
    if (!build_taps(r, sw, sh, dw, dh, 1.0))
        return false;
    if (dx != 0 || dy != 0 || dw != win_w || dh != win_h)
        memset(r->winbuf, 0, (size_t)win_w * (size_t)win_h * sizeof(uint32_t));
    if (!ensure_buf((void **)&r->expand, &r->expand_cap, (size_t)sh * (size_t)dw * sizeof(uint32_t)))
        return false;
    const Tap *xt = r->xtaps;
    for (int sy = 0; sy < sh; ++sy) {
        const uint32_t *srow = src + (size_t)sy * sw;
        uint32_t *erow = r->expand + (size_t)sy * dw;
        for (int x = 0; x < dw; ++x) {
            const Tap tx = xt[x];
            uint32_t a = srow[tx.i0], b = srow[tx.i1];
            int rr = (((a >> 16) & 255) * tx.w0 + ((b >> 16) & 255) * tx.w1) >> 8;
            int gg = (((a >> 8) & 255) * tx.w0 + ((b >> 8) & 255) * tx.w1) >> 8;
            int bb = ((a & 255) * tx.w0 + (b & 255) * tx.w1) >> 8;
            erow[x] = 0xFF000000u | ((uint32_t)rr << 16) | ((uint32_t)gg << 8) | (uint32_t)bb;
        }
    }
    const Tap *yt = r->ytaps;
    for (int y = 0; y < dh; ++y) {
        const Tap ty = yt[y];
        const uint32_t *row0 = r->expand + (size_t)ty.i0 * dw;
        const uint32_t *row1 = r->expand + (size_t)ty.i1 * dw;
        uint32_t *drow = r->winbuf + (size_t)(dy + y) * win_w + dx;
        int w0 = ty.w0, w1 = ty.w1;
        if (w1 == 0) {
            memcpy(drow, row0, (size_t)dw * sizeof(uint32_t));
        } else if (w0 == 0) {
            memcpy(drow, row1, (size_t)dw * sizeof(uint32_t));
        } else {
            for (int x = 0; x < dw; ++x) {
                uint32_t a = row0[x], b = row1[x];
                int rr = (((a >> 16) & 255) * w0 + ((b >> 16) & 255) * w1) >> 8;
                int gg = (((a >> 8) & 255) * w0 + ((b >> 8) & 255) * w1) >> 8;
                int bb = ((a & 255) * w0 + (b & 255) * w1) >> 8;
                drow[x] = 0xFF000000u | ((uint32_t)rr << 16) | ((uint32_t)gg << 8) | (uint32_t)bb;
            }
        }
    }
    return true;
}

static bool present_window(TjeRenderer *r, int win_w, int win_h)
{
    if (!r->wintex || r->wintex_w != win_w || r->wintex_h != win_h) {
        if (r->wintex)
            SDL_DestroyTexture(r->wintex);
        r->wintex = SDL_CreateTexture(r->sdl, SDL_PIXELFORMAT_ARGB8888,
                                      SDL_TEXTUREACCESS_STREAMING, win_w, win_h);
        if (!r->wintex) {
            r->wintex_w = r->wintex_h = 0;
            return false;
        }
        r->wintex_w = win_w;
        r->wintex_h = win_h;
    }
    if (!SDL_UpdateTexture(r->wintex, NULL, r->winbuf, win_w * (int)sizeof(uint32_t)))
        return false;
    SDL_SetTextureScaleMode(r->wintex, SDL_SCALEMODE_NEAREST);
    SDL_FRect full = { 0, 0, (float)win_w, (float)win_h };
    SDL_RenderTexture(r->sdl, r->wintex, NULL, &full);
    return true;
}

void tje_renderer_draw(TjeRenderer *r, const uint16_t *rgb565, int src_w, int src_h,
                       int win_w, int win_h, TjeScaleMode mode, bool integer_scale)
{
    if (!r || !rgb565 || src_w <= 0 || src_h <= 0 || win_w <= 0 || win_h <= 0)
        return;
    if (!ensure_buf((void **)&r->src_rgba, &r->src_cap, (size_t)src_w * (size_t)src_h * sizeof(uint32_t)))
        return;
    if (!ensure_buf((void **)&r->winbuf, &r->winbuf_cap, (size_t)win_w * (size_t)win_h * sizeof(uint32_t)))
        return;

    convert_rgb565(rgb565, src_w, src_h, r->src_rgba);
    SDL_SetRenderDrawColor(r->sdl, 6, 4, 16, 255);
    SDL_RenderClear(r->sdl);

    int factor = 1;
    if (mode == TJE_SCALE_SCALE2X || mode == TJE_SCALE_EAGLE2X)
        factor = 2;
    else if (mode == TJE_SCALE_SCALE3X)
        factor = 3;
    else if (mode == TJE_SCALE_BILINEAR || mode == TJE_SCALE_SHARP ||
             mode == TJE_SCALE_CRT || mode == TJE_SCALE_LCD)
        factor = 0;

    int dx, dy, dw, dh;
    compute_dest_rect(src_w, src_h, win_w, win_h, factor, integer_scale, &dx, &dy, &dw, &dh);
    if (dx != 0 || dy != 0 || dw != win_w || dh != win_h)
        memset(r->winbuf, 0, (size_t)win_w * (size_t)win_h * sizeof(uint32_t));

    bool presented = false;
    switch (mode) {
    case TJE_SCALE_NEAREST:
    case TJE_SCALE_PIXELART:
        blit_nearest_window(r, win_w, win_h, r->src_rgba, src_w, src_h,
                            dx, dy, dw, dh);
        presented = true;
        break;
    case TJE_SCALE_BILINEAR:
        if ((uint64_t)dw * (uint64_t)dh <= 3000000ull &&
            blit_bilinear_window(r, win_w, win_h, r->src_rgba, src_w, src_h,
                                 dx, dy, dw, dh)) {
            presented = true;
        } else {
            int ew, eh;
            compute_effect_size(dw, dh, &ew, &eh);
            if (ensure_buf((void **)&r->out, &r->out_cap, (size_t)ew * (size_t)eh * sizeof(uint32_t)) &&
                build_taps(r, src_w, src_h, ew, eh, 1.0)) {
                scale_taps(r->src_rgba, src_w, src_h, r->out, ew, eh, r->xtaps, r->ytaps);
                blit_nearest_window(r, win_w, win_h, r->out, ew, eh, dx, dy, dw, dh);
                presented = true;
            }
        }
        break;
    case TJE_SCALE_SCALE2X:
    case TJE_SCALE_SCALE3X:
    case TJE_SCALE_EAGLE2X: {
        int f = factor;
        int ow = src_w * f, oh = src_h * f;
        if (ensure_buf((void **)&r->scaled, &r->scaled_cap, (size_t)ow * (size_t)oh * sizeof(uint32_t))) {
            if (mode == TJE_SCALE_SCALE2X)
                scale2x(r->src_rgba, src_w, src_h, r->scaled);
            else if (mode == TJE_SCALE_SCALE3X)
                scale3x(r->src_rgba, src_w, src_h, r->scaled);
            else
                eagle2x(r->src_rgba, src_w, src_h, r->scaled);
            blit_nearest_window(r, win_w, win_h, r->scaled, ow, oh,
                                dx, dy, dw, dh);
            presented = true;
        }
        break;
    }
    case TJE_SCALE_SHARP:
    case TJE_SCALE_CRT:
    case TJE_SCALE_LCD: {
        /* Fullscreen 1080p/4K uses a 960x540-pixel effect surface (exactly
         * 2x/4x at those resolutions); windowed mode keeps up to 1280x720. */
        int ew, eh;
        compute_effect_size(dw, dh, &ew, &eh);
        if (ensure_buf((void **)&r->out, &r->out_cap, (size_t)ew * (size_t)eh * sizeof(uint32_t))) {
            if (mode == TJE_SCALE_SHARP) {
                if (build_taps(r, src_w, src_h, ew, eh, 3.0))
                    scale_taps(r->src_rgba, src_w, src_h, r->out, ew, eh, r->xtaps, r->ytaps);
            } else if (ensure_buf((void **)&r->aux, &r->aux_cap, (size_t)ew * (size_t)eh * sizeof(uint32_t)) &&
                       build_taps(r, src_w, src_h, ew, eh, 1000.0)) {
                scale_taps(r->src_rgba, src_w, src_h, r->aux, ew, eh, r->xtaps, r->ytaps);
                if (mode == TJE_SCALE_CRT)
                    crt_post(r, r->aux, ew, eh, src_h, r->out);
                else
                    lcd_post(r, r->aux, ew, eh, src_w, src_h, r->out);
            }
            blit_nearest_window(r, win_w, win_h, r->out, ew, eh, dx, dy, dw, dh);
            presented = true;
        }
        break;
    }
    default:
        break;
    }
    if (!presented)
        return;
    present_window(r, win_w, win_h);
}

bool tje_renderer_save_screenshot(TjeRenderer *r, const char *path)
{
    if (!r || !path)
        return false;
    SDL_Surface *s = SDL_RenderReadPixels(r->sdl, NULL);
    if (!s)
        return false;
    bool ok = SDL_SaveBMP(s, path);
    SDL_DestroySurface(s);
    return ok;
}

bool tje_save_rgb565_bmp(const uint16_t *rgb565, int w, int h, const char *path)
{
    if (!rgb565 || w <= 0 || h <= 0 || !path)
        return false;
    FILE *f = fopen(path, "wb");
    if (!f)
        return false;
    int row_bytes = w * 3;
    int pad = (4 - (row_bytes & 3)) & 3;
    uint32_t data_size = (uint32_t)(row_bytes + pad) * (uint32_t)h;
    uint8_t hdr[54];
    memset(hdr, 0, sizeof(hdr));
    hdr[0] = 'B'; hdr[1] = 'M';
    uint32_t file_size = 54 + data_size;
    hdr[2] = (uint8_t)file_size; hdr[3] = (uint8_t)(file_size >> 8);
    hdr[4] = (uint8_t)(file_size >> 16); hdr[5] = (uint8_t)(file_size >> 24);
    hdr[10] = 54;
    hdr[14] = 40;
    hdr[18] = (uint8_t)w; hdr[19] = (uint8_t)(w >> 8); hdr[20] = (uint8_t)(w >> 16); hdr[21] = (uint8_t)(w >> 24);
    hdr[22] = (uint8_t)h; hdr[23] = (uint8_t)(h >> 8); hdr[24] = (uint8_t)(h >> 16); hdr[25] = (uint8_t)(h >> 24);
    hdr[26] = 1;
    hdr[28] = 24;
    hdr[34] = (uint8_t)data_size; hdr[35] = (uint8_t)(data_size >> 8);
    hdr[36] = (uint8_t)(data_size >> 16); hdr[37] = (uint8_t)(data_size >> 24);
    if (fwrite(hdr, 1, 54, f) != 54) { fclose(f); return false; }
    uint8_t padb[4] = {0, 0, 0, 0};
    for (int y = h - 1; y >= 0; --y) {
        for (int x = 0; x < w; ++x) {
            uint16_t p = rgb565[(size_t)y * w + x];
            uint8_t r = (uint8_t)((((p >> 11) & 31) * 255) / 31);
            uint8_t g = (uint8_t)((((p >> 5) & 63) * 255) / 63);
            uint8_t b = (uint8_t)(((p & 31) * 255) / 31);
            uint8_t px[3] = { b, g, r };
            if (fwrite(px, 1, 3, f) != 3) { fclose(f); return false; }
        }
        if (pad && fwrite(padb, 1, (size_t)pad, f) != (size_t)pad) { fclose(f); return false; }
    }
    fclose(f);
    return true;
}
