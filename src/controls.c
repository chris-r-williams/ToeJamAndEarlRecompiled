#include "controls.h"
#include "ui.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CTRL_COLS 3
#define CTRL_ACTIONS 8
#define CTRL_ROW_BUTTONS 8
#define CTRL_FOCUS_COUNT (CTRL_ACTIONS + 1)

static const float COL_X[CTRL_COLS] = { 150.0f, 485.0f, 820.0f };
static const float COL_W = 310.0f;
static const float ROW_Y0 = 170.0f;
static const float ROW_STEP = 42.0f;
static const float ROW_H = 36.0f;
static const float BTN_Y = 542.0f;
static const float BTN_H = 38.0f;

struct TjeControlsUi {
    TjeConfig *cfg;
    bool open;
    int focus_col;
    int focus_row; /* 0..7 actions, 8 = reset/done buttons */
    int capture_col; /* -1 idle, 0 P1 keyboard, 1 P2 keyboard, 2 gamepad */
    int capture_row;
    char msg[96];
    double msg_until;
};

static const SDL_Color TC_TEXT = { 242, 240, 255, 255 };
static const SDL_Color TC_MUTED = { 164, 156, 208, 255 };
static const SDL_Color TC_DIM = { 108, 100, 152, 255 };
static const SDL_Color TC_YELLOW = { 255, 216, 102, 255 };
static const SDL_Color TC_PINK = { 255, 96, 178, 255 };
static const SDL_Color TC_TEAL = { 96, 226, 214, 255 };
static const SDL_Color TC_GREEN = { 132, 244, 158, 255 };
static const SDL_Color TC_BORDER = { 104, 80, 168, 255 };
static const SDL_Color TC_CTRL = { 28, 22, 62, 255 };
static const SDL_Color TC_CTRL_FOCUS = { 62, 38, 108, 255 };

static const char *action_label(int action)
{
    static const char *labels[TJE_CTRL_COUNT] = {
        "MOVE UP", "MOVE DOWN", "MOVE LEFT", "MOVE RIGHT",
        "A BUTTON", "B BUTTON", "C BUTTON", "START"
    };
    return (action >= 0 && action < TJE_CTRL_COUNT) ? labels[action] : "?";
}

static const char *action_short(int action)
{
    static const char *labels[TJE_CTRL_COUNT] = {
        "UP", "DOWN", "LEFT", "RIGHT", "A", "B", "C", "START"
    };
    return (action >= 0 && action < TJE_CTRL_COUNT) ? labels[action] : "?";
}

static void upper_copy(char *out, size_t outlen, const char *in)
{
    size_t i = 0;
    if (!outlen)
        return;
    if (in) {
        for (; in[i] && i + 1 < outlen; ++i)
            out[i] = (char)toupper((unsigned char)in[i]);
    }
    out[i] = 0;
}

static void key_name(int scancode, char *out, size_t outlen)
{
    switch (scancode) {
    case SDL_SCANCODE_RETURN: snprintf(out, outlen, "ENTER"); return;
    case SDL_SCANCODE_KP_ENTER: snprintf(out, outlen, "KP ENTER"); return;
    case SDL_SCANCODE_ESCAPE: snprintf(out, outlen, "ESC"); return;
    case SDL_SCANCODE_BACKSPACE: snprintf(out, outlen, "BACKSPACE"); return;
    case SDL_SCANCODE_LSHIFT: snprintf(out, outlen, "L SHIFT"); return;
    case SDL_SCANCODE_RSHIFT: snprintf(out, outlen, "R SHIFT"); return;
    case SDL_SCANCODE_LCTRL: snprintf(out, outlen, "L CTRL"); return;
    case SDL_SCANCODE_RCTRL: snprintf(out, outlen, "R CTRL"); return;
    case SDL_SCANCODE_LALT: snprintf(out, outlen, "L ALT"); return;
    case SDL_SCANCODE_RALT: snprintf(out, outlen, "R ALT"); return;
    case SDL_SCANCODE_DELETE: snprintf(out, outlen, "DELETE"); return;
    case SDL_SCANCODE_INSERT: snprintf(out, outlen, "INSERT"); return;
    case SDL_SCANCODE_HOME: snprintf(out, outlen, "HOME"); return;
    case SDL_SCANCODE_END: snprintf(out, outlen, "END"); return;
    case SDL_SCANCODE_PAGEUP: snprintf(out, outlen, "PAGE UP"); return;
    case SDL_SCANCODE_PAGEDOWN: snprintf(out, outlen, "PAGE DOWN"); return;
    case SDL_SCANCODE_CAPSLOCK: snprintf(out, outlen, "CAPS LOCK"); return;
    default: break;
    }
    if (scancode < 0 || scancode >= SDL_SCANCODE_COUNT) {
        snprintf(out, outlen, "UNBOUND");
        return;
    }
    const char *nm = SDL_GetScancodeName((SDL_Scancode)scancode);
    if (!nm || !*nm) {
        snprintf(out, outlen, "KEY %d", scancode);
        return;
    }
    upper_copy(out, outlen, nm);
}

static void pad_name(int button, char *out, size_t outlen)
{
    switch (button) {
    case SDL_GAMEPAD_BUTTON_SOUTH: snprintf(out, outlen, "SOUTH"); return;
    case SDL_GAMEPAD_BUTTON_EAST: snprintf(out, outlen, "EAST"); return;
    case SDL_GAMEPAD_BUTTON_WEST: snprintf(out, outlen, "WEST"); return;
    case SDL_GAMEPAD_BUTTON_NORTH: snprintf(out, outlen, "NORTH"); return;
    case SDL_GAMEPAD_BUTTON_BACK: snprintf(out, outlen, "BACK"); return;
    case SDL_GAMEPAD_BUTTON_GUIDE: snprintf(out, outlen, "GUIDE"); return;
    case SDL_GAMEPAD_BUTTON_START: snprintf(out, outlen, "START"); return;
    case SDL_GAMEPAD_BUTTON_LEFT_STICK: snprintf(out, outlen, "L3"); return;
    case SDL_GAMEPAD_BUTTON_RIGHT_STICK: snprintf(out, outlen, "R3"); return;
    case SDL_GAMEPAD_BUTTON_LEFT_SHOULDER: snprintf(out, outlen, "LB"); return;
    case SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER: snprintf(out, outlen, "RB"); return;
    case SDL_GAMEPAD_BUTTON_DPAD_UP: snprintf(out, outlen, "D-PAD UP"); return;
    case SDL_GAMEPAD_BUTTON_DPAD_DOWN: snprintf(out, outlen, "D-PAD DOWN"); return;
    case SDL_GAMEPAD_BUTTON_DPAD_LEFT: snprintf(out, outlen, "D-PAD LEFT"); return;
    case SDL_GAMEPAD_BUTTON_DPAD_RIGHT: snprintf(out, outlen, "D-PAD RIGHT"); return;
    case SDL_GAMEPAD_BUTTON_MISC1: snprintf(out, outlen, "MISC 1"); return;
    case SDL_GAMEPAD_BUTTON_TOUCHPAD: snprintf(out, outlen, "TOUCHPAD"); return;
    case SDL_GAMEPAD_BUTTON_RIGHT_PADDLE1: snprintf(out, outlen, "PADDLE R1"); return;
    case SDL_GAMEPAD_BUTTON_LEFT_PADDLE1: snprintf(out, outlen, "PADDLE L1"); return;
    case SDL_GAMEPAD_BUTTON_RIGHT_PADDLE2: snprintf(out, outlen, "PADDLE R2"); return;
    case SDL_GAMEPAD_BUTTON_LEFT_PADDLE2: snprintf(out, outlen, "PADDLE L2"); return;
    default: break;
    }
    if (button < 0 || button >= SDL_GAMEPAD_BUTTON_COUNT) {
        snprintf(out, outlen, "UNBOUND");
        return;
    }
    const char *nm = SDL_GetGamepadStringForButton((SDL_GamepadButton)button);
    if (!nm || !*nm) {
        snprintf(out, outlen, "BTN %d", button);
        return;
    }
    upper_copy(out, outlen, nm);
}

static void set_message(TjeControlsUi *ui, const char *msg, double now)
{
    snprintf(ui->msg, sizeof(ui->msg), "%s", msg ? msg : "");
    ui->msg_until = now + 2.2;
}

static void start_capture(TjeControlsUi *ui, int col, int row)
{
    if (!ui || col < 0 || col > 2 || row < 0 || row >= TJE_CTRL_COUNT)
        return;
    ui->capture_col = col;
    ui->capture_row = row;
    ui->focus_col = col;
    ui->focus_row = row;
}

static bool hit_binding(const TjeControlsUi *ui, float mx, float my, int *col, int *row)
{
    (void)ui;
    for (int c = 0; c < CTRL_COLS; ++c) {
        if (mx < COL_X[c] || mx >= COL_X[c] + COL_W)
            continue;
        for (int r = 0; r < CTRL_ACTIONS; ++r) {
            float y = ROW_Y0 + r * ROW_STEP;
            if (my >= y && my < y + ROW_H) {
                *col = c;
                *row = r;
                return true;
            }
        }
    }
    return false;
}

TjeControlsUi *tje_controls_ui_create(TjeConfig *cfg)
{
    TjeControlsUi *ui = (TjeControlsUi *)calloc(1, sizeof(TjeControlsUi));
    if (!ui)
        return NULL;
    ui->cfg = cfg;
    ui->capture_col = -1;
    return ui;
}

void tje_controls_ui_destroy(TjeControlsUi *ui)
{
    free(ui);
}

void tje_controls_ui_open(TjeControlsUi *ui)
{
    if (!ui)
        return;
    ui->open = true;
    ui->focus_col = 0;
    ui->focus_row = 0;
    ui->capture_col = -1;
    ui->capture_row = 0;
    ui->msg[0] = 0;
    ui->msg_until = 0.0;
}

bool tje_controls_ui_is_open(const TjeControlsUi *ui)
{
    return ui && ui->open;
}

static void assign_binding(TjeControlsUi *ui, int col, int row, int value, bool *changed, double now)
{
    TjeConfig *cfg = ui->cfg;
    if (!cfg)
        return;
    int *bindings = NULL;
    if (col == 0 || col == 1) {
        bindings = cfg->kb_binding[col];
    } else {
        bindings = cfg->pad_binding;
    }
    int old = bindings[row];
    if (old != value) {
        /* Swap with the conflicting action so every binding stays unique. */
        for (int i = 0; i < TJE_CTRL_COUNT; ++i) {
            if (i != row && bindings[i] == value) {
                bindings[i] = old;
                break;
            }
        }
        bindings[row] = value;
        *changed = true;
        char msg[96];
        snprintf(msg, sizeof(msg), "%s: %s REBOUND", action_short(row),
                 col == 2 ? "GAMEPAD" : (col == 0 ? "PLAYER 1" : "PLAYER 2"));
        set_message(ui, msg, now);
    } else {
        set_message(ui, "BINDING UNCHANGED", now);
    }
}

TjeControlsResult tje_controls_ui_update(TjeControlsUi *ui, const TjeUiEvents *ev,
                                         float mx, float my, double now, double dt)
{
    (void)dt;
    if (!ui || !ui->open || !ev)
        return TJE_CONTROLS_NONE;

    if (ui->capture_col >= 0) {
        bool pad = (ui->capture_col == 2);
        bool cancel = false;
        bool assign = false;
        int value = 0;

        if (!pad) {
            if (ev->key_pressed) {
                if (ev->key_scancode == SDL_SCANCODE_ESCAPE) {
                    cancel = true;
                } else {
                    assign = true;
                    value = ev->key_scancode;
                }
            } else if (ev->cancel && !ev->confirm) {
                cancel = true;
            }
        } else {
            if (ev->gamepad_button_pressed) {
                int b = ev->gamepad_button;
                if (b == SDL_GAMEPAD_BUTTON_BACK || b == SDL_GAMEPAD_BUTTON_GUIDE) {
                    cancel = true;
                } else if (b >= 0 && b < SDL_GAMEPAD_BUTTON_COUNT) {
                    assign = true;
                    value = b;
                }
            } else if (ev->escape || ev->cancel) {
                cancel = true;
            }
        }

        if (cancel) {
            ui->capture_col = -1;
            set_message(ui, "REBIND CANCELLED", now);
            return TJE_CONTROLS_NONE;
        }
        if (assign) {
            bool changed = false;
            assign_binding(ui, ui->capture_col, ui->capture_row, value, &changed, now);
            ui->capture_col = -1;
            return changed ? TJE_CONTROLS_CHANGED : TJE_CONTROLS_NONE;
        }
        return TJE_CONTROLS_NONE;
    }

    if (ev->escape || ev->cancel) {
        ui->open = false;
        return TJE_CONTROLS_CLOSED;
    }

    if (ev->up) {
        if (ui->focus_row > 0) ui->focus_row--;
        else ui->focus_row = CTRL_FOCUS_COUNT - 1;
        if (ui->focus_row == CTRL_ROW_BUTTONS && ui->focus_col == 1)
            ui->focus_col = 0;
    }
    if (ev->down) {
        if (ui->focus_row < CTRL_FOCUS_COUNT - 1) ui->focus_row++;
        else ui->focus_row = 0;
        if (ui->focus_row == CTRL_ROW_BUTTONS && ui->focus_col == 1)
            ui->focus_col = 2;
    }
    if (ev->left) {
        if (ui->focus_row == CTRL_ROW_BUTTONS)
            ui->focus_col = (ui->focus_col == 2) ? 0 : 2;
        else
            ui->focus_col = (ui->focus_col + CTRL_COLS - 1) % CTRL_COLS;
    }
    if (ev->right) {
        if (ui->focus_row == CTRL_ROW_BUTTONS)
            ui->focus_col = (ui->focus_col == 0) ? 2 : 0;
        else
            ui->focus_col = (ui->focus_col + 1) % CTRL_COLS;
    }

    bool activate = ev->confirm;
    if (ev->mouse_moved || ev->mouse_clicked) {
        int c = 0, r = 0;
        if (hit_binding(ui, mx, my, &c, &r)) {
            if (ev->mouse_moved && !ev->mouse_clicked) {
                ui->focus_col = c;
                ui->focus_row = r;
            } else if (ev->mouse_clicked) {
                ui->focus_col = c;
                ui->focus_row = r;
                start_capture(ui, c, r);
                return TJE_CONTROLS_NONE;
            }
        } else if (my >= BTN_Y && my < BTN_Y + BTN_H) {
            if (mx >= COL_X[0] && mx < COL_X[0] + COL_W) {
                if (ev->mouse_moved && !ev->mouse_clicked) {
                    ui->focus_row = CTRL_ROW_BUTTONS;
                    ui->focus_col = 0;
                } else if (ev->mouse_clicked) {
                    ui->focus_row = CTRL_ROW_BUTTONS;
                    ui->focus_col = 0;
                    activate = true;
                }
            } else if (mx >= COL_X[2] && mx < COL_X[2] + COL_W) {
                if (ev->mouse_moved && !ev->mouse_clicked) {
                    ui->focus_row = CTRL_ROW_BUTTONS;
                    ui->focus_col = 2;
                } else if (ev->mouse_clicked) {
                    ui->focus_row = CTRL_ROW_BUTTONS;
                    ui->focus_col = 2;
                    activate = true;
                }
            }
        }
    }

    if (activate) {
        if (ui->focus_row < CTRL_ACTIONS) {
            start_capture(ui, ui->focus_col, ui->focus_row);
        } else if (ui->focus_col == 0) {
            tje_config_reset_bindings(ui->cfg);
            set_message(ui, "DEFAULT BINDINGS RESTORED", now);
            return TJE_CONTROLS_CHANGED;
        } else {
            ui->open = false;
            return TJE_CONTROLS_CLOSED;
        }
    }
    return TJE_CONTROLS_NONE;
}

void tje_controls_ui_draw(TjeControlsUi *ui, SDL_Renderer *ren, double now)
{
    if (!ui || !ui->open || !ren)
        return;
    TjeConfig *cfg = ui->cfg;
    float pulse = 0.5f + 0.5f * (float)sin(now * 7.0);

    tje_ui_dim(ren, 0.84f);
    float px = 120, py = 36, pw = 1040, ph = 648;
    tje_ui_panel(ren, px, py, pw, ph, (SDL_Color){ 16, 12, 40, 250 }, TC_BORDER, TC_PINK);

    SDL_Color title_c = ui->capture_col >= 0
        ? (SDL_Color){ 255, (Uint8)(140 + 80 * pulse), 96, 255 }
        : TC_YELLOW;
    tje_ui_text_center(ren, 640, py + 22, "CONTROLS", 3.0f, title_c, true);
    if (ui->capture_col >= 0) {
        const char *prompt = ui->capture_col == 2
            ? "PRESS A GAMEPAD BUTTON FOR THIS ACTION   (ESC / BACK CANCELS)"
            : "PRESS A KEY FOR THIS ACTION   (ESC CANCELS)";
        tje_ui_text_center(ren, 640, py + 66, prompt, 1.4f, TC_TEAL, true);
    } else {
        tje_ui_text_center(ren, 640, py + 66,
                           "VIEW AND REBIND KEYBOARD / GAMEPAD CONTROLS - CHANGES APPLY LIVE",
                           1.4f, TC_MUTED, true);
    }

    static const char *headers[CTRL_COLS] = {
        "PLAYER 1 KEYBOARD", "PLAYER 2 KEYBOARD", "GAMEPAD (BOTH PADS)"
    };
    static const SDL_Color header_cols[CTRL_COLS] = {
        { 255, 216, 102, 255 }, { 96, 226, 214, 255 }, { 255, 96, 178, 255 }
    };
    for (int c = 0; c < CTRL_COLS; ++c) {
        tje_ui_text_center(ren, COL_X[c] + COL_W * 0.5f, ROW_Y0 - 32, headers[c], 1.6f,
                           header_cols[c], true);
        tje_ui_rect(ren, COL_X[c], ROW_Y0 - 12, COL_W, 2, (SDL_Color){ 88, 68, 146, 255 });
    }

    for (int c = 0; c < CTRL_COLS; ++c) {
        for (int r = 0; r < CTRL_ACTIONS; ++r) {
            float x = COL_X[c];
            float y = ROW_Y0 + r * ROW_STEP;
            bool capturing = (ui->capture_col == c && ui->capture_row == r);
            bool focused = (ui->capture_col < 0 && ui->focus_col == c && ui->focus_row == r);

            SDL_Color bg = capturing ? (SDL_Color){ 74, 38, 92, 255 }
                          : (focused ? TC_CTRL_FOCUS : (SDL_Color){ 20, 16, 48, 255 });
            SDL_Color border = capturing
                ? (SDL_Color){ 255, (Uint8)(150 + 90 * pulse), 96, 255 }
                : (focused ? TC_YELLOW : TC_BORDER);
            tje_ui_rect(ren, x, y, COL_W, ROW_H, bg);
            tje_ui_rect_outline(ren, x, y, COL_W, ROW_H, border, 2);

            SDL_Color lc = (capturing || focused) ? TC_YELLOW : TC_TEXT;
            tje_ui_text(ren, x + 12, y + 11, action_label(r), 1.6f, lc, true);

            SDL_FRect vb = { x + 144, y + 4, 156, 28 };
            bool pad = (c == 2);
            int code = pad ? cfg->pad_binding[r] : cfg->kb_binding[c][r];
            char name[40];
            if (pad)
                pad_name(code, name, sizeof(name));
            else
                key_name(code, name, sizeof(name));

            SDL_Color vfill = capturing ? (SDL_Color){ 116, 52, 86, 255 }
                              : (focused ? (SDL_Color){ 88, 56, 140, 255 } : TC_CTRL);
            tje_ui_rect(ren, vb.x, vb.y, vb.w, vb.h, vfill);
            tje_ui_rect_outline(ren, vb.x, vb.y, vb.w, vb.h,
                                capturing ? TC_YELLOW : (focused ? TC_YELLOW : TC_BORDER), 2);
            if (capturing) {
                const char *pt = pad ? "PRESS BUTTON..." : "PRESS KEY...";
                tje_ui_text_center(ren, vb.x + vb.w * 0.5f, vb.y + 9,
                                   pt, 1.2f, TC_YELLOW, true);
            } else {
                tje_ui_text_center(ren, vb.x + vb.w * 0.5f, vb.y + 8, name, 1.4f,
                                   focused ? TC_YELLOW : TC_TEXT, true);
            }
        }
    }

    /* Footer buttons: reset defaults and done. */
    bool reset_focus = (ui->capture_col < 0 && ui->focus_row == CTRL_ROW_BUTTONS && ui->focus_col == 0);
    bool done_focus = (ui->capture_col < 0 && ui->focus_row == CTRL_ROW_BUTTONS && ui->focus_col == 2);
    SDL_FRect rb = { COL_X[0], BTN_Y, COL_W, BTN_H };
    SDL_FRect db = { COL_X[2], BTN_Y, COL_W, BTN_H };
    tje_ui_rect(ren, rb.x, rb.y, rb.w, rb.h, reset_focus ? (SDL_Color){ 96, 44, 120, 255 } : TC_CTRL);
    tje_ui_rect_outline(ren, rb.x, rb.y, rb.w, rb.h, reset_focus ? TC_YELLOW : TC_BORDER, 2);
    tje_ui_text_center(ren, rb.x + rb.w * 0.5f, rb.y + 12, "RESET DEFAULTS", 1.8f,
                       reset_focus ? TC_YELLOW : TC_TEXT, true);

    tje_ui_rect(ren, db.x, db.y, db.w, db.h, done_focus ? (SDL_Color){ 96, 44, 120, 255 } : (SDL_Color){ 34, 58, 78, 255 });
    tje_ui_rect_outline(ren, db.x, db.y, db.w, db.h, done_focus ? TC_YELLOW : TC_BORDER, 2);
    tje_ui_text_center(ren, db.x + db.w * 0.5f, db.y + 12, "DONE", 1.8f,
                       done_focus ? TC_YELLOW : TC_GREEN, true);

    if (now < ui->msg_until && ui->msg[0]) {
        tje_ui_text_center(ren, 640, BTN_Y + 9, ui->msg, 1.3f, TC_GREEN, true);
    } else {
        tje_ui_text_center(ren, 640, BTN_Y + 2, "CHANGES APPLY LIVE", 1.2f, TC_MUTED, true);
        tje_ui_text_center(ren, 640, BTN_Y + 18, "AND SAVE AUTOMATICALLY", 1.2f, TC_DIM, true);
    }

    tje_ui_text_center(ren, 640, 604,
                       "ARROWS: SELECT   ENTER / CLICK: REBIND   ESC / BACK: CLOSE",
                       1.4f, TC_MUTED, true);
    tje_ui_text_center(ren, 640, 632,
                       "LEFT STICK ALWAYS MOVES - BACK / GUIDE AND ESC STAY RESERVED FOR MENUS",
                       1.1f, TC_DIM, true);
    tje_ui_text_right(ren, px + pw - 24, 656,
                      "KEYBOARD PLAYER 1 / 2 + GAMEPAD SHARED BY BOTH CONTROLLERS",
                      1.0f, TC_DIM, true);
}
