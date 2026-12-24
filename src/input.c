#include "input.h"
#include "config.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_PADS 4

typedef struct {
    SDL_Gamepad *gp;
    SDL_JoystickID id;
    char name[96];
} PadSlot;

struct TjeInput {
    bool key_down[SDL_SCANCODE_COUNT];
    PadSlot slots[MAX_PADS];
    int nslots;
    uint16_t pad_mask[2];
    bool prev_gp_up, prev_gp_down, prev_gp_left, prev_gp_right;
    bool prev_gp_confirm, prev_gp_cancel, prev_gp_escape;
};

static uint16_t pad_bit(unsigned id)
{
    return (uint16_t)(1u << id);
}

static void open_pad_id(TjeInput *inp, SDL_JoystickID id)
{
    for (int i = 0; i < inp->nslots; ++i)
        if (inp->slots[i].id == id)
            return;
    if (inp->nslots >= MAX_PADS)
        return;
    SDL_Gamepad *gp = SDL_OpenGamepad(id);
    if (!gp)
        return;
    PadSlot *s = &inp->slots[inp->nslots++];
    s->gp = gp;
    s->id = id;
    const char *nm = SDL_GetGamepadName(gp);
    snprintf(s->name, sizeof(s->name), "%s", nm ? nm : "Gamepad");
}

static void close_pad_id(TjeInput *inp, SDL_JoystickID id)
{
    for (int i = 0; i < inp->nslots; ++i) {
        if (inp->slots[i].id == id) {
            if (inp->slots[i].gp)
                SDL_CloseGamepad(inp->slots[i].gp);
            for (int j = i + 1; j < inp->nslots; ++j)
                inp->slots[j - 1] = inp->slots[j];
            inp->nslots--;
            memset(&inp->slots[inp->nslots], 0, sizeof(PadSlot));
            return;
        }
    }
}

TjeInput *tje_input_create(void)
{
    TjeInput *inp = (TjeInput *)calloc(1, sizeof(TjeInput));
    if (!inp)
        return NULL;
    int count = 0;
    SDL_JoystickID *ids = SDL_GetGamepads(&count);
    if (ids) {
        for (int i = 0; i < count; ++i)
            open_pad_id(inp, ids[i]);
        SDL_free(ids);
    }
    return inp;
}

void tje_input_destroy(TjeInput *inp)
{
    if (!inp)
        return;
    for (int i = 0; i < inp->nslots; ++i) {
        if (inp->slots[i].gp)
            SDL_CloseGamepad(inp->slots[i].gp);
    }
    free(inp);
}

void tje_input_handle_event(TjeInput *inp, const SDL_Event *ev, TjeUiEvents *ui)
{
    if (!inp || !ev)
        return;
    switch (ev->type) {
    case SDL_EVENT_QUIT:
        if (ui) ui->quit_request = true;
        break;
    case SDL_EVENT_KEY_DOWN:
        if (ev->key.scancode < SDL_SCANCODE_COUNT)
            inp->key_down[ev->key.scancode] = true;
        if (!ui)
            break;
        if (!ev->key.repeat) {
            ui->key_pressed = true;
            ui->key_scancode = (int)ev->key.scancode;
        }
        if (ev->key.repeat)
            break;
        switch (ev->key.scancode) {
        case SDL_SCANCODE_UP: case SDL_SCANCODE_KP_8: ui->up = true; break;
        case SDL_SCANCODE_DOWN: case SDL_SCANCODE_KP_2: ui->down = true; break;
        case SDL_SCANCODE_LEFT: case SDL_SCANCODE_KP_4: ui->left = true; break;
        case SDL_SCANCODE_RIGHT: case SDL_SCANCODE_KP_6: ui->right = true; break;
        case SDL_SCANCODE_RETURN: case SDL_SCANCODE_KP_ENTER: ui->confirm = true; break;
        case SDL_SCANCODE_SPACE: ui->confirm = true; break;
        case SDL_SCANCODE_ESCAPE: ui->escape = true; ui->cancel = true; break;
        case SDL_SCANCODE_BACKSPACE: ui->backspace = true; break;
        case SDL_SCANCODE_TAB:
            if (ev->key.mod & SDL_KMOD_SHIFT) ui->tab_prev = true;
            else ui->tab_next = true;
            break;
        case SDL_SCANCODE_F1: ui->help_toggle = true; break;
        case SDL_SCANCODE_F3: ui->fps_toggle = true; break;
        case SDL_SCANCODE_F5: ui->quick_save = true; break;
        case SDL_SCANCODE_F9: ui->quick_load = true; break;
        case SDL_SCANCODE_F11: ui->fullscreen_toggle = true; break;
        case SDL_SCANCODE_F12: ui->screenshot = true; break;
        case SDL_SCANCODE_Q:
            if (ev->key.mod & SDL_KMOD_CTRL) ui->quit_request = true;
            break;
        default:
            break;
        }
        break;
    case SDL_EVENT_KEY_UP:
        if (ev->key.scancode < SDL_SCANCODE_COUNT)
            inp->key_down[ev->key.scancode] = false;
        break;
    case SDL_EVENT_TEXT_INPUT:
        if (ui && ev->text.text) {
            size_t cur = strlen(ui->text);
            size_t add = strlen(ev->text.text);
            if (cur + add >= sizeof(ui->text))
                add = sizeof(ui->text) - 1 - cur;
            memcpy(ui->text + cur, ev->text.text, add);
            ui->text[cur + add] = 0;
            ui->text_changed = true;
        }
        break;
    case SDL_EVENT_MOUSE_MOTION:
        if (ui) {
            ui->mouse_moved = true;
            ui->mouse_x = ev->motion.x;
            ui->mouse_y = ev->motion.y;
        }
        break;
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
        if (ui) {
            ui->mouse_x = ev->button.x;
            ui->mouse_y = ev->button.y;
            if (ev->button.button == SDL_BUTTON_LEFT) {
                ui->mouse_down = true;
                ui->mouse_clicked = true;
            } else if (ev->button.button == SDL_BUTTON_RIGHT) {
                ui->mouse_right_clicked = true;
            }
        }
        break;
    case SDL_EVENT_MOUSE_BUTTON_UP:
        if (ui && ev->button.button == SDL_BUTTON_LEFT) {
            ui->mouse_down = false;
            ui->mouse_released = true;
            ui->mouse_x = ev->button.x;
            ui->mouse_y = ev->button.y;
        }
        break;
    case SDL_EVENT_MOUSE_WHEEL:
        if (ui) {
            if (ev->wheel.y > 0) ui->wheel_up = true;
            else if (ev->wheel.y < 0) ui->wheel_down = true;
        }
        break;
    case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
        if (ui) {
            ui->gamepad_button_pressed = true;
            ui->gamepad_button = (int)ev->gbutton.button;
        }
        break;
    case SDL_EVENT_GAMEPAD_ADDED:
        open_pad_id(inp, ev->gdevice.which);
        break;
    case SDL_EVENT_GAMEPAD_REMOVED:
        close_pad_id(inp, ev->gdevice.which);
        break;
    default:
        break;
    }
}

static uint16_t pad_bit_for_action(int action)
{
    switch (action) {
    case TJE_CTRL_UP: return pad_bit(TJE_PAD_UP);
    case TJE_CTRL_DOWN: return pad_bit(TJE_PAD_DOWN);
    case TJE_CTRL_LEFT: return pad_bit(TJE_PAD_LEFT);
    case TJE_CTRL_RIGHT: return pad_bit(TJE_PAD_RIGHT);
    case TJE_CTRL_A: return pad_bit(TJE_PAD_Y);
    case TJE_CTRL_B: return pad_bit(TJE_PAD_B);
    case TJE_CTRL_C: return pad_bit(TJE_PAD_A);
    case TJE_CTRL_START: return pad_bit(TJE_PAD_START);
    default: return 0;
    }
}

static uint16_t read_keyboard_slot(const TjeInput *inp, const TjeConfig *cfg, int player)
{
    uint16_t m = 0;
    if (!cfg || player < 0 || player > 1)
        return 0;
    for (int a = 0; a < TJE_CTRL_COUNT; ++a) {
        int sc = cfg->kb_binding[player][a];
        if (sc < 0 || sc >= SDL_SCANCODE_COUNT)
            continue;
        bool down = inp->key_down[sc];
        /* Keep both Enter keys equivalent for the default Start binding. */
        if (!down && a == TJE_CTRL_START) {
            if (sc == SDL_SCANCODE_RETURN)
                down = inp->key_down[SDL_SCANCODE_KP_ENTER];
            else if (sc == SDL_SCANCODE_KP_ENTER)
                down = inp->key_down[SDL_SCANCODE_RETURN];
        }
        if (down)
            m |= pad_bit_for_action(a);
    }
    return m;
}

static bool pad_button_bound(const TjeConfig *cfg, int button)
{
    if (!cfg)
        return false;
    for (int a = 0; a < TJE_CTRL_COUNT; ++a)
        if (cfg->pad_binding[a] == button)
            return true;
    return false;
}

static uint16_t read_pad_slot(TjeInput *inp, PadSlot *s, const TjeConfig *cfg)
{
    uint16_t m = 0;
    SDL_Gamepad *g = s->gp;
    if (!g)
        return 0;
    if (cfg) {
        for (int a = 0; a < TJE_CTRL_COUNT; ++a) {
            int btn = cfg->pad_binding[a];
            if (btn >= 0 && btn < SDL_GAMEPAD_BUTTON_COUNT &&
                SDL_GetGamepadButton(g, (SDL_GamepadButton)btn))
                m |= pad_bit_for_action(a);
        }
        /* Preserve the default layout's secondary aliases unless those
         * buttons have been rebound to another action. */
        if (cfg->pad_binding[TJE_CTRL_A] == SDL_GAMEPAD_BUTTON_WEST) {
            if (!pad_button_bound(cfg, SDL_GAMEPAD_BUTTON_NORTH) &&
                SDL_GetGamepadButton(g, SDL_GAMEPAD_BUTTON_NORTH))
                m |= pad_bit_for_action(TJE_CTRL_A);
            if (!pad_button_bound(cfg, SDL_GAMEPAD_BUTTON_LEFT_SHOULDER) &&
                SDL_GetGamepadButton(g, SDL_GAMEPAD_BUTTON_LEFT_SHOULDER))
                m |= pad_bit_for_action(TJE_CTRL_A);
        }
        if (cfg->pad_binding[TJE_CTRL_C] == SDL_GAMEPAD_BUTTON_EAST) {
            if (!pad_button_bound(cfg, SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER) &&
                SDL_GetGamepadButton(g, SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER))
                m |= pad_bit_for_action(TJE_CTRL_C);
        }
    }
    /* Left stick movement remains fixed in addition to the bound buttons. */
    Sint16 ax = SDL_GetGamepadAxis(g, SDL_GAMEPAD_AXIS_LEFTX);
    Sint16 ay = SDL_GetGamepadAxis(g, SDL_GAMEPAD_AXIS_LEFTY);
    if (ay < -16000) m |= pad_bit(TJE_PAD_UP);
    if (ay > 16000) m |= pad_bit(TJE_PAD_DOWN);
    if (ax < -16000) m |= pad_bit(TJE_PAD_LEFT);
    if (ax > 16000) m |= pad_bit(TJE_PAD_RIGHT);
    return m;
}

void tje_input_poll(TjeInput *inp, const struct TjeConfig *cfg_raw, TjeUiEvents *ui)
{
    if (!inp)
        return;
    const TjeConfig *cfg = cfg_raw;
    uint16_t p1 = read_keyboard_slot(inp, cfg, 0);
    uint16_t p2 = read_keyboard_slot(inp, cfg, 1);

    if (inp->nslots > 0)
        p1 |= read_pad_slot(inp, &inp->slots[0], cfg);
    if (inp->nslots > 1)
        p2 |= read_pad_slot(inp, &inp->slots[1], cfg);

    inp->pad_mask[0] = p1;
    inp->pad_mask[1] = p2;

    if (ui && inp->nslots > 0) {
        SDL_Gamepad *g = inp->slots[0].gp;
        if (g) {
            Sint16 ax = SDL_GetGamepadAxis(g, SDL_GAMEPAD_AXIS_LEFTX);
            Sint16 ay = SDL_GetGamepadAxis(g, SDL_GAMEPAD_AXIS_LEFTY);
            bool up = SDL_GetGamepadButton(g, SDL_GAMEPAD_BUTTON_DPAD_UP) || ay < -16000;
            bool down = SDL_GetGamepadButton(g, SDL_GAMEPAD_BUTTON_DPAD_DOWN) || ay > 16000;
            bool left = SDL_GetGamepadButton(g, SDL_GAMEPAD_BUTTON_DPAD_LEFT) || ax < -16000;
            bool right = SDL_GetGamepadButton(g, SDL_GAMEPAD_BUTTON_DPAD_RIGHT) || ax > 16000;
            bool confirm = SDL_GetGamepadButton(g, SDL_GAMEPAD_BUTTON_SOUTH) ||
                           SDL_GetGamepadButton(g, SDL_GAMEPAD_BUTTON_START);
            bool cancel = SDL_GetGamepadButton(g, SDL_GAMEPAD_BUTTON_EAST);
            bool escape = SDL_GetGamepadButton(g, SDL_GAMEPAD_BUTTON_BACK) ||
                          SDL_GetGamepadButton(g, SDL_GAMEPAD_BUTTON_GUIDE);
            if (up && !inp->prev_gp_up) ui->up = true;
            if (down && !inp->prev_gp_down) ui->down = true;
            if (left && !inp->prev_gp_left) ui->left = true;
            if (right && !inp->prev_gp_right) ui->right = true;
            if (confirm && !inp->prev_gp_confirm) ui->confirm = true;
            if (cancel && !inp->prev_gp_cancel) ui->cancel = true;
            if (escape && !inp->prev_gp_escape) ui->escape = true;
            inp->prev_gp_up = up;
            inp->prev_gp_down = down;
            inp->prev_gp_left = left;
            inp->prev_gp_right = right;
            inp->prev_gp_confirm = confirm;
            inp->prev_gp_cancel = cancel;
            inp->prev_gp_escape = escape;
        }
    }
}

uint16_t tje_input_pad(const TjeInput *inp, int port)
{
    if (!inp || port < 0 || port > 1)
        return 0;
    return inp->pad_mask[port];
}

int tje_input_controller_count(const TjeInput *inp)
{
    return inp ? inp->nslots : 0;
}

const char *tje_input_controller_name(const TjeInput *inp, int index)
{
    if (!inp || index < 0 || index >= inp->nslots)
        return NULL;
    return inp->slots[index].name;
}
