#ifndef TJE_RENDER_H
#define TJE_RENDER_H

#include <SDL3/SDL.h>
#include <stdbool.h>
#include <stdint.h>

typedef enum TjeScaleMode {
    TJE_SCALE_NEAREST = 0,
    TJE_SCALE_BILINEAR,
    TJE_SCALE_SHARP,
    TJE_SCALE_SCALE2X,
    TJE_SCALE_SCALE3X,
    TJE_SCALE_EAGLE2X,
    TJE_SCALE_CRT,
    TJE_SCALE_LCD,
    TJE_SCALE_PIXELART,
    TJE_SCALE_COUNT
} TjeScaleMode;

typedef struct TjeRenderer TjeRenderer;

const char *tje_scale_mode_name(TjeScaleMode mode);
TjeScaleMode tje_scale_mode_from_string(const char *s);

TjeRenderer *tje_renderer_create(SDL_Renderer *sdl);
void tje_renderer_destroy(TjeRenderer *r);

/* Draw an RGB565 frame to the full window (letterboxed, with the chosen filter). */
void tje_renderer_draw(TjeRenderer *r, const uint16_t *rgb565, int src_w, int src_h,
                       int win_w, int win_h, TjeScaleMode mode, bool integer_scale);

/* Capture the last rendered backbuffer to a BMP file. Call before SDL_RenderPresent. */
bool tje_renderer_save_screenshot(TjeRenderer *r, const char *path);

/* Save a raw RGB565 frame as a 24-bit BMP (independent of the renderer). */
bool tje_save_rgb565_bmp(const uint16_t *rgb565, int w, int h, const char *path);

#endif
