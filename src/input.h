#ifndef TJE_INPUT_H
#define TJE_INPUT_H

#include <SDL3/SDL.h>
#include <stdbool.h>
#include <stdint.h>

/* Frontend pad mask bit positions (gamepad ordering used by the input
 * backend and CLI input script). */
enum {
    TJE_PAD_B = 0,
    TJE_PAD_Y = 1,
    TJE_PAD_SELECT = 2,
    TJE_PAD_START = 3,
    TJE_PAD_UP = 4,
    TJE_PAD_DOWN = 5,
    TJE_PAD_LEFT = 6,
    TJE_PAD_RIGHT = 7,
    TJE_PAD_A = 8,
    TJE_PAD_X = 9,
    TJE_PAD_L = 10,
    TJE_PAD_R = 11,
    TJE_PAD_L2 = 12,
    TJE_PAD_R2 = 13,
    TJE_PAD_L3 = 14,
    TJE_PAD_R3 = 15
};

typedef struct {
    bool up, down, left, right;
    bool confirm, cancel, escape;
    bool tab_next, tab_prev;
    bool text_changed;
    char text[32];
    bool backspace;
    bool mouse_moved;
    bool mouse_clicked;
    bool mouse_released;
    bool mouse_down;
    bool mouse_right_clicked;
    float mouse_x, mouse_y;
    bool wheel_up, wheel_down;
    bool fullscreen_toggle;
    bool screenshot;
    bool help_toggle;
    bool fps_toggle;
    bool quick_save;
    bool quick_load;
    bool quit_request;
    /* Raw presses for the controls rebinding screen. */
    bool key_pressed;
    int key_scancode;       /* SDL_Scancode */
    bool gamepad_button_pressed;
    int gamepad_button;     /* SDL_GamepadButton */
} TjeUiEvents;

struct TjeConfig;
typedef struct TjeInput TjeInput;

TjeInput *tje_input_create(void);
void tje_input_destroy(TjeInput *inp);
void tje_input_handle_event(TjeInput *inp, const SDL_Event *ev, TjeUiEvents *ui);
void tje_input_poll(TjeInput *inp, const struct TjeConfig *cfg, TjeUiEvents *ui);
uint16_t tje_input_pad(const TjeInput *inp, int port);
int tje_input_controller_count(const TjeInput *inp);
const char *tje_input_controller_name(const TjeInput *inp, int index);

#endif
