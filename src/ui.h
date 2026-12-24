#ifndef TJE_UI_H
#define TJE_UI_H

#include <SDL3/SDL.h>
#include <stdbool.h>
#include <stdint.h>

#include "config.h"
#include "input.h"
#include "rom.h"
#include "assets.h"

/* Shared drawing helpers (virtual 1280x720 canvas). */
void tje_ui_init(SDL_Renderer *ren);
void tje_ui_shutdown(void);
void tje_ui_draw_background(SDL_Renderer *ren);
float tje_ui_text_width(const char *text, float scale);
void tje_ui_text(SDL_Renderer *ren, float x, float y, const char *text, float scale,
                 SDL_Color color, bool shadow);
void tje_ui_text_center(SDL_Renderer *ren, float cx, float y, const char *text, float scale,
                        SDL_Color color, bool shadow);
void tje_ui_text_right(SDL_Renderer *ren, float right_x, float y, const char *text, float scale,
                       SDL_Color color, bool shadow);
int tje_ui_text_wrap(SDL_Renderer *ren, float x, float y, float max_width, const char *text,
                     float scale, SDL_Color color, bool shadow, int max_lines);
void tje_ui_rect(SDL_Renderer *ren, float x, float y, float w, float h, SDL_Color c);
void tje_ui_rect_outline(SDL_Renderer *ren, float x, float y, float w, float h, SDL_Color c, float t);
void tje_ui_panel(SDL_Renderer *ren, float x, float y, float w, float h,
                  SDL_Color fill, SDL_Color border, SDL_Color accent);
bool tje_ui_hit(float mx, float my, float x, float y, float w, float h);
void tje_ui_dim(SDL_Renderer *ren, float alpha);

/* Launcher */
typedef enum {
    TJE_LAUNCHER_NONE = 0,
    TJE_LAUNCHER_LAUNCH,
    TJE_LAUNCHER_QUIT,
    TJE_LAUNCHER_ROM_SELECTED
} TjeLauncherEvent;

typedef struct TjeLauncher TjeLauncher;

TjeLauncher *tje_launcher_create(TjeConfig *cfg);
void tje_launcher_destroy(TjeLauncher *ui);
TjeLauncherEvent tje_launcher_frame(TjeLauncher *ui, SDL_Renderer *ren,
                                    int win_logical_w, int win_logical_h,
                                    const TjeUiEvents *ev, const TjeInput *input,
                                    double now, double dt);
void tje_launcher_set_rom_result(TjeLauncher *ui, const TjeRomInfo *rom,
                                 const TjeAssetPack *assets, const char *error);
const char *tje_launcher_pending_rom(const TjeLauncher *ui);
void tje_launcher_notify_launch_error(TjeLauncher *ui, const char *msg);
void tje_launcher_show_help(TjeLauncher *ui, bool open);
void tje_launcher_show_controls(TjeLauncher *ui, bool open);
void tje_launcher_open_browser(TjeLauncher *ui);

/* In-game pause / settings overlay */
typedef enum {
    TJE_OVERLAY_NONE = 0,
    TJE_OVERLAY_RESUME,
    TJE_OVERLAY_RETURN_TO_LAUNCHER,
    TJE_OVERLAY_QUIT,
    TJE_OVERLAY_SCREENSHOT,
    TJE_OVERLAY_SAVE_STATE,
    TJE_OVERLAY_LOAD_STATE,
    TJE_OVERLAY_SETTINGS_CHANGED
} TjeOverlayAction;

typedef struct TjeOverlay TjeOverlay;

TjeOverlay *tje_overlay_create(TjeConfig *cfg);
void tje_overlay_destroy(TjeOverlay *ov);
TjeOverlayAction tje_overlay_frame(TjeOverlay *ov, SDL_Renderer *ren,
                                   int win_logical_w, int win_logical_h,
                                   const TjeUiEvents *ev, double now, double dt,
                                   bool netplay_active, const char *net_status,
                                   bool widescreen_active, bool game_loaded);
bool tje_overlay_is_open(const TjeOverlay *ov);
void tje_overlay_set_open(TjeOverlay *ov, bool open);
void tje_overlay_open_controls(TjeOverlay *ov);

/* Modal info / lobby screen drawn using UI helpers. */
void tje_ui_draw_modal(SDL_Renderer *ren, const char *title, const char *line1,
                       const char *line2, const char *hint, double now);

#endif
