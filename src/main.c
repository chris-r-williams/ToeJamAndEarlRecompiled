#include <SDL3/SDL.h>

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#ifndef _WIN32
#include <strings.h>
#else
#define strcasecmp _stricmp
#define strtok_r strtok_s
#endif

#include "config.h"
#include "input.h"
#include "netplay.h"
#include "render.h"
#include "rom.h"
#include "tje_core.h"
#include "ui.h"
#include "generated/tje_decomp_data.h"
#include "tje_icon_data.h"

#define APP_ORG "TJE"
#define APP_NAME "ToejamAndEarlRecompiled"

typedef enum {
    ST_LAUNCHER = 0,
    ST_LOBBY,
    ST_GAME
} AppState;

typedef struct {
    int start;
    int end;
    uint16_t mask;
} ScriptEntry;

typedef struct {
    SDL_Window *win;
    SDL_Renderer *ren;
    SDL_Mutex *render_mutex;

    TjeConfig cfg;
    TjeInput *input;
    TjeLauncher *launcher;
    TjeOverlay *overlay;
    TjeNetplay *net;
    TjeCore *core;
    TjeRenderer *renderer;

    char pref_path[1024];
    char config_path[1100];
    char system_dir[1024];
    char save_dir[1024];
    char screenshot_dir[1024];

    TjeRomInfo rom;
    TjeAssetPack assets;

    AppState state;
    bool want_launch;
    bool fullscreen_applied;
    bool netplay_active;
    bool netplay_esc_armed;
    bool netplay_lost_notified;
    bool quit;

    double now;
    double last_time;
    double next_frame_time;

    uint16_t *last_frame;
    int last_w, last_h;
    bool have_frame;

    char osd[160];
    double osd_until;
    uint32_t screenshot_count;

    /* CLI test hooks */
    int test_frames;
    bool test_mode;
    char test_screenshot[1024];
    char test_raw_screenshot[1024];
    char launcher_shot[1024];
    bool auto_launch;
    ScriptEntry script[256];
    int nscript;
    bool script_p1;
    bool cli_override;
} App;

static void app_save_config(App *app)
{
    if (app->test_mode || app->launcher_shot[0] || app->cli_override)
        return;
    tje_config_save(&app->cfg, app->config_path);
}

static uint16_t pad_bit(unsigned id) { return (uint16_t)(1u << id); }

static uint16_t script_mask_for_frame(const App *app, int frame)
{
    if (!app->script_p1)
        return 0;
    uint16_t m = 0;
    for (int i = 0; i < app->nscript; ++i) {
        if (frame >= app->script[i].start && frame <= app->script[i].end)
            m |= app->script[i].mask;
    }
    return m;
}

static bool parse_script(App *app, const char *s)
{
    const char *p = s;
    while (p && *p && app->nscript < 256) {
        int a = 0, b = 0;
        char btns[128];
        btns[0] = 0;
        if (sscanf(p, "%d-%d:%127[^,]", &a, &b, btns) < 2)
            break;
        uint16_t m = 0;
        char tmp[128];
        snprintf(tmp, sizeof(tmp), "%s", btns);
        char *save = NULL;
        for (char *tok = strtok_r(tmp, "+", &save); tok; tok = strtok_r(NULL, "+", &save)) {
            while (*tok == ' ') tok++;
            if (!strcmp(tok, "start")) m |= pad_bit(TJE_PAD_START);
            else if (!strcmp(tok, "a")) m |= pad_bit(TJE_PAD_Y);
            else if (!strcmp(tok, "b")) m |= pad_bit(TJE_PAD_B);
            else if (!strcmp(tok, "c")) m |= pad_bit(TJE_PAD_A);
            else if (!strcmp(tok, "up")) m |= pad_bit(TJE_PAD_UP);
            else if (!strcmp(tok, "down")) m |= pad_bit(TJE_PAD_DOWN);
            else if (!strcmp(tok, "left")) m |= pad_bit(TJE_PAD_LEFT);
            else if (!strcmp(tok, "right")) m |= pad_bit(TJE_PAD_RIGHT);
        }
        app->script[app->nscript].start = a;
        app->script[app->nscript].end = b;
        app->script[app->nscript].mask = m;
        app->nscript++;
        p = strchr(p, ',');
        if (!p) break;
        p++;
    }
    app->script_p1 = app->nscript > 0;
    return app->nscript > 0;
}

static void show_osd(App *app, const char *msg, double seconds)
{
    snprintf(app->osd, sizeof(app->osd), "%s", msg ? msg : "");
    app->osd_until = app->now + seconds;
}

static void set_fullscreen(App *app, bool full)
{
    if (app->fullscreen_applied == full)
        return;
    SDL_SetWindowFullscreen(app->win, full);
    app->fullscreen_applied = full;
}

static void apply_vsync(App *app)
{
    if (app->ren)
        SDL_SetRenderVSync(app->ren, app->cfg.vsync ? 1 : 0);
}

static double perf_now(void)
{
    static uint64_t freq = 0;
    if (!freq)
        freq = SDL_GetPerformanceFrequency();
    return (double)SDL_GetPerformanceCounter() / (double)freq;
}

static bool rom_select_and_prepare(App *app, const char *path, char *err, size_t errlen)
{
    TjeRomInfo info;
    if (!tje_rom_identify(path, &info)) {
        if (err && errlen) snprintf(err, errlen, "%s", info.err[0] ? info.err : "Invalid ROM");
        if (app->launcher)
            tje_launcher_set_rom_result(app->launcher, &info, NULL, info.err);
        return false;
    }
    TjeAssetPack pack;
    if (!tje_assets_prepare(path, &info, app->pref_path, &pack, NULL, NULL, err, errlen)) {
        if (app->launcher)
            tje_launcher_set_rom_result(app->launcher, &info, NULL, err);
        return false;
    }
    app->rom = info;
    app->assets = pack;
    if (app->launcher)
        tje_launcher_set_rom_result(app->launcher, &app->rom, &app->assets, NULL);
    return true;
}

static void capture_core_frame(App *app);

static void stop_game(App *app)
{
    if (app->net) {
        tje_net_close(app->net);
        tje_net_destroy(app->net);
        app->net = NULL;
    }
    if (app->core) {
        tje_core_destroy(app->core);
        app->core = NULL;
    }
    app->netplay_active = false;
    app->netplay_esc_armed = false;
    app->netplay_lost_notified = false;
    app->have_frame = false;
    if (app->overlay)
        tje_overlay_set_open(app->overlay, false);
}

static bool start_game_core(App *app, char *err, size_t errlen)
{
    stop_game(app);
    if (!tje_rom_identify(app->cfg.rom_path, &app->rom)) {
        snprintf(err, errlen, "%s", app->rom.err);
        return false;
    }
    if (!rom_select_and_prepare(app, app->cfg.rom_path, err, errlen))
        return false;
    app->core = tje_core_create(NULL, app->system_dir, app->save_dir, err, errlen);
    if (!app->core)
        return false;
    if (!tje_core_load_rom(app->core, app->rom.path, app->rom.level_maps_addr,
                           app->rom.overlay_maps_addr, err, errlen)) {
        tje_core_destroy(app->core);
        app->core = NULL;
        return false;
    }
    tje_core_set_volume(app->core, app->cfg.volume);
    tje_core_set_widescreen(app->core, false);
    tje_core_set_display_netplay_view(app->core, false, 0);
    app->have_frame = false;
    app->last_w = app->last_h = 0;
    return true;
}

static bool is_in_gameplay(const TjeCore *core)
{
    if (tje_core_scene_widescreen(core))
        return true;
    size_t ramsz = 0;
    const uint8_t *ram = tje_core_ram(core, &ramsz);
    if (!ram)
        return false;
    uint32_t vb = tje_ram_read32(ram, (uint16_t)TJE_RAM_GVBLANKFUNC);
    if (vb != 0)
        return tje_core_elevator_ride(core);
    int l1 = (int)(int8_t)tje_ram_read8(ram, (uint16_t)TJE_RAM_GPLAYER1MAPLEVEL);
    int l2 = (int)(int8_t)tje_ram_read8(ram, (uint16_t)TJE_RAM_GPLAYER2MAPLEVEL);
    if (!((l1 >= 1 && l1 <= 26) || (l2 >= 1 && l2 <= 26)))
        return false;
    /* Present/inventory panels are 320-pixel overlays on the playfield; keep
     * widescreen active so terrain fills the margins behind them. */
    /* Full-screen map overlay uses a 320px window plane. */
    if (tje_core_window_fullscreen(core))
        return false;
    return true;
}

static void capture_core_frame(App *app)
{
    const TjeFrameInfo *fi = tje_core_frame(app->core);
    if (!fi->valid || !fi->pixels)
        return;
    size_t need = (size_t)fi->width * (size_t)fi->height;
    uint16_t *nf = (uint16_t *)realloc(app->last_frame, need * sizeof(uint16_t));
    if (!nf)
        return;
    app->last_frame = nf;
    for (int y = 0; y < fi->height; ++y)
        memcpy(app->last_frame + (size_t)y * fi->width, fi->pixels + (size_t)y * fi->pitch,
               (size_t)fi->width * sizeof(uint16_t));
    app->last_w = fi->width;
    app->last_h = fi->height;
    app->have_frame = true;
}

static void netplay_run_core_frame(App *app, uint16_t host_pad, uint16_t join_pad, bool replay)
{
    if (!app || !app->core)
        return;
    tje_core_set_display_widescreen(app->core, app->cfg.widescreen);
    tje_core_set_display_side_by_side(app->core, app->cfg.side_by_side_split);
    tje_core_set_display_netplay_view(app->core,
        app->netplay_active && app->net && !app->cfg.netplay_split_screen,
        (app->net && tje_net_mode(app->net) == TJE_NET_JOIN) ? 1 : 0);
    tje_core_set_widescreen(app->core, app->cfg.widescreen && is_in_gameplay(app->core));
    tje_core_set_pad(app->core, 0, host_pad);
    tje_core_set_pad(app->core, 1, join_pad);
    if (replay)
        tje_core_run_frame_replay(app->core);
    else
        tje_core_run_frame(app->core);
}

static bool netplay_replay_range(App *app, uint32_t from, uint32_t to_exclusive)
{
    char err[256] = "";
    if (!tje_core_snapshot_load(app->core, from % TJE_CORE_SNAPSHOT_SLOTS, from,
                                err, sizeof(err))) {
        fprintf(stderr, "netplay rollback load failed (frame %u): %s\n", from,
                err[0] ? err : "unknown error");
        tje_net_abort(app->net, "Rollback snapshot load failed");
        return false;
    }
    tje_core_reset_audio(app->core);
    for (uint32_t g = from; g < to_exclusive; ++g) {
        uint16_t h = 0, j = 0;
        tje_net_frame_inputs(app->net, g, &h, &j);
        netplay_run_core_frame(app, h, j, true);
        uint32_t next = g + 1u;
        if (!tje_core_snapshot_save(app->core, next % TJE_CORE_SNAPSHOT_SLOTS, next,
                                    err, sizeof(err))) {
            fprintf(stderr, "netplay rollback save failed (frame %u): %s\n", next,
                    err[0] ? err : "unknown error");
            tje_net_abort(app->net, "Rollback snapshot save failed");
            return false;
        }
    }
    return true;
}

static bool netplay_apply_rollback(App *app)
{
    if (!app || !app->net)
        return false;
    uint32_t rb = 0;
    if (!tje_net_take_rollback(app->net, &rb))
        return true;
    uint32_t cur = tje_net_current_frame(app->net);
    if (cur < rb || cur - rb >= TJE_CORE_SNAPSHOT_SLOTS) {
        tje_net_abort(app->net, "Rollback history exceeded");
        return false;
    }
    return netplay_replay_range(app, rb, cur);
}

static bool netplay_advance_frame(App *app, uint16_t local_pad)
{
    if (!app || !app->net || !app->core)
        return false;
    if (!tje_net_begin_frame(app->net, local_pad))
        return false;
    if (!netplay_apply_rollback(app))
        return false;
    uint32_t cur = tje_net_current_frame(app->net);
    uint16_t h = 0, j = 0;
    tje_net_frame_inputs(app->net, cur, &h, &j);
    netplay_run_core_frame(app, h, j, false);
    uint32_t next = cur + 1u;
    char err[256] = "";
    if (!tje_core_snapshot_save(app->core, next % TJE_CORE_SNAPSHOT_SLOTS, next,
                                err, sizeof(err))) {
        fprintf(stderr, "netplay snapshot save failed (frame %u): %s\n", next,
                err[0] ? err : "unknown error");
        tje_net_abort(app->net, "Rollback snapshot save failed");
        return false;
    }
    tje_net_end_frame(app->net);
    return true;
}

static void render_game_frame(App *app)
{
    int pw = 1280, ph = 720;
    SDL_GetWindowSizeInPixels(app->win, &pw, &ph);
    SDL_SetRenderScale(app->ren, 1.0f, 1.0f);
    if (app->have_frame) {
        tje_renderer_draw(app->renderer, app->last_frame, app->last_w, app->last_h,
                          pw, ph, (TjeScaleMode)app->cfg.scale_mode, app->cfg.integer_scale);
    } else {
        SDL_SetRenderDrawColor(app->ren, 0, 0, 0, 255);
        SDL_RenderClear(app->ren);
    }
}

static void save_screenshot_now(App *app, bool renderer_shot)
{
    SDL_CreateDirectory(app->screenshot_dir);
    char fn[1200];
    if (renderer_shot && app->test_screenshot[0]) {
        snprintf(fn, sizeof(fn), "%s", app->test_screenshot);
    } else {
        app->screenshot_count++;
        snprintf(fn, sizeof(fn), "%stje_shot_%u.bmp", app->screenshot_dir,
                 (unsigned)(app->screenshot_count + (unsigned)SDL_GetTicks()));
    }
    bool ok = tje_renderer_save_screenshot(app->renderer, fn);
    if (ok)
        show_osd(app, "Screenshot saved", 2.5);
    else
        show_osd(app, "Screenshot failed", 2.5);
}

static bool app_quicksave_path(App *app, char *buf, size_t len)
{
    if (!buf || !len || !app->save_dir[0])
        return false;
    int n = snprintf(buf, len, "%squicksave.state", app->save_dir);
    return n > 0 && (size_t)n < len;
}

static bool app_save_state(App *app)
{
    if (!app->core || !tje_core_is_loaded(app->core)) {
        show_osd(app, "No game loaded", 2.0);
        return false;
    }
    if (app->netplay_active) {
        show_osd(app, "Save states are unavailable in netplay", 2.4);
        return false;
    }
    char path[1200], err[256] = "";
    if (!app_quicksave_path(app, path, sizeof(path))) {
        show_osd(app, "Save failed: invalid save directory", 2.5);
        return false;
    }
    if (!tje_core_save_state(app->core, path, err, sizeof(err))) {
        char msg[220];
        snprintf(msg, sizeof(msg), "Save failed: %s", err[0] ? err : "unknown error");
        show_osd(app, msg, 3.0);
        return false;
    }
    show_osd(app, "State saved", 1.8);
    return true;
}

static bool app_load_state(App *app)
{
    if (!app->core || !tje_core_is_loaded(app->core)) {
        show_osd(app, "No game loaded", 2.0);
        return false;
    }
    if (app->netplay_active) {
        show_osd(app, "Loading states is unavailable in netplay", 2.4);
        return false;
    }
    char path[1200], err[256] = "";
    if (!app_quicksave_path(app, path, sizeof(path))) {
        show_osd(app, "Load failed: invalid save directory", 2.5);
        return false;
    }
    if (!tje_core_load_state(app->core, path, err, sizeof(err))) {
        char msg[220];
        snprintf(msg, sizeof(msg), "Load failed: %s", err[0] ? err : "unknown error");
        show_osd(app, msg, 3.0);
        return false;
    }
    capture_core_frame(app);
    show_osd(app, "State loaded", 1.8);
    return true;
}

static void draw_osd(App *app, int pw, int ph)
{
    if (app->now >= app->osd_until || !app->osd[0])
        return;
    SDL_SetRenderScale(app->ren, (float)pw / 1280.0f, (float)ph / 720.0f);
    float w = tje_ui_text_width(app->osd, 1.6f) + 28;
    tje_ui_rect(app->ren, 24, 24, w, 32, (SDL_Color){ 8, 6, 24, 210 });
    tje_ui_rect(app->ren, 24, 24, 4, 32, (SDL_Color){ 255, 96, 178, 255 });
    tje_ui_text(app->ren, 40, 32, app->osd, 1.6f, (SDL_Color){ 255, 232, 140, 255 }, true);
}

static void clear_events(TjeUiEvents *ev)
{
    memset(ev, 0, sizeof(*ev));
}

static void poll_events(App *app, TjeUiEvents *ev, TjeInput *inp)
{
    SDL_Event e;
    while (SDL_PollEvent(&e)) {
        tje_input_handle_event(inp, &e, ev);
    }
}

static void goto_launcher(App *app)
{
    stop_game(app);
    app->state = ST_LAUNCHER;
    app->want_launch = false;
    app_save_config(app);
}

static bool lobby_start(App *app, char *err, size_t errlen)
{
    if (!start_game_core(app, err, errlen))
        return false;
    app->net = tje_net_create();
    if (!app->net) {
        snprintf(err, errlen, "Out of memory creating netplay state");
        stop_game(app);
        return false;
    }
    if (!tje_net_open(app->net, app->cfg.netplay_mode, app->cfg.netplay_ip,
                      app->cfg.netplay_port, app->rom.sha1,
                      app->cfg.widescreen ? 1 : 0,
                      app->cfg.side_by_side_split ? 1 : 0,
                      app->cfg.netplay_split_screen ? 1 : 0, err, errlen)) {
        tje_net_destroy(app->net);
        app->net = NULL;
        stop_game(app);
        return false;
    }
    app->state = ST_LOBBY;
    return true;
}

static void begin_play_state(App *app)
{
    app->state = ST_GAME;
    app->netplay_active = (app->net && tje_net_mode(app->net) != TJE_NET_OFFLINE);
    app->next_frame_time = perf_now();
    app->have_frame = false;
    app->last_w = app->last_h = 0;
    if (app->netplay_active) {
        int host_wide = tje_net_session_widescreen(app->net);
        int host_side = tje_net_session_side_by_side(app->net);
        int host_split = tje_net_session_netplay_split(app->net);
        bool changed = false;
        if (host_wide >= 0 && app->cfg.widescreen != (host_wide != 0)) {
            app->cfg.widescreen = host_wide != 0;
            changed = true;
        }
        if (host_side >= 0 && app->cfg.side_by_side_split != (host_side != 0)) {
            app->cfg.side_by_side_split = host_side != 0;
            changed = true;
        }
        if (host_split >= 0 && app->cfg.netplay_split_screen != (host_split != 0)) {
            app->cfg.netplay_split_screen = host_split != 0;
            changed = true;
        }
        if (changed)
            app_save_config(app);
        tje_net_start_session(app->net);
        app->netplay_active = true;
        app->netplay_esc_armed = false;
        app->netplay_lost_notified = false;
    }
    tje_core_reset_audio(app->core);
    tje_core_set_volume(app->core, app->cfg.volume);
    tje_core_set_display_netplay_view(app->core,
        app->netplay_active && app->net && !app->cfg.netplay_split_screen,
        (app->net && tje_net_mode(app->net) == TJE_NET_JOIN) ? 1 : 0);
    if (app->netplay_active && app->core && app->net) {
        char err[256] = "";
        if (!tje_core_snapshot_save(app->core, 0, 0, err, sizeof(err))) {
            fprintf(stderr, "netplay initial snapshot failed: %s\n",
                    err[0] ? err : "unknown error");
            tje_net_abort(app->net, "Rollback snapshot init failed");
        }
    }
    if (app->overlay)
        tje_overlay_set_open(app->overlay, false);
}

static void run_launcher_state(App *app)
{
    TjeUiEvents ev;
    clear_events(&ev);
    poll_events(app, &ev, app->input);
    tje_input_poll(app->input, &app->cfg, &ev);

    if (ev.fullscreen_toggle) app->cfg.fullscreen = !app->cfg.fullscreen;
    set_fullscreen(app, app->cfg.fullscreen);

    int pw = 1280, ph = 720, lw = 1280, lh = 720;
    SDL_GetWindowSizeInPixels(app->win, &pw, &ph);
    SDL_GetWindowSize(app->win, &lw, &lh);
    SDL_SetRenderScale(app->ren, (float)pw / 1280.0f, (float)ph / 720.0f);

    double dt = app->now - app->last_time;
    TjeLauncherEvent le = tje_launcher_frame(app->launcher, app->ren, lw, lh, &ev, app->input,
                                             app->now, dt);
    if (le == TJE_LAUNCHER_ROM_SELECTED) {
        char err[256] = "";
        const char *path = tje_launcher_pending_rom(app->launcher);
        snprintf(app->cfg.rom_path, sizeof(app->cfg.rom_path), "%s", path);
        rom_select_and_prepare(app, path, err, sizeof(err));
        app_save_config(app);
    } else if (le == TJE_LAUNCHER_LAUNCH) {
        app_save_config(app);
        app->want_launch = true;
    } else if (le == TJE_LAUNCHER_QUIT) {
        app->quit = true;
    }
    SDL_RenderPresent(app->ren);
}

static void run_lobby_state(App *app)
{
    TjeUiEvents ev;
    clear_events(&ev);
    poll_events(app, &ev, app->input);
    tje_input_poll(app->input, &app->cfg, &ev);

    int pw = 1280, ph = 720;
    SDL_GetWindowSizeInPixels(app->win, &pw, &ph);
    tje_net_poll(app->net);

    if (ev.quit_request) {
        app->quit = true;
        return;
    }
    if (ev.escape) {
        char msg[160] = "Netplay cancelled";
        goto_launcher(app);
        tje_launcher_notify_launch_error(app->launcher, msg);
        return;
    }
    if (tje_net_is_connected(app->net)) {
        begin_play_state(app);
        return;
    }
    if (tje_net_connection_lost(app->net)) {
        char st[200], msg[260];
        tje_net_status(app->net, st, sizeof(st));
        snprintf(msg, sizeof(msg), "%s", st);
        goto_launcher(app);
        tje_launcher_notify_launch_error(app->launcher, msg);
        return;
    }

    char st[256], line1[300];
    tje_net_status(app->net, st, sizeof(st));
    bool host = tje_net_mode(app->net) == TJE_NET_HOST;
    snprintf(line1, sizeof(line1), "%s", st);
    /* Draw lobby screen */
    SDL_SetRenderScale(app->ren, 1.0f, 1.0f);
    tje_ui_draw_background(app->ren);
    SDL_SetRenderScale(app->ren, (float)pw / 1280.0f, (float)ph / 720.0f);
    tje_ui_dim(app->ren, 0.25f);
    tje_ui_draw_modal(app->ren, "NETPLAY", line1,
                      host ? "SHARE YOUR IP AND UDP PORT WITH PLAYER 2" :
                             "WAITING FOR THE HOST TO ACCEPT",
                      "ESC TO CANCEL", app->now);
    SDL_RenderPresent(app->ren);
}

static void run_game_state(App *app)
{
    TjeUiEvents ev;
    clear_events(&ev);
    poll_events(app, &ev, app->input);
    tje_input_poll(app->input, &app->cfg, &ev);

    if (ev.quit_request) {
        app->quit = true;
        return;
    }
    if (ev.fullscreen_toggle) app->cfg.fullscreen = !app->cfg.fullscreen;
    if (app->cfg.fullscreen != app->fullscreen_applied)
        set_fullscreen(app, app->cfg.fullscreen);

    bool overlay_open = tje_overlay_is_open(app->overlay);
    if (app->netplay_active) {
        /* The pause/settings overlay is disabled during netplay: changing
         * display options mid-session would diverge rendering/state. */
        if (overlay_open) {
            tje_overlay_set_open(app->overlay, false);
            overlay_open = false;
        }
        if (ev.escape) {
            ev.escape = false;
            ev.cancel = false;
            if (app->netplay_esc_armed) {
                app->netplay_esc_armed = false;
                goto_launcher(app);
                return;
            }
            app->netplay_esc_armed = true;
            show_osd(app, "Menu disabled. Press esc again to return to launcher.", 3.0);
        }
    } else if (!overlay_open && ev.escape) {
        ev.escape = false;
        ev.cancel = false;
        tje_overlay_set_open(app->overlay, true);
        overlay_open = true;
        show_osd(app, "Paused", 1.2);
    }

    double fps = tje_core_fps(app->core);
    if (fps < 1.0) fps = 59.92;
    double frame_dur = 1.0 / fps;

    if (app->netplay_active && app->net && tje_net_connection_lost(app->net) &&
        !app->netplay_lost_notified) {
        app->netplay_lost_notified = true;
        show_osd(app, "Netplay disconnected. Press esc twice to return to launcher.", 4.0);
    }

    if (!overlay_open && ev.quick_save)
        app_save_state(app);
    if (!overlay_open && ev.quick_load) {
        if (app_load_state(app))
            app->next_frame_time = perf_now();
    }

    bool ran_frame = false;
    bool net_waiting = false;
    if (app->core) {
        tje_core_set_display_widescreen(app->core, app->cfg.widescreen);
        tje_core_set_display_side_by_side(app->core, app->cfg.side_by_side_split);
    }
    if (!overlay_open) {
        /* Widescreen state from decompiled REV 02 work-RAM symbols. */
        bool in_game = is_in_gameplay(app->core);
        bool want_wide = app->cfg.widescreen && in_game;
        tje_core_set_widescreen(app->core, want_wide);

        if (app->netplay_active && app->net) {
            uint16_t local = tje_input_pad(app->input, 0);
            if (app->script_p1)
                local = script_mask_for_frame(app, (int)tje_net_current_frame(app->net));
            if (netplay_advance_frame(app, local)) {
                capture_core_frame(app);
                ran_frame = true;
            } else {
                net_waiting = true;
            }
        } else {
            uint16_t p0 = tje_input_pad(app->input, 0);
            uint16_t p1 = tje_input_pad(app->input, 1);
            if (app->script_p1) {
                p0 = script_mask_for_frame(app, (int)tje_core_frames_run(app->core));
            }
            tje_core_set_pad(app->core, 0, p0);
            tje_core_set_pad(app->core, 1, p1);
            tje_core_run_frame(app->core);
            capture_core_frame(app);
            ran_frame = true;
        }
        if (ran_frame || net_waiting) {
            /* nothing */
        }
    } else {
        if (app->core) {
            bool in_game = is_in_gameplay(app->core);
            tje_core_set_widescreen(app->core, app->cfg.widescreen && in_game);
        }
    }

    int pw = 1280, ph = 720, lw = 1280, lh = 720;
    SDL_GetWindowSizeInPixels(app->win, &pw, &ph);
    SDL_GetWindowSize(app->win, &lw, &lh);

    render_game_frame(app);
    /* UI/overlay coordinates are authored on a 1280x720 virtual canvas; scale
     * them to the real window (including fullscreen) rather than drawing at
     * raw pixel coordinates. */
    SDL_SetRenderScale(app->ren, (float)pw / 1280.0f, (float)ph / 720.0f);

    bool ws_active = app->cfg.widescreen && is_in_gameplay(app->core);
    char netstat[256] = "";
    if (app->netplay_active && app->net)
        tje_net_status(app->net, netstat, sizeof(netstat));

    double dt = app->now - app->last_time;
    int old_scale_mode = app->cfg.scale_mode;
    TjeOverlayAction oact = tje_overlay_frame(app->overlay, app->ren, lw, lh, &ev, app->now, dt,
                                              app->netplay_active, netstat, ws_active, true);
    bool settings_changed = false;
    if (oact == TJE_OVERLAY_SETTINGS_CHANGED) {
        settings_changed = true;
    } else if (oact == TJE_OVERLAY_RESUME) {
        show_osd(app, "Resumed", 1.0);
    } else if (oact == TJE_OVERLAY_SCREENSHOT || ev.screenshot) {
        SDL_SetRenderScale(app->ren, (float)pw / 1280.0f, (float)ph / 720.0f);
        save_screenshot_now(app, true);
    } else if (oact == TJE_OVERLAY_SAVE_STATE) {
        app_save_state(app);
    } else if (oact == TJE_OVERLAY_LOAD_STATE) {
        if (app_load_state(app)) {
            tje_overlay_set_open(app->overlay, false);
            overlay_open = false;
            app->next_frame_time = perf_now();
        }
    } else if (oact == TJE_OVERLAY_RETURN_TO_LAUNCHER) {
        app_save_config(app);
        goto_launcher(app);
        return;
    } else if (oact == TJE_OVERLAY_QUIT) {
        app->quit = true;
        return;
    }
    if (ev.fps_toggle)
        app->cfg.show_fps = !app->cfg.show_fps;
    if (ev.screenshot && oact != TJE_OVERLAY_SCREENSHOT) {
        /* already handled above; kept for clarity */
    }
    if (settings_changed || ev.fps_toggle) {
        apply_vsync(app);
        if (app->core)
            tje_core_set_volume(app->core, app->cfg.volume);
        set_fullscreen(app, app->cfg.fullscreen);
        if (oact == TJE_OVERLAY_SETTINGS_CHANGED) {
            if (app->cfg.scale_mode != old_scale_mode) {
                /* OSD on filter change is helpful. */
                show_osd(app, tje_scale_mode_name((TjeScaleMode)app->cfg.scale_mode), 1.2);
            }
            app_save_config(app);
        }
    }
    if (ev.fps_toggle)
        app_save_config(app);

    if (net_waiting) {
        SDL_SetRenderScale(app->ren, (float)pw / 1280.0f, (float)ph / 720.0f);
        tje_ui_text(app->ren, 28, 692, "Waiting for peer input...", 1.4f,
                    (SDL_Color){ 255, 220, 120, 220 }, true);
    }
    if (app->cfg.show_fps) {
        SDL_SetRenderScale(app->ren, (float)pw / 1280.0f, (float)ph / 720.0f);
        char fpsbuf[64];
        snprintf(fpsbuf, sizeof(fpsbuf), "%.1f FPS  %dx%d", fps, app->last_w, app->last_h);
        tje_ui_text_right(app->ren, 1264, 24, fpsbuf, 1.4f, (SDL_Color){ 160, 255, 200, 220 }, true);
    }
    draw_osd(app, pw, ph);

    if (app->netplay_active && app->net && tje_net_desynced(app->net, NULL) &&
        !app->netplay_lost_notified) {
        app->netplay_lost_notified = true;
        show_osd(app, "Netplay desync detected. Press esc twice to return to launcher.", 4.0);
    }
    if (app->test_screenshot[0] && !app->test_mode)
        app->test_screenshot[0] = 0;

    SDL_RenderPresent(app->ren);

    /* Pacing */
    if (app->test_mode) {
        app->next_frame_time = perf_now();
        return;
    }
    if (app->netplay_active) {
        if (net_waiting) {
            app->next_frame_time = perf_now() + 0.001;
            SDL_Delay(1);
        } else {
            app->next_frame_time += frame_dur;
            double nowp = perf_now();
            if (app->next_frame_time < nowp - 0.15)
                app->next_frame_time = nowp;
            double wait = app->next_frame_time - nowp;
            if (wait > 0.0005)
                SDL_Delay((Uint32)(wait * 1000.0));
        }
    } else {
        app->next_frame_time += frame_dur;
        double nowp = perf_now();
        if (app->next_frame_time < nowp - 0.15)
            app->next_frame_time = nowp;
        double wait = app->next_frame_time - nowp;
        if (wait > 0.0005)
            SDL_Delay((Uint32)(wait * 1000.0));
    }
}

static void test_mode_finish(App *app, int executed, const char *tag, bool lost, bool desync)
{
    int pw = 1280, ph = 720;
    SDL_GetWindowSizeInPixels(app->win, &pw, &ph);
    render_game_frame(app);

    if (SDL_getenv("TJE_TEST_OVERLAY") || SDL_getenv("TJE_TEST_OVERLAY_CONTROLS")) {
        int lw = 1280, lh = 720;
        SDL_GetWindowSize(app->win, &lw, &lh);
        SDL_SetRenderScale(app->ren, (float)pw / 1280.0f, (float)ph / 720.0f);
        TjeUiEvents oev;
        clear_events(&oev);
        tje_overlay_set_open(app->overlay, true);
        if (SDL_getenv("TJE_TEST_OVERLAY_CONTROLS"))
            tje_overlay_open_controls(app->overlay);
        char ns[256] = "";
        if (app->netplay_active && app->net)
            tje_net_status(app->net, ns, sizeof(ns));
        tje_overlay_frame(app->overlay, app->ren, lw, lh, &oev, app->now, 0.016,
                          app->netplay_active, ns, app->cfg.widescreen, true);
    }
    if (app->test_screenshot[0]) {
        bool ok = tje_renderer_save_screenshot(app->renderer, app->test_screenshot);
        fprintf(stderr, "screenshot %s -> %s\n", app->test_screenshot, ok ? "ok" : "FAILED");
    }
    if (app->test_raw_screenshot[0]) {
        bool ok = tje_save_rgb565_bmp(app->last_frame, app->last_w, app->last_h, app->test_raw_screenshot);
        fprintf(stderr, "raw screenshot %s -> %s (%dx%d)\n", app->test_raw_screenshot,
                ok ? "ok" : "FAILED", app->last_w, app->last_h);
    }
    size_t ramsz = 0;
    const uint8_t *ram = tje_core_ram(app->core, &ramsz);
    fprintf(stderr, "frames=%d core_w=%d core_h=%d lvl=%d/%d vb=%08X widescreen_render=%d%s%s%s\n",
            executed, app->last_w, app->last_h,
            (int)(int8_t)tje_ram_read8(ram, (uint16_t)TJE_RAM_GPLAYER1MAPLEVEL),
            (int)(int8_t)tje_ram_read8(ram, (uint16_t)TJE_RAM_GPLAYER2MAPLEVEL),
            tje_ram_read32(ram, (uint16_t)TJE_RAM_GVBLANKFUNC),
            tje_core_widescreen_requested(app->core) ? 1 : 0,
            tag ? " " : "", tag ? tag : "", lost ? " LOST" : (desync ? " DESYNC" : ""));
}

static void test_mode_run(App *app)
{
    char err[256] = "";
    if (!start_game_core(app, err, sizeof(err))) {
        fprintf(stderr, "start_game_core failed: %s\n", err);
        app->quit = true;
        return;
    }
    if (app->cfg.netplay_mode != TJE_NET_OFFLINE) {
        tje_net_destroy(app->net);
        app->net = tje_net_create();
        if (!app->net || !tje_net_open(app->net, app->cfg.netplay_mode, app->cfg.netplay_ip,
                                       app->cfg.netplay_port, app->rom.sha1,
                                       app->cfg.widescreen ? 1 : 0,
                                       app->cfg.side_by_side_split ? 1 : 0,
                                       app->cfg.netplay_split_screen ? 1 : 0, err, sizeof(err))) {
            fprintf(stderr, "netplay open failed: %s\n", err);
            app->quit = true;
            return;
        }
        app->state = ST_LOBBY;
        double t0 = perf_now();
        while (app->state == ST_LOBBY) {
            tje_net_poll(app->net);
            if (tje_net_is_connected(app->net)) {
                begin_play_state(app);
                break;
            }
            if (tje_net_connection_lost(app->net) || perf_now() - t0 > 12.0) {
                char st[200];
                tje_net_status(app->net, st, sizeof(st));
                fprintf(stderr, "netplay lobby failed: %s\n", st);
                app->quit = true;
                return;
            }
            SDL_Delay(1);
        }
        int executed = 0;
        bool lost = false, desync = false;
        double deadline = perf_now() + 30.0;
        while (executed < app->test_frames && perf_now() < deadline) {
            tje_net_poll(app->net);
            if (tje_net_connection_lost(app->net)) { lost = true; break; }
            uint16_t local = app->script_p1 ? script_mask_for_frame(app, executed) : 0;
            if (netplay_advance_frame(app, local)) {
                executed++;
            } else if (tje_net_connection_lost(app->net)) {
                lost = true;
                break;
            } else {
                SDL_Delay(1);
            }
            /* Keep the two unpaced test peers from drifting more than the
             * rollback window apart while still exercising prediction. */
            uint32_t cur = tje_net_current_frame(app->net);
            uint32_t peer = tje_net_peer_frame(app->net);
            if (cur > peer + 24u)
                SDL_Delay(1);
        }
        if (!lost && executed >= app->test_frames) {
            double settle_deadline = perf_now() + 2.0;
            uint32_t need = executed >= (int)TJE_CORE_SNAPSHOT_SLOTS
                                ? (uint32_t)TJE_CORE_SNAPSHOT_SLOTS : (uint32_t)executed;
            uint32_t last = executed > 0 ? (uint32_t)executed - 1u : 0u;
            while (perf_now() < settle_deadline) {
                tje_net_poll(app->net);
                if (tje_net_connection_lost(app->net)) { lost = true; break; }
                if (!netplay_apply_rollback(app)) { lost = true; break; }
                if (need > 0 && tje_net_recent_confirmed(app->net, last, need))
                    break;
                SDL_Delay(1);
            }
        }
        for (int i = 0; i < 30 && !lost; ++i) {
            tje_net_poll(app->net);
            if (tje_net_connection_lost(app->net)) { lost = true; break; }
            if (!netplay_apply_rollback(app)) { lost = true; break; }
            SDL_Delay(1);
        }
        lost = lost || tje_net_connection_lost(app->net);
        desync = tje_net_desynced(app->net, NULL);
        char tagbuf[128];
        snprintf(tagbuf, sizeof(tagbuf), "netplay=%s split=%d rollbacks=%u predicted=%u",
                 app->cfg.netplay_mode == TJE_NET_HOST ? "host" : "join",
                 app->cfg.netplay_split_screen ? 1 : 0,
                 tje_net_rollback_count(app->net), tje_net_predicted_frames(app->net));
        capture_core_frame(app);
        test_mode_finish(app, executed, tagbuf, lost, desync);
        return;
    }

    begin_play_state(app);
    int captured = 0;
    for (int f = 0; f < app->test_frames; ++f) {
        app->now = (double)f / 60.0;
        tje_core_set_display_widescreen(app->core, app->cfg.widescreen);
        tje_core_set_display_side_by_side(app->core, app->cfg.side_by_side_split);
        tje_core_set_widescreen(app->core, app->cfg.widescreen && is_in_gameplay(app->core));
        uint16_t p0 = script_mask_for_frame(app, f);
        tje_core_set_pad(app->core, 0, p0);
        tje_core_set_pad(app->core, 1, 0);
        tje_core_run_frame(app->core);
        if (f == app->test_frames - 1) {
            capture_core_frame(app);
            captured = 1;
        }
    }
    if (!captured)
        capture_core_frame(app);
    test_mode_finish(app, app->test_frames, NULL, false, false);
}

static void launcher_shot_run(App *app)
{
    int pw = 1280, ph = 720, lw = 1280, lh = 720;
    SDL_GetWindowSizeInPixels(app->win, &pw, &ph);
    SDL_GetWindowSize(app->win, &lw, &lh);
    app->now = 1.25;
    if (SDL_getenv("TJE_TEST_HELP"))
        tje_launcher_show_help(app->launcher, true);
    if (SDL_getenv("TJE_TEST_BROWSER"))
        tje_launcher_open_browser(app->launcher);
    if (SDL_getenv("TJE_TEST_CONTROLS"))
        tje_launcher_show_controls(app->launcher, true);
    SDL_SetRenderScale(app->ren, (float)pw / 1280.0f, (float)ph / 720.0f);
    TjeUiEvents ev;
    clear_events(&ev);
    tje_launcher_frame(app->launcher, app->ren, lw, lh, &ev, app->input, app->now, 0.016);
    bool ok = tje_renderer_save_screenshot(app->renderer, app->launcher_shot);
    fprintf(stderr, "launcher shot %s -> %s\n", app->launcher_shot, ok ? "ok" : "FAILED");
    SDL_RenderPresent(app->ren);
}

static void print_usage(void)
{
    printf("ToeJam & Earl Recompiled\n"
           "Usage: tje_recompiled [options]\n"
           "  --rom PATH           Select ROM image (REV 00 or REV 02)\n"
           "  --scale NAME|N       Pixel scaling filter (nearest, bilinear, sharp, scale2x,\n"
           "                       scale3x, eagle2x, crt, lcd, pixelart)\n"
           "  --widescreen 0|1     In-game widescreen\n"
           "  --side-by-side 0|1   Side-by-side split-screen (default top-bottom)\n"
           "  --integer 0|1        Integer scaling for pixel filters\n"
           "  --vsync 0|1          Vertical sync\n"
           "  --fullscreen         Start fullscreen\n"
           "  --volume 0-100       Audio volume\n"
           "  --netplay off|host|join  Netplay mode\n"
           "  --netplay-split 0|1  Netplay split-screen (default 0: per-player view)\n"
           "  --connect IP         Host IP for --netplay join\n"
           "  --port N             UDP port for netplay\n"
           "  --launch             Skip the launcher and start immediately\n"
           "  --frames N           Run N offline frames then exit (testing)\n"
           "  --screenshot PATH    Save final rendered screenshot (BMP) in --frames mode\n"
           "  --raw-screenshot PATH  Save final raw RGB565 frame (BMP) in --frames mode\n"
           "  --input-script S     Test script: 'start-end:button[+button],...'\n"
           "  --launcher-shot PATH Render launcher once to BMP and exit\n"
           "  --help               Show this help\n");
}

int main(int argc, char **argv)
{
    App *app = (App *)calloc(1, sizeof(App));
    if (!app)
        return 1;

#ifndef _WIN32
    /* Prefer X11 when an X server/XWayland display is available; the port's
     * software renderer works without desktop GL/Vulkan drivers. An explicit
     * SDL_VIDEODRIVER setting is respected. */
    if (!getenv("SDL_VIDEODRIVER") && getenv("DISPLAY") && *getenv("DISPLAY"))
        setenv("SDL_VIDEODRIVER", "x11", 1);
#endif

    /* SDL init with graceful audio fallback */
    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMEPAD | SDL_INIT_EVENTS)) {
        fprintf(stderr, "SDL video init failed: %s\n", SDL_GetError());
        free(app);
        return 1;
    }
    if (!SDL_InitSubSystem(SDL_INIT_AUDIO))
        fprintf(stderr, "Warning: SDL audio unavailable (%s); continuing silent.\n", SDL_GetError());

    char *pref = SDL_GetPrefPath(APP_ORG, APP_NAME);
    if (!pref) {
        fprintf(stderr, "SDL_GetPrefPath failed: %s\n", SDL_GetError());
        free(app);
        return 1;
    }
    snprintf(app->pref_path, sizeof(app->pref_path), "%s", pref);
    SDL_free(pref);
    snprintf(app->config_path, sizeof(app->config_path), "%sconfig.ini", app->pref_path);
    snprintf(app->system_dir, sizeof(app->system_dir), "%ssaves", app->pref_path);
    snprintf(app->save_dir, sizeof(app->save_dir), "%ssaves/", app->pref_path);
    snprintf(app->screenshot_dir, sizeof(app->screenshot_dir), "%sscreenshots", app->pref_path);
    SDL_CreateDirectory(app->pref_path);
    SDL_CreateDirectory(app->system_dir);
    SDL_CreateDirectory(app->screenshot_dir);

    tje_config_defaults(&app->cfg);
    tje_config_load(&app->cfg, app->config_path);

    /* CLI parse */
    const char *cli_rom = NULL;
    for (int i = 1; i < argc; ++i) {
        const char *a = argv[i];
        if (!strcmp(a, "--help") || !strcmp(a, "-h")) { print_usage(); free(app); return 0; }
        else if (!strcmp(a, "--rom") && i + 1 < argc) cli_rom = argv[++i];
        else if (!strcmp(a, "--core") && i + 1 < argc) { (void)argv[++i]; }
        else if (!strcmp(a, "--scale") && i + 1 < argc) {
            app->cfg.scale_mode = (int)tje_scale_mode_from_string(argv[++i]);
            app->cli_override = true;
        }
        else if (!strcmp(a, "--widescreen") && i + 1 < argc) { app->cfg.widescreen = atoi(argv[++i]) != 0; app->cli_override = true; }
        else if (!strcmp(a, "--side-by-side") && i + 1 < argc) { app->cfg.side_by_side_split = atoi(argv[++i]) != 0; app->cli_override = true; }
        else if (!strcmp(a, "--integer") && i + 1 < argc) { app->cfg.integer_scale = atoi(argv[++i]) != 0; app->cli_override = true; }
        else if (!strcmp(a, "--vsync") && i + 1 < argc) { app->cfg.vsync = atoi(argv[++i]) != 0; app->cli_override = true; }
        else if (!strcmp(a, "--fullscreen")) { app->cfg.fullscreen = true; app->cli_override = true; }
        else if (!strcmp(a, "--volume") && i + 1 < argc) {
            int v = atoi(argv[++i]);
            if (v < 0) v = 0;
            if (v > 100) v = 100;
            app->cfg.volume = (float)v / 100.0f;
            app->cli_override = true;
        }
        else if (!strcmp(a, "--netplay") && i + 1 < argc) {
            const char *v = argv[++i];
            if (!strcmp(v, "host")) app->cfg.netplay_mode = TJE_NET_HOST;
            else if (!strcmp(v, "join")) app->cfg.netplay_mode = TJE_NET_JOIN;
            else app->cfg.netplay_mode = TJE_NET_OFFLINE;
            app->cli_override = true;
        }
        else if (!strcmp(a, "--netplay-split") && i + 1 < argc) { app->cfg.netplay_split_screen = atoi(argv[++i]) != 0; app->cli_override = true; }
        else if (!strcmp(a, "--connect") && i + 1 < argc) { snprintf(app->cfg.netplay_ip, sizeof(app->cfg.netplay_ip), "%s", argv[++i]); app->cli_override = true; }
        else if (!strcmp(a, "--port") && i + 1 < argc) { app->cfg.netplay_port = atoi(argv[++i]); app->cli_override = true; }
        else if (!strcmp(a, "--frames") && i + 1 < argc) { app->test_frames = atoi(argv[++i]); app->test_mode = true; app->auto_launch = true; }
        else if (!strcmp(a, "--screenshot") && i + 1 < argc) snprintf(app->test_screenshot, sizeof(app->test_screenshot), "%s", argv[++i]);
        else if (!strcmp(a, "--raw-screenshot") && i + 1 < argc) snprintf(app->test_raw_screenshot, sizeof(app->test_raw_screenshot), "%s", argv[++i]);
        else if (!strcmp(a, "--launcher-shot") && i + 1 < argc) snprintf(app->launcher_shot, sizeof(app->launcher_shot), "%s", argv[++i]);
        else if (!strcmp(a, "--launch")) app->auto_launch = true;
        else if (!strcmp(a, "--input-script") && i + 1 < argc) parse_script(app, argv[++i]);
        else {
            fprintf(stderr, "Unknown argument: %s\n", a);
            print_usage();
            free(app);
            return 2;
        }
    }

    if (cli_rom) {
        snprintf(app->cfg.rom_path, sizeof(app->cfg.rom_path), "%s", cli_rom);
    }

    Uint32 flags = SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY;
    app->win = SDL_CreateWindow("ToeJam & Earl Recompiled", 1280, 720, flags);
    if (!app->win) {
        fprintf(stderr, "Window creation failed: %s\n", SDL_GetError());
        free(app);
        return 1;
    }
    {
        SDL_IOStream *icon_io = SDL_IOFromConstMem(tje_icon_bmp, tje_icon_bmp_size);
        if (icon_io) {
            SDL_Surface *icon = SDL_LoadBMP_IO(icon_io, true);
            if (icon) {
                SDL_SetWindowIcon(app->win, icon);
                SDL_DestroySurface(icon);
            }
        }
    }
    SDL_SetWindowPosition(app->win, SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED);
    app->ren = SDL_CreateRenderer(app->win, NULL);
    if (!app->ren) {
        fprintf(stderr, "Renderer creation failed: %s\n", SDL_GetError());
        SDL_DestroyWindow(app->win);
        free(app);
        return 1;
    }
    SDL_SetRenderDrawBlendMode(app->ren, SDL_BLENDMODE_BLEND);
    apply_vsync(app);
    if (app->cfg.fullscreen) {
        SDL_SetWindowFullscreen(app->win, true);
        app->fullscreen_applied = true;
    }
    SDL_StartTextInput(app->win);

    tje_ui_init(app->ren);
    app->input = tje_input_create();
    app->launcher = tje_launcher_create(&app->cfg);
    app->overlay = tje_overlay_create(&app->cfg);
    app->renderer = tje_renderer_create(app->ren);
    app->net = NULL;

    /* Validate configured or CLI ROM upfront so the launcher can show status. */
    if (app->cfg.rom_path[0]) {
        SDL_PathInfo pi;
        if (SDL_GetPathInfo(app->cfg.rom_path, &pi) && pi.type == SDL_PATHTYPE_FILE) {
            char err[256] = "";
            rom_select_and_prepare(app, app->cfg.rom_path, err, sizeof(err));
        } else {
            tje_launcher_notify_launch_error(app->launcher, "Saved ROM path was not found. Select a ROM file.");
        }
    }

    if (app->launcher_shot[0]) {
        launcher_shot_run(app);
        goto cleanup;
    }

    if (app->auto_launch) {
        if (!app->rom.valid || !app->assets.ready) {
            char err[256] = "";
            if (!rom_select_and_prepare(app, app->cfg.rom_path, err, sizeof(err))) {
                fprintf(stderr, "ROM not ready: %s\n", err);
                goto cleanup;
            }
        }
        if (app->test_mode) {
            test_mode_run(app);
            goto cleanup;
        }
        if (app->cfg.netplay_mode == TJE_NET_OFFLINE) {
            char err[256] = "";
            if (!start_game_core(app, err, sizeof(err))) {
                fprintf(stderr, "Start failed: %s\n", err);
                goto cleanup;
            }
            begin_play_state(app);
        } else {
            char err[256] = "";
            if (!lobby_start(app, err, sizeof(err))) {
                fprintf(stderr, "Netplay start failed: %s\n", err);
                goto cleanup;
            }
        }
    } else {
        app->state = ST_LAUNCHER;
    }

    app->now = app->last_time = perf_now();
    app->next_frame_time = app->now;

    while (!app->quit) {
        double t = perf_now();
        double dt = t - app->last_time;
        app->last_time = t;
        app->now = t;
        (void)dt;

        if (app->state == ST_LAUNCHER) {
            run_launcher_state(app);
            if (app->want_launch) {
                app->want_launch = false;
                if (app->cfg.netplay_mode == TJE_NET_OFFLINE) {
                    char err[256] = "";
                    if (start_game_core(app, err, sizeof(err))) {
                        begin_play_state(app);
                    } else {
                        tje_launcher_notify_launch_error(app->launcher, err);
                    }
                } else {
                    char err[256] = "";
                    if (!lobby_start(app, err, sizeof(err)))
                        tje_launcher_notify_launch_error(app->launcher, err);
                }
            }
        } else if (app->state == ST_LOBBY) {
            run_lobby_state(app);
        } else if (app->state == ST_GAME) {
            run_game_state(app);
        }
        if (app->test_mode)
            break;
    }

cleanup:
    if (!app->test_mode && !app->launcher_shot[0])
        app_save_config(app);
    stop_game(app);
    if (app->renderer) tje_renderer_destroy(app->renderer);
    if (app->overlay) tje_overlay_destroy(app->overlay);
    if (app->launcher) tje_launcher_destroy(app->launcher);
    if (app->input) tje_input_destroy(app->input);
    tje_ui_shutdown();
    free(app->last_frame);
    if (app->ren) SDL_DestroyRenderer(app->ren);
    if (app->win) SDL_DestroyWindow(app->win);
    SDL_Quit();
    free(app);
    return 0;
}
