#ifndef TJE_CONFIG_H
#define TJE_CONFIG_H

#include <stdbool.h>
#include "render.h"

/* Remappable gameplay actions (keyboard player 1/2 + shared gamepad layout). */
enum {
    TJE_CTRL_UP = 0,
    TJE_CTRL_DOWN,
    TJE_CTRL_LEFT,
    TJE_CTRL_RIGHT,
    TJE_CTRL_A,
    TJE_CTRL_B,
    TJE_CTRL_C,
    TJE_CTRL_START,
    TJE_CTRL_COUNT
};

typedef struct TjeConfig {
    char rom_path[1024];
    int scale_mode;
    bool widescreen;
    bool side_by_side_split;
    bool integer_scale;
    bool vsync;
    bool fullscreen;
    float volume;
    bool show_fps;
    int netplay_mode; /* 0 offline, 1 host, 2 join */
    bool netplay_split_screen; /* netplay: true = normal two-player screen, false = per-player single view */
    char netplay_ip[64];
    int netplay_port;
    char browse_dir[1024];
    int kb_binding[2][TJE_CTRL_COUNT]; /* SDL_Scancode per action */
    int pad_binding[TJE_CTRL_COUNT];   /* SDL_GamepadButton per action */
} TjeConfig;

void tje_config_defaults(TjeConfig *cfg);
void tje_config_reset_bindings(TjeConfig *cfg);
void tje_config_load(TjeConfig *cfg, const char *path);
bool tje_config_save(const TjeConfig *cfg, const char *path);

#endif
