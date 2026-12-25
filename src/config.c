#include "config.h"

#include <SDL3/SDL.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void tje_config_reset_bindings(TjeConfig *cfg)
{
    if (!cfg)
        return;
    /* Player 1 keyboard: WASD + C/V/B + Enter. */
    cfg->kb_binding[0][TJE_CTRL_UP] = SDL_SCANCODE_W;
    cfg->kb_binding[0][TJE_CTRL_DOWN] = SDL_SCANCODE_S;
    cfg->kb_binding[0][TJE_CTRL_LEFT] = SDL_SCANCODE_A;
    cfg->kb_binding[0][TJE_CTRL_RIGHT] = SDL_SCANCODE_D;
    cfg->kb_binding[0][TJE_CTRL_A] = SDL_SCANCODE_C;
    cfg->kb_binding[0][TJE_CTRL_B] = SDL_SCANCODE_V;
    cfg->kb_binding[0][TJE_CTRL_C] = SDL_SCANCODE_B;
    cfg->kb_binding[0][TJE_CTRL_START] = SDL_SCANCODE_RETURN;

    /* Player 2 keyboard: IJKL + ./ + Right Shift, Left Shift for Start. */
    cfg->kb_binding[1][TJE_CTRL_UP] = SDL_SCANCODE_I;
    cfg->kb_binding[1][TJE_CTRL_DOWN] = SDL_SCANCODE_K;
    cfg->kb_binding[1][TJE_CTRL_LEFT] = SDL_SCANCODE_J;
    cfg->kb_binding[1][TJE_CTRL_RIGHT] = SDL_SCANCODE_L;
    cfg->kb_binding[1][TJE_CTRL_A] = SDL_SCANCODE_PERIOD;
    cfg->kb_binding[1][TJE_CTRL_B] = SDL_SCANCODE_SLASH;
    cfg->kb_binding[1][TJE_CTRL_C] = SDL_SCANCODE_RSHIFT;
    cfg->kb_binding[1][TJE_CTRL_START] = SDL_SCANCODE_LSHIFT;

    /* Gamepad (both controllers): D-pad + Genesis A/B/C left-to-right.
     * On Xbox-style pads: X (West) = A, A (South) = B, B (East) = C. */
    cfg->pad_binding[TJE_CTRL_UP] = SDL_GAMEPAD_BUTTON_DPAD_UP;
    cfg->pad_binding[TJE_CTRL_DOWN] = SDL_GAMEPAD_BUTTON_DPAD_DOWN;
    cfg->pad_binding[TJE_CTRL_LEFT] = SDL_GAMEPAD_BUTTON_DPAD_LEFT;
    cfg->pad_binding[TJE_CTRL_RIGHT] = SDL_GAMEPAD_BUTTON_DPAD_RIGHT;
    cfg->pad_binding[TJE_CTRL_A] = SDL_GAMEPAD_BUTTON_WEST;
    cfg->pad_binding[TJE_CTRL_B] = SDL_GAMEPAD_BUTTON_SOUTH;
    cfg->pad_binding[TJE_CTRL_C] = SDL_GAMEPAD_BUTTON_EAST;
    cfg->pad_binding[TJE_CTRL_START] = SDL_GAMEPAD_BUTTON_START;
}

void tje_config_defaults(TjeConfig *cfg)
{
    memset(cfg, 0, sizeof(*cfg));
    cfg->scale_mode = TJE_SCALE_NEAREST;
    cfg->widescreen = true;
    cfg->side_by_side_split = false;
    cfg->integer_scale = false;
    cfg->vsync = true;
    cfg->fullscreen = false;
    cfg->volume = 0.8f;
    cfg->show_fps = false;
    cfg->netplay_mode = 0;
    cfg->netplay_split_screen = false;
    snprintf(cfg->netplay_ip, sizeof(cfg->netplay_ip), "127.0.0.1");
    cfg->netplay_port = 7777;
    tje_config_reset_bindings(cfg);
}

static const char *const k_action_keys[TJE_CTRL_COUNT] = {
    "up", "down", "left", "right", "a", "b", "c", "start"
};

static char *trim(char *s)
{
    while (*s == ' ' || *s == '\t' || *s == '\r' || *s == '\n') s++;
    char *end = s + strlen(s);
    while (end > s && (end[-1] == ' ' || end[-1] == '\t' || end[-1] == '\r' || end[-1] == '\n'))
        *--end = 0;
    return s;
}

void tje_config_load(TjeConfig *cfg, const char *path)
{
    tje_config_defaults(cfg);
    FILE *f = fopen(path, "rb");
    if (!f)
        return;
    int config_version = 0;
    char line[1400];
    while (fgets(line, sizeof(line), f)) {
        char *s = trim(line);
        if (!*s || *s == '#' || *s == ';')
            continue;
        char *eq = strchr(s, '=');
        if (!eq)
            continue;
        *eq = 0;
        char *key = trim(s);
        char *val = trim(eq + 1);
        if (!strcmp(key, "config_version")) {
            config_version = atoi(val);
        }
        else if (!strcmp(key, "rom_path")) snprintf(cfg->rom_path, sizeof(cfg->rom_path), "%s", val);
        else if (!strcmp(key, "browse_dir")) snprintf(cfg->browse_dir, sizeof(cfg->browse_dir), "%s", val);
        else if (!strcmp(key, "scale_mode")) {
            int v = atoi(val);
            if (v >= 0 && v < TJE_SCALE_COUNT) cfg->scale_mode = v;
        }
        else if (!strcmp(key, "widescreen")) cfg->widescreen = atoi(val) != 0;
        else if (!strcmp(key, "side_by_side_split")) cfg->side_by_side_split = atoi(val) != 0;
        else if (!strcmp(key, "integer_scale")) cfg->integer_scale = atoi(val) != 0;
        else if (!strcmp(key, "vsync")) cfg->vsync = atoi(val) != 0;
        else if (!strcmp(key, "fullscreen")) cfg->fullscreen = atoi(val) != 0;
        else if (!strcmp(key, "volume")) {
            float v = (float)atof(val);
            if (v < 0.0f) v = 0.0f;
            if (v > 1.0f) v = 1.0f;
            cfg->volume = v;
        }
        else if (!strcmp(key, "show_fps")) cfg->show_fps = atoi(val) != 0;
        else if (!strcmp(key, "netplay_mode")) {
            int v = atoi(val);
            if (v >= 0 && v <= 2) cfg->netplay_mode = v;
        }
        else if (!strcmp(key, "netplay_split_screen")) cfg->netplay_split_screen = atoi(val) != 0;
        else if (!strcmp(key, "netplay_ip")) snprintf(cfg->netplay_ip, sizeof(cfg->netplay_ip), "%s", val);
        else if (!strcmp(key, "netplay_port")) {
            int v = atoi(val);
            if (v > 0 && v < 65536) cfg->netplay_port = v;
        }
        else {
            bool matched = false;
            for (int a = 0; a < TJE_CTRL_COUNT && !matched; ++a) {
                for (int p = 0; p < 2 && !matched; ++p) {
                    char name[40];
                    snprintf(name, sizeof(name), "kb_p%d_%s", p + 1, k_action_keys[a]);
                    if (!strcmp(key, name)) {
                        int v = atoi(val);
                        if (v >= 0 && v < SDL_SCANCODE_COUNT)
                            cfg->kb_binding[p][a] = v;
                        matched = true;
                    }
                }
                char name[40];
                snprintf(name, sizeof(name), "pad_%s", k_action_keys[a]);
                if (!matched && !strcmp(key, name)) {
                    int v = atoi(val);
                    if (v >= 0 && v < SDL_GAMEPAD_BUTTON_COUNT)
                        cfg->pad_binding[a] = v;
                    matched = true;
                }
            }
        }
    }
    fclose(f);
    /* Configs written before config_version existed contain the old face-button
     * defaults (South=A, East=B, West=C). Migrate untouched layouts to the
     * Genesis left-to-right mapping while preserving custom bindings. */
    if (config_version < 2 &&
        cfg->pad_binding[TJE_CTRL_UP] == SDL_GAMEPAD_BUTTON_DPAD_UP &&
        cfg->pad_binding[TJE_CTRL_DOWN] == SDL_GAMEPAD_BUTTON_DPAD_DOWN &&
        cfg->pad_binding[TJE_CTRL_LEFT] == SDL_GAMEPAD_BUTTON_DPAD_LEFT &&
        cfg->pad_binding[TJE_CTRL_RIGHT] == SDL_GAMEPAD_BUTTON_DPAD_RIGHT &&
        cfg->pad_binding[TJE_CTRL_A] == SDL_GAMEPAD_BUTTON_SOUTH &&
        cfg->pad_binding[TJE_CTRL_B] == SDL_GAMEPAD_BUTTON_EAST &&
        cfg->pad_binding[TJE_CTRL_C] == SDL_GAMEPAD_BUTTON_WEST &&
        cfg->pad_binding[TJE_CTRL_START] == SDL_GAMEPAD_BUTTON_START) {
        cfg->pad_binding[TJE_CTRL_A] = SDL_GAMEPAD_BUTTON_WEST;
        cfg->pad_binding[TJE_CTRL_B] = SDL_GAMEPAD_BUTTON_SOUTH;
        cfg->pad_binding[TJE_CTRL_C] = SDL_GAMEPAD_BUTTON_EAST;
    }
    /* Version 3 moves player 2 off WASD so both players can use the keyboard.
     * Migrate each player's untouched legacy keyboard layout independently. */
    if (config_version < 3) {
        if (cfg->kb_binding[0][TJE_CTRL_UP] == SDL_SCANCODE_UP &&
            cfg->kb_binding[0][TJE_CTRL_DOWN] == SDL_SCANCODE_DOWN &&
            cfg->kb_binding[0][TJE_CTRL_LEFT] == SDL_SCANCODE_LEFT &&
            cfg->kb_binding[0][TJE_CTRL_RIGHT] == SDL_SCANCODE_RIGHT &&
            cfg->kb_binding[0][TJE_CTRL_A] == SDL_SCANCODE_Z &&
            cfg->kb_binding[0][TJE_CTRL_B] == SDL_SCANCODE_X &&
            cfg->kb_binding[0][TJE_CTRL_C] == SDL_SCANCODE_C &&
            cfg->kb_binding[0][TJE_CTRL_START] == SDL_SCANCODE_RETURN) {
            cfg->kb_binding[0][TJE_CTRL_UP] = SDL_SCANCODE_W;
            cfg->kb_binding[0][TJE_CTRL_DOWN] = SDL_SCANCODE_S;
            cfg->kb_binding[0][TJE_CTRL_LEFT] = SDL_SCANCODE_A;
            cfg->kb_binding[0][TJE_CTRL_RIGHT] = SDL_SCANCODE_D;
            cfg->kb_binding[0][TJE_CTRL_A] = SDL_SCANCODE_C;
            cfg->kb_binding[0][TJE_CTRL_B] = SDL_SCANCODE_V;
            cfg->kb_binding[0][TJE_CTRL_C] = SDL_SCANCODE_B;
        }
        if (cfg->kb_binding[1][TJE_CTRL_UP] == SDL_SCANCODE_W &&
            cfg->kb_binding[1][TJE_CTRL_DOWN] == SDL_SCANCODE_S &&
            cfg->kb_binding[1][TJE_CTRL_LEFT] == SDL_SCANCODE_A &&
            cfg->kb_binding[1][TJE_CTRL_RIGHT] == SDL_SCANCODE_D &&
            cfg->kb_binding[1][TJE_CTRL_A] == SDL_SCANCODE_R &&
            cfg->kb_binding[1][TJE_CTRL_B] == SDL_SCANCODE_F &&
            cfg->kb_binding[1][TJE_CTRL_C] == SDL_SCANCODE_V &&
            cfg->kb_binding[1][TJE_CTRL_START] == SDL_SCANCODE_LSHIFT) {
            cfg->kb_binding[1][TJE_CTRL_UP] = SDL_SCANCODE_I;
            cfg->kb_binding[1][TJE_CTRL_DOWN] = SDL_SCANCODE_K;
            cfg->kb_binding[1][TJE_CTRL_LEFT] = SDL_SCANCODE_J;
            cfg->kb_binding[1][TJE_CTRL_RIGHT] = SDL_SCANCODE_L;
            cfg->kb_binding[1][TJE_CTRL_A] = SDL_SCANCODE_PERIOD;
            cfg->kb_binding[1][TJE_CTRL_B] = SDL_SCANCODE_SLASH;
            cfg->kb_binding[1][TJE_CTRL_C] = SDL_SCANCODE_RSHIFT;
        }
    }
}

bool tje_config_save(const TjeConfig *cfg, const char *path)
{
    char tmp[1200];
    snprintf(tmp, sizeof(tmp), "%s.tmp", path);
    FILE *f = fopen(tmp, "wb");
    if (!f)
        return false;
    fprintf(f, "# ToeJam & Earl Recompiled configuration\n");
    fprintf(f, "config_version=4\n");
    fprintf(f, "rom_path=%s\n", cfg->rom_path);
    fprintf(f, "browse_dir=%s\n", cfg->browse_dir);
    fprintf(f, "scale_mode=%d\n", cfg->scale_mode);
    fprintf(f, "widescreen=%d\n", cfg->widescreen ? 1 : 0);
    fprintf(f, "side_by_side_split=%d\n", cfg->side_by_side_split ? 1 : 0);
    fprintf(f, "integer_scale=%d\n", cfg->integer_scale ? 1 : 0);
    fprintf(f, "vsync=%d\n", cfg->vsync ? 1 : 0);
    fprintf(f, "fullscreen=%d\n", cfg->fullscreen ? 1 : 0);
    fprintf(f, "volume=%.3f\n", (double)cfg->volume);
    fprintf(f, "show_fps=%d\n", cfg->show_fps ? 1 : 0);
    fprintf(f, "netplay_mode=%d\n", cfg->netplay_mode);
    fprintf(f, "netplay_split_screen=%d\n", cfg->netplay_split_screen ? 1 : 0);
    fprintf(f, "netplay_ip=%s\n", cfg->netplay_ip);
    fprintf(f, "netplay_port=%d\n", cfg->netplay_port);
    for (int a = 0; a < TJE_CTRL_COUNT; ++a) {
        for (int p = 0; p < 2; ++p)
            fprintf(f, "kb_p%d_%s=%d\n", p + 1, k_action_keys[a],
                    cfg->kb_binding[p][a]);
        fprintf(f, "pad_%s=%d\n", k_action_keys[a], cfg->pad_binding[a]);
    }
    fclose(f);
    remove(path);
    return rename(tmp, path) == 0;
}
