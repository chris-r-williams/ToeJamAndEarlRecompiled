#include "ui.h"
#include "font8x8_basic.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static SDL_Texture *g_font_tex = NULL;
static SDL_Texture *g_bg_tex = NULL;
static int g_font_ready = 0;
static int g_bg_ready = 0;

static void put_px(uint32_t *buf, int w, int h, int x, int y, uint32_t c)
{
    if (x < 0 || y < 0 || x >= w || y >= h)
        return;
    buf[(size_t)y * w + x] = c;
}

static uint32_t rgba(uint32_t r, uint32_t g, uint32_t b, uint32_t a)
{
    return (a << 24) | (r << 16) | (g << 8) | b;
}

static void build_font_texture(SDL_Renderer *ren)
{
    uint32_t *pix = (uint32_t *)calloc(1024u * 8u, sizeof(uint32_t));
    if (!pix)
        return;
    for (int c = 0; c < 128; ++c) {
        for (int y = 0; y < 8; ++y) {
            unsigned char row = (unsigned char)font8x8_basic[c][y];
            for (int x = 0; x < 8; ++x) {
                if (row & (1u << x))
                    pix[(size_t)y * 1024 + c * 8 + x] = rgba(255, 255, 255, 255);
            }
        }
    }
    g_font_tex = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STATIC, 1024, 8);
    if (g_font_tex) {
        SDL_UpdateTexture(g_font_tex, NULL, pix, 1024 * 4);
        SDL_SetTextureScaleMode(g_font_tex, SDL_SCALEMODE_NEAREST);
        SDL_SetTextureBlendMode(g_font_tex, SDL_BLENDMODE_BLEND);
    }
    free(pix);
    g_font_ready = 1;
}

static void build_background_texture(SDL_Renderer *ren)
{
    const int W = 1280, H = 720;
    uint32_t *pix = (uint32_t *)calloc((size_t)W * H, sizeof(uint32_t));
    if (!pix)
        return;

    /* Gradient night-sky backdrop. */
    for (int y = 0; y < H; ++y) {
        double t = (double)y / (double)(H - 1);
        double glow = exp(-pow((t - 0.95) * 2.6, 2));
        int r = (int)(10 + 26 * t + 34 * glow);
        int g = (int)(8 + 10 * t + 8 * glow);
        int b = (int)(32 + 46 * t + 28 * glow);
        if (r > 255) r = 255;
        if (g > 255) g = 255;
        if (b > 255) b = 255;
        uint32_t c = rgba((uint32_t)r, (uint32_t)g, (uint32_t)b, 255);
        for (int x = 0; x < W; ++x)
            pix[(size_t)y * W + x] = c;
    }

    /* Retro striped sun behind the title area. */
    int cx = 292, cy = 218, rad = 164;
    for (int y = cy - rad; y <= cy + rad; ++y) {
        for (int x = cx - rad; x <= cx + rad; ++x) {
            if (x < 0 || x >= W || y < 0 || y >= H)
                continue;
            int dx = x - cx, dy = y - cy;
            if (dx * dx + dy * dy > rad * rad)
                continue;
            double ty = (double)(y - (cy - rad)) / (double)(2 * rad);
            bool stripe = false;
            (void)stripe;
            int r = (int)(255 - 10 * ty);
            int g = (int)(225 - 150 * ty);
            int b = (int)(105 + 80 * ty);
            if (g < 30) g = 30;
            if (b > 220) b = 220;
            uint32_t c = rgba((uint32_t)r, (uint32_t)g, (uint32_t)b, 255);
            /* Soft edge fade into the sky. */
            double dist = sqrt((double)(dx * dx + dy * dy)) / (double)rad;
            double a = dist > 0.92 ? (1.0 - dist) / 0.08 : 1.0;
            if (a < 0.0) a = 0.0;
            a *= 0.38;
            if (a < 1.0) {
                uint32_t old = pix[(size_t)y * W + x];
                uint32_t orr = (old >> 16) & 255, og = (old >> 8) & 255, ob = old & 255;
                r = (int)(r * a + orr * (1.0 - a));
                g = (int)(g * a + og * (1.0 - a));
                b = (int)(b * a + ob * (1.0 - a));
                c = rgba((uint32_t)r, (uint32_t)g, (uint32_t)b, 255);
            }
            pix[(size_t)y * W + x] = c;
        }
    }

    /* Stars. */
    uint32_t rng = 0x1234ABCDu;
    for (int i = 0; i < 260; ++i) {
        rng = rng * 1664525u + 1013904223u;
        int x = (int)((rng >> 8) % (uint32_t)W);
        rng = rng * 1664525u + 1013904223u;
        int y = (int)((rng >> 8) % (uint32_t)H);
        rng = rng * 1664525u + 1013904223u;
        int bright = 120 + (int)((rng >> 16) % 136);
        int size = ((rng & 7) == 0) ? 2 : 1;
        uint32_t c = rgba((uint32_t)bright, (uint32_t)(bright * 0.9), 255, 255);
        for (int sy = 0; sy < size; ++sy)
            for (int sx = 0; sx < size; ++sx)
                put_px(pix, W, H, x + sx, y + sy, c);
        if ((rng & 31) == 0) {
            for (int d = -2; d <= 2; ++d) {
                put_px(pix, W, H, x + d, y, rgba(200, 220, 255, 255));
                put_px(pix, W, H, x, y + d, rgba(200, 220, 255, 255));
            }
        }
    }

    /* Synthwave horizon grid near the bottom. */
    int horizon = 610;
    for (int y = 0; y < H; ++y) {
        if (y < horizon) continue;
        double t = (double)(y - horizon) / (double)(H - horizon);
        int alpha = (int)(26 + 30 * t);
        for (int x = 0; x < W; ++x) {
            int line = 0;
            if (((y - horizon) % 18) == 0) line = 1;
            int shift = (int)((x - W / 2) * (0.25 + t * 1.4));
            if (shift >= 0 && (shift % 90) == 0) line = 1;
            if (!line) continue;
            uint32_t old = pix[(size_t)y * W + x];
            uint32_t r = (old >> 16) & 255, g = (old >> 8) & 255, b = old & 255;
            r = (uint32_t)((r * (255 - alpha) + 255 * alpha) / 255);
            g = (uint32_t)((g * (255 - alpha) + 60 * alpha) / 255);
            b = (uint32_t)((b * (255 - alpha) + 190 * alpha) / 255);
            pix[(size_t)y * W + x] = rgba(r, g, b, 255);
        }
    }

    g_bg_tex = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STATIC, W, H);
    if (g_bg_tex) {
        SDL_UpdateTexture(g_bg_tex, NULL, pix, W * 4);
        SDL_SetTextureScaleMode(g_bg_tex, SDL_SCALEMODE_LINEAR);
    }
    free(pix);
    g_bg_ready = 1;
}

void tje_ui_init(SDL_Renderer *ren)
{
    if (!g_font_ready)
        build_font_texture(ren);
    if (!g_bg_ready)
        build_background_texture(ren);
    SDL_SetRenderDrawBlendMode(ren, SDL_BLENDMODE_BLEND);
}

void tje_ui_shutdown(void)
{
    if (g_font_tex) { SDL_DestroyTexture(g_font_tex); g_font_tex = NULL; }
    if (g_bg_tex) { SDL_DestroyTexture(g_bg_tex); g_bg_tex = NULL; }
    g_font_ready = g_bg_ready = 0;
}

void tje_ui_draw_background(SDL_Renderer *ren)
{
    SDL_SetRenderDrawColor(ren, 10, 8, 26, 255);
    SDL_RenderClear(ren);
    if (g_bg_tex) {
        SDL_FRect dst = { 0, 0, 1280, 720 };
        SDL_RenderTexture(ren, g_bg_tex, NULL, &dst);
    }
}

float tje_ui_text_width(const char *text, float scale)
{
    if (!text) return 0;
    float maxw = 0, w = 0;
    for (const char *p = text; *p; ++p) {
        if (*p == '\n') {
            if (w > maxw) maxw = w;
            w = 0;
        } else {
            w += 8.0f * scale;
        }
    }
    if (w > maxw) maxw = w;
    return maxw;
}

static void draw_text_raw(SDL_Renderer *ren, float x, float y, const char *text, float scale,
                          SDL_Color color, bool shadow)
{
    if (!g_font_tex || !text)
        return;
    float cx = x, cy = y;
    float adv = 8.0f * scale;
    for (int pass = shadow ? 0 : 1; pass < 2; ++pass) {
        cx = x;
        cy = y;
        if (pass == 0) {
            SDL_SetTextureColorMod(g_font_tex, 0, 0, 0);
            SDL_SetTextureAlphaMod(g_font_tex, 190);
        } else {
            SDL_SetTextureColorMod(g_font_tex, color.r, color.g, color.b);
            SDL_SetTextureAlphaMod(g_font_tex, color.a);
        }
        float off = shadow ? (scale >= 2.0f ? scale * 0.5f : 1.0f) : 0.0f;
        for (const char *p = text; *p; ++p) {
            unsigned char c = (unsigned char)*p;
            if (c == '\n') {
                cx = x;
                cy += 9.0f * scale;
                continue;
            }
            if (c < 32 || c > 127) c = '?';
            if (c != ' ') {
                SDL_FRect src = { (float)(c * 8), 0, 8, 8 };
                SDL_FRect dst = { cx + off, cy + off, adv, adv };
                SDL_RenderTexture(ren, g_font_tex, &src, &dst);
            }
            cx += adv;
        }
    }
}

void tje_ui_text(SDL_Renderer *ren, float x, float y, const char *text, float scale,
                 SDL_Color color, bool shadow)
{
    draw_text_raw(ren, x, y, text, scale, color, shadow);
}

void tje_ui_text_center(SDL_Renderer *ren, float cx, float y, const char *text, float scale,
                        SDL_Color color, bool shadow)
{
    float w = tje_ui_text_width(text, scale);
    draw_text_raw(ren, cx - w * 0.5f, y, text, scale, color, shadow);
}

void tje_ui_text_right(SDL_Renderer *ren, float right_x, float y, const char *text, float scale,
                       SDL_Color color, bool shadow)
{
    float w = tje_ui_text_width(text, scale);
    draw_text_raw(ren, right_x - w, y, text, scale, color, shadow);
}

int tje_ui_text_wrap(SDL_Renderer *ren, float x, float y, float max_width, const char *text,
                     float scale, SDL_Color color, bool shadow, int max_lines)
{
    if (!text) return 0;
    int max_chars = (int)(max_width / (8.0f * scale));
    if (max_chars < 1) max_chars = 1;
    int lines = 0;
    const char *p = text;
    while (*p && (max_lines <= 0 || lines < max_lines)) {
        const char *line_start = p;
        int len = 0;
        int last_space = -1;
        while (p[len] && p[len] != '\n' && len < max_chars) {
            if (p[len] == ' ') last_space = len;
            len++;
        }
        if (p[len] && p[len] != '\n' && len == max_chars) {
            if (last_space > 0) {
                len = last_space;
                p = line_start + len + 1;
            } else {
                p = line_start + len;
            }
        } else {
            p = line_start + len;
            if (*p == '\n') p++;
        }
        char buf[512];
        if (len > (int)sizeof(buf) - 1) len = (int)sizeof(buf) - 1;
        memcpy(buf, line_start, (size_t)len);
        buf[len] = 0;
        draw_text_raw(ren, x, y + lines * 10.0f * scale, buf, scale, color, shadow);
        lines++;
        while (*p == ' ') p++;
    }
    return lines;
}

void tje_ui_rect(SDL_Renderer *ren, float x, float y, float w, float h, SDL_Color c)
{
    SDL_SetRenderDrawColor(ren, c.r, c.g, c.b, c.a);
    SDL_FRect r = { x, y, w, h };
    SDL_RenderFillRect(ren, &r);
}

void tje_ui_rect_outline(SDL_Renderer *ren, float x, float y, float w, float h, SDL_Color c, float t)
{
    tje_ui_rect(ren, x, y, w, t, c);
    tje_ui_rect(ren, x, y + h - t, w, t, c);
    tje_ui_rect(ren, x, y, t, h, c);
    tje_ui_rect(ren, x + w - t, y, t, h, c);
}

void tje_ui_panel(SDL_Renderer *ren, float x, float y, float w, float h,
                  SDL_Color fill, SDL_Color border, SDL_Color accent)
{
    tje_ui_rect(ren, x + 4, y + 5, w, h, (SDL_Color){ 0, 0, 0, 110 });
    tje_ui_rect(ren, x, y, w, h, fill);
    tje_ui_rect_outline(ren, x, y, w, h, border, 2.0f);
    if (accent.a)
        tje_ui_rect(ren, x, y, w, 4, accent);
}

bool tje_ui_hit(float mx, float my, float x, float y, float w, float h)
{
    return mx >= x && my >= y && mx < x + w && my < y + h;
}

void tje_ui_dim(SDL_Renderer *ren, float alpha)
{
    tje_ui_rect(ren, 0, 0, 1280, 720, (SDL_Color){ 4, 2, 14, (Uint8)(alpha * 255.0f) });
}

void tje_ui_draw_modal(SDL_Renderer *ren, const char *title, const char *line1,
                       const char *line2, const char *hint, double now)
{
    tje_ui_dim(ren, 0.72f);
    float x = 300, y = 205, w = 680, h = 310;
    tje_ui_panel(ren, x, y, w, h,
                 (SDL_Color){ 18, 14, 42, 246 }, (SDL_Color){ 255, 209, 92, 255 },
                 (SDL_Color){ 255, 86, 170, 255 });
    tje_ui_text_center(ren, 640, y + 30, title, 3.0f, (SDL_Color){ 255, 224, 120, 255 }, true);
    if (line1)
        tje_ui_text_center(ren, 640, y + 108, line1, 1.6f, (SDL_Color){ 240, 240, 255, 255 }, true);
    if (line2)
        tje_ui_text_center(ren, 640, y + 146, line2, 1.6f, (SDL_Color){ 140, 230, 255, 255 }, true);
    if (hint) {
        float pulse = 0.65f + 0.35f * (float)sin(now * 4.0);
        SDL_Color c = { 255, 120, 190, (Uint8)(160 + 95 * pulse) };
        tje_ui_text_center(ren, 640, y + h - 62, hint, 1.4f, c, true);
    }
    int dots = ((int)(now * 3.0)) & 3;
    char d[8] = "....";
    d[dots] = 0;
    tje_ui_text_center(ren, 640, y + h - 30, d, 2.0f, (SDL_Color){ 255, 255, 255, 180 }, false);
}
