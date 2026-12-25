#include "ui.h"
#include "controls.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
    O_RESUME = 0,
    O_SCALE,
    O_WIDE,
    O_SIDE,
    O_INTEGER,
    O_VSYNC,
    O_FULLSCREEN,
    O_CONTROLS,
    O_VOLUME,
    O_SAVE_STATE,
    O_LOAD_STATE,
    O_SCREENSHOT,
    O_RETURN,
    O_QUIT,
    O_COUNT
};

struct TjeOverlay {
    TjeConfig *cfg;
    TjeControlsUi *controls;
    bool open;
    int focus;
    SDL_FRect rows[O_COUNT];
};

static const SDL_Color O_TEXT = { 242, 240, 255, 255 };
static const SDL_Color O_MUTED = { 164, 156, 208, 255 };
static const SDL_Color O_YELLOW = { 255, 216, 102, 255 };
static const SDL_Color O_PINK = { 255, 96, 178, 255 };
static const SDL_Color O_TEAL = { 96, 226, 214, 255 };
static const SDL_Color O_GREEN = { 132, 244, 158, 255 };
static const SDL_Color O_DIM = { 108, 100, 152, 255 };
static const SDL_Color O_BORDER = { 104, 80, 168, 255 };

TjeOverlay *tje_overlay_create(TjeConfig *cfg)
{
    TjeOverlay *ov = (TjeOverlay *)calloc(1, sizeof(TjeOverlay));
    if (!ov)
        return NULL;
    ov->cfg = cfg;
    ov->controls = tje_controls_ui_create(cfg);
    if (!ov->controls) {
        free(ov);
        return NULL;
    }
    return ov;
}

void tje_overlay_destroy(TjeOverlay *ov)
{
    if (!ov)
        return;
    tje_controls_ui_destroy(ov->controls);
    free(ov);
}

bool tje_overlay_is_open(const TjeOverlay *ov) { return ov && ov->open; }
void tje_overlay_set_open(TjeOverlay *ov, bool open) { if (ov) ov->open = open; }
void tje_overlay_open_controls(TjeOverlay *ov)
{
    if (ov) {
        ov->open = true;
        tje_controls_ui_open(ov->controls);
    }
}

static void build_rows(TjeOverlay *ov)
{
    float y = 172;
    for (int i = 0; i < O_COUNT; ++i) {
        ov->rows[i] = (SDL_FRect){ 330, y, 620, 30 };
        y += 34;
    }
}

static void adjust(TjeOverlay *ov, int dir, bool activate)
{
    TjeConfig *cfg = ov->cfg;
    switch (ov->focus) {
    case O_SCALE:
        cfg->scale_mode = (cfg->scale_mode + dir + TJE_SCALE_COUNT) % TJE_SCALE_COUNT;
        break;
    case O_WIDE:
        cfg->widescreen = activate ? !cfg->widescreen : (dir > 0);
        break;
    case O_SIDE:
        cfg->side_by_side_split = activate ? !cfg->side_by_side_split : (dir > 0);
        break;
    case O_INTEGER:
        cfg->integer_scale = activate ? !cfg->integer_scale : (dir > 0);
        break;
    case O_VSYNC:
        cfg->vsync = activate ? !cfg->vsync : (dir > 0);
        break;
    case O_FULLSCREEN:
        cfg->fullscreen = activate ? !cfg->fullscreen : (dir > 0);
        break;
    case O_VOLUME:
        cfg->volume += 0.05f * (float)dir;
        if (cfg->volume < 0.0f) cfg->volume = 0.0f;
        if (cfg->volume > 1.0f) cfg->volume = 1.0f;
        break;
    default:
        break;
    }
}

TjeOverlayAction tje_overlay_frame(TjeOverlay *ov, SDL_Renderer *ren,
                                   int win_logical_w, int win_logical_h,
                                   const TjeUiEvents *ev, double now, double dt,
                                   bool netplay_active, const char *net_status,
                                   bool widescreen_active, bool game_loaded)
{
    (void)dt;
    (void)game_loaded;
    if (!ov)
        return TJE_OVERLAY_NONE;
    build_rows(ov);
    TjeConfig *cfg = ov->cfg;
    float mx = 0, my = 0;
    if (win_logical_w > 0 && win_logical_h > 0) {
        mx = ev->mouse_x * 1280.0f / (float)win_logical_w;
        my = ev->mouse_y * 720.0f / (float)win_logical_h;
    }

    if (!ov->open) {
        if (ev->escape) {
            ov->open = true;
            ov->focus = O_RESUME;
            return TJE_OVERLAY_NONE;
        }
        return TJE_OVERLAY_NONE;
    }

    if (tje_controls_ui_is_open(ov->controls)) {
        TjeControlsResult cr = tje_controls_ui_update(ov->controls, ev, mx, my, now, dt);
        if (tje_controls_ui_is_open(ov->controls)) {
            tje_controls_ui_draw(ov->controls, ren, now);
            return cr == TJE_CONTROLS_CHANGED ? TJE_OVERLAY_SETTINGS_CHANGED : TJE_OVERLAY_NONE;
        }
        /* Controls closed this frame: redraw the pause menu with no input so
         * the closing key/click is not also applied to the pause menu. */
        TjeUiEvents none;
        memset(&none, 0, sizeof(none));
        TjeOverlayAction rest = tje_overlay_frame(ov, ren, win_logical_w, win_logical_h,
                                                  &none, now, dt, netplay_active, net_status,
                                                  widescreen_active, game_loaded);
        return cr == TJE_CONTROLS_CHANGED ? TJE_OVERLAY_SETTINGS_CHANGED : rest;
    }

    TjeOverlayAction action = TJE_OVERLAY_NONE;
    bool changed = false;
    if (ev->escape || ev->cancel) {
        ov->open = false;
        return TJE_OVERLAY_RESUME;
    }
    if (ev->up) ov->focus = (ov->focus + O_COUNT - 1) % O_COUNT;
    if (ev->down) ov->focus = (ov->focus + 1) % O_COUNT;
    if (ev->left) {
        adjust(ov, -1, false);
        changed = true;
    }
    if (ev->right) {
        adjust(ov, 1, false);
        changed = true;
    }
    if (ev->confirm) {
        if (ov->focus == O_RESUME) {
            ov->open = false;
            action = TJE_OVERLAY_RESUME;
        } else if (ov->focus == O_SCREENSHOT) {
            action = TJE_OVERLAY_SCREENSHOT;
        } else if (ov->focus == O_SAVE_STATE) {
            action = TJE_OVERLAY_SAVE_STATE;
        } else if (ov->focus == O_LOAD_STATE) {
            action = TJE_OVERLAY_LOAD_STATE;
        } else if (ov->focus == O_RETURN) {
            ov->open = false;
            action = TJE_OVERLAY_RETURN_TO_LAUNCHER;
        } else if (ov->focus == O_QUIT) {
            ov->open = false;
            action = TJE_OVERLAY_QUIT;
        } else if (ov->focus == O_CONTROLS) {
            tje_controls_ui_open(ov->controls);
        } else {
            if (ov->focus == O_VOLUME)
                adjust(ov, 1, false);
            else
                adjust(ov, 0, true);
            changed = true;
        }
    }
    if (ev->mouse_moved || ev->mouse_clicked) {
        for (int i = 0; i < O_COUNT; ++i) {
            SDL_FRect r = ov->rows[i];
            if (tje_ui_hit(mx, my, r.x, r.y, r.w, r.h)) {
                if (ev->mouse_moved && !ev->mouse_clicked)
                    ov->focus = i;
                if (ev->mouse_clicked) {
                    ov->focus = i;
                    if (i == O_RESUME) { ov->open = false; action = TJE_OVERLAY_RESUME; }
                    else if (i == O_SCREENSHOT) action = TJE_OVERLAY_SCREENSHOT;
                    else if (i == O_SAVE_STATE) action = TJE_OVERLAY_SAVE_STATE;
                    else if (i == O_LOAD_STATE) action = TJE_OVERLAY_LOAD_STATE;
                    else if (i == O_RETURN) { ov->open = false; action = TJE_OVERLAY_RETURN_TO_LAUNCHER; }
                    else if (i == O_QUIT) { ov->open = false; action = TJE_OVERLAY_QUIT; }
                    else if (i == O_CONTROLS) { tje_controls_ui_open(ov->controls); }
                    else {
                        if (i == O_VOLUME) {
                            float sx = 716, sw = 150;
                            float t = (mx - sx) / sw;
                            if (t < 0) t = 0;
                            if (t > 1) t = 1;
                            cfg->volume = t;
                        } else if (tje_ui_hit(mx, my, 890, r.y, 60, r.h)) {
                            adjust(ov, 1, false);
                        } else if (tje_ui_hit(mx, my, 710, r.y, 44, r.h)) {
                            adjust(ov, -1, false);
                        } else {
                            adjust(ov, 0, true);
                        }
                        changed = true;
                    }
                }
                break;
            }
        }
    }
    if (changed)
        action = TJE_OVERLAY_SETTINGS_CHANGED;

    /* Draw overlay */
    tje_ui_dim(ren, 0.68f);
    float px = 310, py = 44, pw = 660, ph = 660;
    tje_ui_panel(ren, px, py, pw, ph, (SDL_Color){ 16, 12, 40, 248 }, O_BORDER, O_PINK);
    float pulse = 0.7f + 0.3f * (float)sin(now * 3.0);
    tje_ui_text_center(ren, 640, py + 22, "PAUSED", 4.0f,
                       (SDL_Color){ 255, (Uint8)(210 + 30 * pulse), (Uint8)(90 + 30 * pulse), 255 }, true);
    char wsline[128];
    snprintf(wsline, sizeof(wsline), "WIDESCREEN: %s", widescreen_active ? "ACTIVE IN-GAME" : "STANDBY (MENU / MAP / JAM OUT)");
    tje_ui_text_center(ren, 640, py + 74, wsline, 1.6f, widescreen_active ? O_TEAL : O_DIM, true);
    if (netplay_active && net_status && *net_status) {
        tje_ui_text_center(ren, 640, py + 96, net_status, 1.4f, O_GREEN, true);
    } else {
        tje_ui_text_center(ren, 640, py + 96, "OFFLINE - LOCAL PLAY", 1.4f, O_MUTED, true);
    }
    tje_ui_rect(ren, px + 24, py + 116, pw - 48, 2, (SDL_Color){ 88, 68, 146, 255 });

    static const char *labels[O_COUNT] = {
        "RESUME GAME", "PIXEL SCALING", "WIDESCREEN (IN-GAME)", "SIDE-BY-SIDE SPLIT-SCREEN",
        "INTEGER SCALING", "VSYNC", "FULLSCREEN", "CONTROLS...", "VOLUME", "SAVE STATE",
        "LOAD STATE", "SAVE SCREENSHOT", "RETURN TO LAUNCHER", "QUIT APPLICATION"
    };
    for (int i = 0; i < O_COUNT; ++i) {
        SDL_FRect r = ov->rows[i];
        bool f = ov->focus == i;
        if (f) {
            tje_ui_rect(ren, r.x, r.y, r.w, r.h, (SDL_Color){ 62, 38, 108, 255 });
            tje_ui_rect(ren, r.x, r.y, 4, r.h, O_YELLOW);
        }
        tje_ui_text(ren, r.x + 22, r.y + 9, labels[i], 2.0f, f ? O_YELLOW : O_TEXT, true);
        if (i == O_SCALE) {
            tje_ui_text(ren, 716, r.y + 9, "<", 2.0f, f ? O_YELLOW : O_DIM, false);
            tje_ui_text_center(ren, 810, r.y + 9, tje_scale_mode_name((TjeScaleMode)cfg->scale_mode),
                               1.6f, f ? O_YELLOW : O_TEXT, true);
            tje_ui_text_right(ren, 950, r.y + 9, ">", 2.0f, f ? O_YELLOW : O_DIM, false);
        } else if (i == O_WIDE || i == O_SIDE || i == O_INTEGER || i == O_VSYNC || i == O_FULLSCREEN) {
            bool on = (i == O_WIDE) ? cfg->widescreen :
                      (i == O_SIDE ? cfg->side_by_side_split :
                       (i == O_INTEGER ? cfg->integer_scale :
                        (i == O_VSYNC ? cfg->vsync : cfg->fullscreen)));
            tje_ui_text(ren, 716, r.y + 9, "<", 2.0f, f ? O_YELLOW : O_DIM, false);
            tje_ui_text_center(ren, 810, r.y + 9, on ? "ON" : "OFF", 2.0f,
                               on ? O_GREEN : O_MUTED, true);
            tje_ui_text_right(ren, 950, r.y + 9, ">", 2.0f, f ? O_YELLOW : O_DIM, false);
        } else if (i == O_VOLUME) {
            float sx = 716, sw = 150;
            tje_ui_rect(ren, sx, r.y + 13, sw, 8, (SDL_Color){ 34, 28, 72, 255 });
            tje_ui_rect(ren, sx, r.y + 13, sw * cfg->volume, 8, f ? O_YELLOW : O_PINK);
            tje_ui_rect(ren, sx + sw * cfg->volume - 4, r.y + 8, 8, 18, f ? O_YELLOW : O_TEXT);
            char vb[16];
            snprintf(vb, sizeof(vb), "%d%%", (int)(cfg->volume * 100.0f + 0.5f));
            tje_ui_text_right(ren, 950, r.y + 9, vb, 2.0f, f ? O_YELLOW : O_MUTED, true);
        } else if (i == O_CONTROLS || i == O_SAVE_STATE || i == O_LOAD_STATE ||
                   i == O_SCREENSHOT || i == O_RETURN || i == O_QUIT) {
            if (f)
                tje_ui_text_right(ren, 930, r.y + 9, "ENTER", 1.4f, O_YELLOW, true);
        }
    }
    tje_ui_text_center(ren, 640, py + ph - 46, "ESC / BACK: RESUME    ARROWS: NAVIGATE    ENTER: SELECT",
                       1.4f, O_MUTED, true);
    tje_ui_text_center(ren, 640, py + ph - 24, "CHANGES ARE APPLIED LIVE AND SAVED AUTOMATICALLY", 1.0f, O_DIM, true);
    return action;
}
