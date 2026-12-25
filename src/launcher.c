#include "ui.h"
#include "controls.h"
#include "netplay.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
    F_BROWSE = 0,
    F_SCALE,
    F_WIDE,
    F_SIDE,
    F_INTEGER,
    F_VSYNC,
    F_FULLSCREEN,
    F_CONTROLS,
    F_VOLUME,
    F_NET_MODE,
    F_NET_SPLIT,
    F_NET_PORT,
    F_NET_IP,
    F_LAUNCH,
    F_QUIT,
    F_COUNT
};

typedef struct {
    char name[256];
    bool is_dir;
    uint64_t size;
    bool rom_candidate;
} BrowseEntry;

struct TjeLauncher {
    TjeConfig *cfg;
    TjeRomInfo rom;
    TjeAssetPack assets;
    char status_msg[512];
    int status_kind; /* 0 neutral, 1 ok, 2 error */
    int focus;
    bool editing;
    int edit_field; /* F_NET_IP or F_NET_PORT */
    char edit_buf[64];
    char pending_rom[1024];

    bool browser_open;
    char browse_dir[1024];
    BrowseEntry entries[512];
    int nentries;
    int bsel;
    int bscroll;

    bool help_open;
    TjeControlsUi *controls;
    SDL_FRect ctrl_rect[F_COUNT];
    SDL_FRect ctrl_left[F_COUNT];
    SDL_FRect ctrl_right[F_COUNT];
    SDL_FRect browser_panel;
    SDL_FRect browser_list;
};

static const SDL_Color C_TEXT = { 242, 240, 255, 255 };
static const SDL_Color C_MUTED = { 164, 156, 208, 255 };
static const SDL_Color C_DIM = { 108, 100, 152, 255 };
static const SDL_Color C_YELLOW = { 255, 216, 102, 255 };
static const SDL_Color C_PINK = { 255, 96, 178, 255 };
static const SDL_Color C_TEAL = { 96, 226, 214, 255 };
static const SDL_Color C_GREEN = { 132, 244, 158, 255 };
static const SDL_Color C_RED = { 255, 112, 124, 255 };
static const SDL_Color C_PANEL = { 16, 12, 38, 244 };
static const SDL_Color C_BORDER = { 104, 80, 168, 255 };
static const SDL_Color C_CTRL = { 28, 22, 62, 255 };
static const SDL_Color C_CTRL_FOCUS = { 48, 36, 100, 255 };

static void join_path(char *out, size_t outlen, const char *a, const char *b)
{
    if (!b || !*b) {
        snprintf(out, outlen, "%s", a);
        return;
    }
    size_t la = strlen(a);
    if (la > 0 && (a[la - 1] == '/' || a[la - 1] == '\\'))
        snprintf(out, outlen, "%s%s", a, b);
    else
        snprintf(out, outlen, "%s/%s", a, b);
}

static bool has_rom_ext(const char *name)
{
    const char *dot = strrchr(name, '.');
    if (!dot) return false;
    char ext[8];
    snprintf(ext, sizeof(ext), "%s", dot + 1);
    for (char *p = ext; *p; ++p) *p = (char)tolower((unsigned char)*p);
    return !strcmp(ext, "bin") || !strcmp(ext, "md") || !strcmp(ext, "gen") ||
           !strcmp(ext, "smd") || !strcmp(ext, "rom");
}

static int entry_cmp(const void *a, const void *b)
{
    const BrowseEntry *ea = (const BrowseEntry *)a;
    const BrowseEntry *eb = (const BrowseEntry *)b;
    if (ea->is_dir != eb->is_dir)
        return ea->is_dir ? -1 : 1;
    if (ea->rom_candidate != eb->rom_candidate)
        return ea->rom_candidate ? -1 : 1;
    const char *sa = ea->name, *sb = eb->name;
    while (*sa && *sb) {
        int ca = tolower((unsigned char)*sa), cb = tolower((unsigned char)*sb);
        if (ca != cb) return ca - cb;
        sa++; sb++;
    }
    return (unsigned char)*sa - (unsigned char)*sb;
}

static SDL_EnumerationResult SDLCALL enum_cb(void *userdata, const char *dirname, const char *fname)
{
    TjeLauncher *ui = (TjeLauncher *)userdata;
    if (!fname || !*fname || !strcmp(fname, ".") || !strcmp(fname, ".."))
        return SDL_ENUM_CONTINUE;
    if (ui->nentries >= 512)
        return SDL_ENUM_SUCCESS;
    char full[1600];
    if (dirname && *dirname && (strchr(dirname, '/') || strchr(dirname, '\\')))
        join_path(full, sizeof(full), dirname, fname);
    else
        join_path(full, sizeof(full), ui->browse_dir, fname);
    SDL_PathInfo pi;
    if (!SDL_GetPathInfo(full, &pi))
        return SDL_ENUM_CONTINUE;
    if (pi.type != SDL_PATHTYPE_DIRECTORY && pi.type != SDL_PATHTYPE_FILE)
        return SDL_ENUM_CONTINUE;
    BrowseEntry *e = &ui->entries[ui->nentries++];
    memset(e, 0, sizeof(*e));
    snprintf(e->name, sizeof(e->name), "%s", fname);
    e->is_dir = pi.type == SDL_PATHTYPE_DIRECTORY;
    e->size = (uint64_t)pi.size;
    e->rom_candidate = !e->is_dir && has_rom_ext(fname);
    return SDL_ENUM_CONTINUE;
}

static void browser_load_dir(TjeLauncher *ui, const char *dir)
{
    snprintf(ui->browse_dir, sizeof(ui->browse_dir), "%s", dir);
    ui->nentries = 0;
    SDL_EnumerateDirectory(ui->browse_dir, enum_cb, ui);
    qsort(ui->entries, (size_t)ui->nentries, sizeof(BrowseEntry), entry_cmp);
    ui->bsel = 0;
    ui->bscroll = 0;
}

static bool browser_go_up(TjeLauncher *ui)
{
    char parent[1024];
    tje_path_dirname(ui->browse_dir, parent, sizeof(parent));
    if (!strcmp(parent, ui->browse_dir))
        return false;
    browser_load_dir(ui, parent);
    return true;
}

static void open_browser(TjeLauncher *ui)
{
    char start[1024] = "";
    if (ui->cfg->browse_dir[0]) {
        SDL_PathInfo pi;
        if (SDL_GetPathInfo(ui->cfg->browse_dir, &pi) && pi.type == SDL_PATHTYPE_DIRECTORY)
            snprintf(start, sizeof(start), "%s", ui->cfg->browse_dir);
    }
    if (!start[0] && ui->cfg->rom_path[0]) {
        char dir[1024];
        tje_path_dirname(ui->cfg->rom_path, dir, sizeof(dir));
        SDL_PathInfo pi;
        if (SDL_GetPathInfo(dir, &pi) && pi.type == SDL_PATHTYPE_DIRECTORY)
            snprintf(start, sizeof(start), "%s", dir);
    }
    if (!start[0]) {
        const char *dl = SDL_GetUserFolder(SDL_FOLDER_DOWNLOADS);
        SDL_PathInfo pi;
        if (dl && SDL_GetPathInfo(dl, &pi) && pi.type == SDL_PATHTYPE_DIRECTORY)
            snprintf(start, sizeof(start), "%s", dl);
    }
    if (!start[0]) {
        const char *home = SDL_GetUserFolder(SDL_FOLDER_HOME);
        snprintf(start, sizeof(start), "%s", home ? home : ".");
    }
    browser_load_dir(ui, start);
    ui->browser_open = true;
}

TjeLauncher *tje_launcher_create(TjeConfig *cfg)
{
    TjeLauncher *ui = (TjeLauncher *)calloc(1, sizeof(TjeLauncher));
    if (!ui)
        return NULL;
    ui->cfg = cfg;
    ui->controls = tje_controls_ui_create(cfg);
    if (!ui->controls) {
        free(ui);
        return NULL;
    }
    ui->status_kind = 0;
    snprintf(ui->status_msg, sizeof(ui->status_msg),
             "Select a ToeJam & Earl ROM (REV 00 or REV 02) to continue.");
    return ui;
}

void tje_launcher_destroy(TjeLauncher *ui)
{
    if (!ui)
        return;
    tje_controls_ui_destroy(ui->controls);
    free(ui);
}

void tje_launcher_set_rom_result(TjeLauncher *ui, const TjeRomInfo *rom,
                                 const TjeAssetPack *assets, const char *error)
{
    if (!ui)
        return;
    if (rom && rom->valid && assets && assets->ready) {
        ui->rom = *rom;
        ui->assets = *assets;
        ui->status_kind = 1;
        snprintf(ui->status_msg, sizeof(ui->status_msg),
                 "%s OK - SHA1 %.8s... - %u assets %s",
                 rom->rev_label, rom->sha1, assets->unit_count,
                 assets->from_cache ? "(cached)" : "extracted");
    } else {
        memset(&ui->rom, 0, sizeof(ui->rom));
        memset(&ui->assets, 0, sizeof(ui->assets));
        ui->status_kind = 2;
        snprintf(ui->status_msg, sizeof(ui->status_msg), "%s",
                 error && *error ? error : (rom && rom->err[0] ? rom->err : "Invalid ROM file"));
    }
}

const char *tje_launcher_pending_rom(const TjeLauncher *ui)
{
    return ui ? ui->pending_rom : "";
}

void tje_launcher_notify_launch_error(TjeLauncher *ui, const char *msg)
{
    if (!ui) return;
    ui->status_kind = 2;
    snprintf(ui->status_msg, sizeof(ui->status_msg), "%s", msg ? msg : "Could not launch game");
}

void tje_launcher_show_help(TjeLauncher *ui, bool open)
{
    if (ui) ui->help_open = open;
}

void tje_launcher_show_controls(TjeLauncher *ui, bool open)
{
    if (!ui)
        return;
    if (open)
        tje_controls_ui_open(ui->controls);
    else
        tje_controls_ui_update(ui->controls, &(TjeUiEvents){ .escape = true }, 0, 0, 0, 0);
}

void tje_launcher_open_browser(TjeLauncher *ui)
{
    if (ui) open_browser(ui);
}

static void build_layout(TjeLauncher *ui)
{
    TjeConfig *cfg = ui->cfg;
    for (int i = 0; i < F_COUNT; ++i) {
        ui->ctrl_rect[i] = (SDL_FRect){ 0, 0, 0, 0 };
        ui->ctrl_left[i] = ui->ctrl_rect[i];
        ui->ctrl_right[i] = ui->ctrl_rect[i];
    }
    const float px = 604, py = 44, pw = 636, ph = 652;
    (void)px; (void)py; (void)pw; (void)ph;
    ui->ctrl_rect[F_BROWSE] = (SDL_FRect){ 1044, 84, 172, 40 };
    float row_y = 208;
    ui->ctrl_rect[F_SCALE] = (SDL_FRect){ 952, row_y, 264, 30 };
    ui->ctrl_left[F_SCALE] = (SDL_FRect){ 952, row_y, 36, 30 };
    ui->ctrl_right[F_SCALE] = (SDL_FRect){ 1180, row_y, 36, 30 };
    row_y += 31;
    ui->ctrl_rect[F_WIDE] = (SDL_FRect){ 1094, row_y, 122, 30 };
    row_y += 31;
    ui->ctrl_rect[F_SIDE] = (SDL_FRect){ 1094, row_y, 122, 30 };
    row_y += 31;
    ui->ctrl_rect[F_INTEGER] = (SDL_FRect){ 1094, row_y, 122, 30 };
    row_y += 31;
    ui->ctrl_rect[F_VSYNC] = (SDL_FRect){ 1094, row_y, 122, 30 };
    row_y += 31;
    ui->ctrl_rect[F_FULLSCREEN] = (SDL_FRect){ 1094, row_y, 122, 30 };
    ui->ctrl_rect[F_CONTROLS] = (SDL_FRect){ 80, 540, 464, 36 };
    ui->ctrl_rect[F_VOLUME] = (SDL_FRect){ 964, 392, 170, 30 };
    ui->ctrl_left[F_VOLUME] = ui->ctrl_rect[F_VOLUME];
    ui->ctrl_right[F_VOLUME] = ui->ctrl_rect[F_VOLUME];
    ui->ctrl_rect[F_NET_MODE] = (SDL_FRect){ 952, 460, 264, 30 };
    ui->ctrl_left[F_NET_MODE] = (SDL_FRect){ 952, 460, 36, 30 };
    ui->ctrl_right[F_NET_MODE] = (SDL_FRect){ 1180, 460, 36, 30 };
    ui->ctrl_rect[F_NET_SPLIT] = (SDL_FRect){ 1094, 492, 122, 30 };
    ui->ctrl_rect[F_NET_PORT] = (SDL_FRect){ 1074, 524, 142, 30 };
    ui->ctrl_rect[F_NET_IP] = (SDL_FRect){ 952, 556, 264, 30 };
    ui->ctrl_rect[F_LAUNCH] = (SDL_FRect){ 628, 628, 356, 46 };
    ui->ctrl_rect[F_QUIT] = (SDL_FRect){ 1000, 628, 216, 46 };
    ui->browser_panel = (SDL_FRect){ 140, 72, 1000, 576 };
    ui->browser_list = (SDL_FRect){ 168, 172, 944, 378 };
    (void)cfg;
}

static const char *net_mode_name(int m)
{
    switch (m) {
    case TJE_NET_HOST: return "HOST";
    case TJE_NET_JOIN: return "JOIN";
    default: return "OFFLINE";
    }
}

static bool has_rom(void *ui_ptr)
{
    TjeLauncher *ui = (TjeLauncher *)ui_ptr;
    return ui->rom.valid && ui->assets.ready && ui->cfg->rom_path[0];
}

static void adjust_focus(TjeLauncher *ui, int dir, bool activate)
{
    TjeConfig *cfg = ui->cfg;
    int f = ui->focus;
    if (f == F_SCALE) {
        cfg->scale_mode = (cfg->scale_mode + dir + TJE_SCALE_COUNT) % TJE_SCALE_COUNT;
    } else if (f == F_WIDE) {
        cfg->widescreen = activate ? !cfg->widescreen : (dir > 0);
    } else if (f == F_SIDE) {
        cfg->side_by_side_split = activate ? !cfg->side_by_side_split : (dir > 0);
    } else if (f == F_INTEGER) {
        cfg->integer_scale = activate ? !cfg->integer_scale : (dir > 0);
    } else if (f == F_VSYNC) {
        cfg->vsync = activate ? !cfg->vsync : (dir > 0);
    } else if (f == F_FULLSCREEN) {
        cfg->fullscreen = activate ? !cfg->fullscreen : (dir > 0);
    } else if (f == F_VOLUME) {
        cfg->volume += 0.05f * (float)dir;
        if (cfg->volume < 0.0f) cfg->volume = 0.0f;
        if (cfg->volume > 1.0f) cfg->volume = 1.0f;
    } else if (f == F_NET_MODE) {
        cfg->netplay_mode = (cfg->netplay_mode + dir + 3) % 3;
        if (cfg->netplay_mode < 0) cfg->netplay_mode = 0;
    } else if (f == F_NET_SPLIT) {
        cfg->netplay_split_screen = activate ? !cfg->netplay_split_screen : (dir > 0);
    }
}

static void begin_edit(TjeLauncher *ui, int field)
{
    ui->editing = true;
    ui->edit_field = field;
    ui->edit_buf[0] = 0;
    if (field == F_NET_IP)
        snprintf(ui->edit_buf, sizeof(ui->edit_buf), "%s", ui->cfg->netplay_ip);
    else if (field == F_NET_PORT)
        snprintf(ui->edit_buf, sizeof(ui->edit_buf), "%d", ui->cfg->netplay_port);
}

static void commit_edit(TjeLauncher *ui)
{
    if (!ui->editing)
        return;
    if (ui->edit_field == F_NET_IP) {
        if (ui->edit_buf[0])
            snprintf(ui->cfg->netplay_ip, sizeof(ui->cfg->netplay_ip), "%s", ui->edit_buf);
    } else if (ui->edit_field == F_NET_PORT) {
        int p = atoi(ui->edit_buf);
        if (p > 0 && p < 65536)
            ui->cfg->netplay_port = p;
    }
    ui->editing = false;
}

static void activate_control(TjeLauncher *ui, TjeLauncherEvent *out, bool is_click, float mx)
{
    TjeConfig *cfg = ui->cfg;
    int f = ui->focus;
    if (f == F_BROWSE) {
        open_browser(ui);
    } else if (f == F_CONTROLS) {
        tje_controls_ui_open(ui->controls);
    } else if (f == F_LAUNCH) {
        if (has_rom(ui)) {
            *out = TJE_LAUNCHER_LAUNCH;
        } else {
            ui->status_kind = 2;
            snprintf(ui->status_msg, sizeof(ui->status_msg), "Select a valid REV 00 or REV 02 ROM first.");
        }
    } else if (f == F_QUIT) {
        *out = TJE_LAUNCHER_QUIT;
    } else if (f == F_SCALE || f == F_NET_MODE) {
        if (is_click) {
            SDL_FRect l = ui->ctrl_left[f];
            adjust_focus(ui, mx < l.x + l.w ? -1 : 1, false);
        } else {
            adjust_focus(ui, 1, false);
        }
    } else if (f == F_VOLUME) {
        if (is_click) {
            SDL_FRect r = ui->ctrl_rect[F_VOLUME];
            float t = (mx - r.x) / r.w;
            if (t < 0.0f) t = 0.0f;
            if (t > 1.0f) t = 1.0f;
            cfg->volume = t;
        } else {
            adjust_focus(ui, 1, false);
        }
    } else if (f == F_WIDE || f == F_SIDE || f == F_INTEGER || f == F_VSYNC || f == F_FULLSCREEN ||
               f == F_NET_SPLIT) {
        if (is_click)
            adjust_focus(ui, 0, true);
        else
            adjust_focus(ui, 0, true);
    } else if (f == F_NET_IP || f == F_NET_PORT) {
        if (f == F_NET_IP && cfg->netplay_mode != TJE_NET_JOIN)
            return;
        if (f == F_NET_PORT && cfg->netplay_mode == TJE_NET_OFFLINE)
            return;
        begin_edit(ui, f);
    }
}

static int focus_order(const TjeLauncher *ui, int *order)
{
    int n = 0;
    order[n++] = F_BROWSE;
    order[n++] = F_SCALE;
    order[n++] = F_WIDE;
    order[n++] = F_SIDE;
    order[n++] = F_INTEGER;
    order[n++] = F_VSYNC;
    order[n++] = F_FULLSCREEN;
    order[n++] = F_CONTROLS;
    order[n++] = F_VOLUME;
    order[n++] = F_NET_MODE;
    order[n++] = F_NET_SPLIT;
    if (ui->cfg->netplay_mode == TJE_NET_JOIN)
        order[n++] = F_NET_IP;
    order[n++] = F_NET_PORT;
    order[n++] = F_LAUNCH;
    order[n++] = F_QUIT;
    return n;
}

static void move_focus(TjeLauncher *ui, int dir)
{
    int order[16];
    int n = focus_order(ui, order);
    int idx = 0;
    for (int i = 0; i < n; ++i)
        if (order[i] == ui->focus) { idx = i; break; }
    idx = (idx + dir + n) % n;
    ui->focus = order[idx];
}

static void browser_activate(TjeLauncher *ui, TjeLauncherEvent *out)
{
    if (ui->bsel == 0) {
        browser_go_up(ui);
        return;
    }
    int idx = ui->bsel - 1;
    if (idx < 0 || idx >= ui->nentries)
        return;
    BrowseEntry *e = &ui->entries[idx];
    if (e->is_dir) {
        char path[1600];
        join_path(path, sizeof(path), ui->browse_dir, e->name);
        browser_load_dir(ui, path);
        return;
    }
    char path[1600];
    join_path(path, sizeof(path), ui->browse_dir, e->name);
    snprintf(ui->pending_rom, sizeof(ui->pending_rom), "%s", path);
    snprintf(ui->cfg->browse_dir, sizeof(ui->cfg->browse_dir), "%s", ui->browse_dir);
    ui->browser_open = false;
    *out = TJE_LAUNCHER_ROM_SELECTED;
}

static void draw_key_value_row(SDL_Renderer *ren, float y, const char *label,
                               const char *value, bool focused, bool arrows)
{
    tje_ui_text(ren, 628, y + 6, label, 2.0f, focused ? C_YELLOW : C_TEXT, true);
    SDL_FRect val = { 996, y, 176, 30 };
    tje_ui_rect(ren, val.x, val.y, val.w, val.h, focused ? C_CTRL_FOCUS : C_CTRL);
    tje_ui_rect_outline(ren, val.x, val.y, val.w, val.h, focused ? C_YELLOW : C_BORDER, 2);
    tje_ui_text_center(ren, val.x + val.w * 0.5f, y + 7, value, 2.0f, focused ? C_YELLOW : C_TEXT, false);
    if (arrows) {
        SDL_FRect la = { 954, y, 34, 30 }, ra = { 1180, y, 34, 30 };
        tje_ui_rect(ren, la.x, la.y, la.w, la.h, focused ? C_CTRL_FOCUS : C_CTRL);
        tje_ui_rect(ren, ra.x, ra.y, ra.w, ra.h, focused ? C_CTRL_FOCUS : C_CTRL);
        tje_ui_rect_outline(ren, la.x, la.y, la.w, la.h, focused ? C_YELLOW : C_BORDER, 2);
        tje_ui_rect_outline(ren, ra.x, ra.y, ra.w, ra.h, focused ? C_YELLOW : C_BORDER, 2);
        tje_ui_text_center(ren, la.x + la.w * 0.5f, y + 7, "<", 2.0f, focused ? C_YELLOW : C_MUTED, false);
        tje_ui_text_center(ren, ra.x + ra.w * 0.5f, y + 7, ">", 2.0f, focused ? C_YELLOW : C_MUTED, false);
    }
}

static void draw_toggle_row(SDL_Renderer *ren, float y, const char *label, bool on, bool focused)
{
    tje_ui_text(ren, 628, y + 6, label, 2.0f, focused ? C_YELLOW : C_TEXT, true);
    SDL_FRect r = { 1094, y, 122, 30 };
    tje_ui_rect(ren, r.x, r.y, r.w, r.h, on ? (SDL_Color){ 24, 74, 64, 255 } : C_CTRL);
    tje_ui_rect_outline(ren, r.x, r.y, r.w, r.h, focused ? C_YELLOW : (on ? C_TEAL : C_BORDER), 2);
    tje_ui_text_center(ren, r.x + r.w * 0.5f, y + 7, on ? "ON" : "OFF", 2.0f,
                       on ? C_GREEN : C_MUTED, false);
}

static void draw_text_box(SDL_Renderer *ren, SDL_FRect r, const char *text, bool focused,
                          bool editing, bool enabled, double now)
{
    tje_ui_rect(ren, r.x, r.y, r.w, r.h, enabled ? (focused ? C_CTRL_FOCUS : C_CTRL) : (SDL_Color){ 20, 16, 42, 255 });
    tje_ui_rect_outline(ren, r.x, r.y, r.w, r.h,
                        focused ? C_YELLOW : (enabled ? C_BORDER : (SDL_Color){ 62, 54, 96, 255 }), 2);
    tje_ui_text(ren, r.x + 10, r.y + 7, text, 2.0f, enabled ? (focused ? C_YELLOW : C_TEXT) : C_DIM, false);
    if (editing && ((int)(now * 2.5) & 1)) {
        float w = tje_ui_text_width(text, 2.0f);
        tje_ui_rect(ren, r.x + 10 + w + 2, r.y + 6, 3, 18, C_YELLOW);
    }
}

static void draw_launcher_screen(TjeLauncher *ui, SDL_Renderer *ren, const TjeInput *input,
                                 double now, double dt)
{
    TjeConfig *cfg = ui->cfg;
    (void)dt;
    tje_ui_draw_background(ren);

    /* Decorative title block. */
    float pulse = 0.5f + 0.5f * (float)sin(now * 1.8);
    SDL_Color title_pink = { 255, (Uint8)(92 + 30 * pulse), 178, 255 };
    tje_ui_text(ren, 66, 52, "TOEJAM", 6.0f, title_pink, true);
    tje_ui_text(ren, 66, 112, "& EARL", 6.0f, C_YELLOW, true);
    tje_ui_rect(ren, 68, 180, 420, 4, C_PINK);
    tje_ui_text(ren, 68, 194, "RECOMPILED", 3.0f, C_TEAL, true);
    tje_ui_text(ren, 70, 230, "REV 02 NATIVE C REBUILD", 2.0f, C_MUTED, true);
    tje_ui_text(ren, 70, 252, "SDL3  /  CROSS-PLATFORM  /  OPEN SOURCE", 1.0f, C_DIM, true);

    /* Feature card */
    float fx = 56, fy = 292, fw = 512, fh = 384;
    tje_ui_panel(ren, fx, fy, fw, fh, (SDL_Color){ 14, 10, 34, 226 }, C_BORDER, C_PINK);
    tje_ui_text(ren, fx + 24, fy + 20, "FEATURES", 2.0f, C_YELLOW, true);
    tje_ui_rect(ren, fx + 24, fy + 44, fw - 48, 2, (SDL_Color){ 88, 68, 146, 255 });
    static const char *features[] = {
        "REV 02 CORE / REV 00 + REV 02 ROMS",
        "WIDESCREEN IN-GAME (52PX PER SIDE)",
        "SCALE2X / 3X / EAGLE / SHARP",
        "CRT SCANLINES / LCD PIXEL GRID",
        "SDL3 GAMEPADS + REMAPPABLE CONTROLS",
        "LOCKSTEP UDP NETPLAY (2P CO-OP)",
        "ASSETS EXTRACTED FROM YOUR ROM"
    };
    float ly = fy + 62;
    for (size_t i = 0; i < sizeof(features) / sizeof(features[0]); ++i) {
        tje_ui_rect(ren, fx + 26, ly + 5, 8, 8, (i & 1) ? C_TEAL : C_PINK);
        tje_ui_text(ren, fx + 44, ly, features[i], 1.6f, C_TEXT, true);
        ly += 26;
    }
    bool ctrl_focus = (ui->focus == F_CONTROLS);
    tje_ui_rect(ren, 80, 540, 464, 36, ctrl_focus ? (SDL_Color){ 96, 44, 120, 255 } : C_CTRL);
    tje_ui_rect_outline(ren, 80, 540, 464, 36, ctrl_focus ? C_YELLOW : C_BORDER, 2);
    tje_ui_text_center(ren, 80 + 232, 552, "CONTROLS...   VIEW / CHANGE BINDINGS", 1.5f,
                       ctrl_focus ? C_YELLOW : C_TEXT, true);
    tje_ui_rect(ren, fx + 24, fy + fh - 94, fw - 48, 2, (SDL_Color){ 88, 68, 146, 255 });
    char cinfo[256];
    int ncontrollers = input ? tje_input_controller_count(input) : 0;
    if (ncontrollers > 0) {
        const char *nm = tje_input_controller_name(input, 0);
        snprintf(cinfo, sizeof(cinfo), "CONTROLLER 1: %s%s", nm ? nm : "GAMEPAD",
                 ncontrollers > 1 ? " (+1)" : "");
    } else {
        snprintf(cinfo, sizeof(cinfo), "NO GAMEPAD DETECTED - KEYBOARD READY");
    }
    tje_ui_text(ren, fx + 24, fy + fh - 82, cinfo, 1.0f, ncontrollers ? C_GREEN : C_MUTED, true);
    tje_ui_text(ren, fx + 24, fy + fh - 62, "P1 WASD  C/V/B  ENTER   P2 IJKL  . / RSHIFT", 1.0f, C_MUTED, true);
    tje_ui_text(ren, fx + 24, fy + fh - 42, "F1 CONTROLS   F3 FPS   F11 FULLSCREEN   ESC MENU", 1.0f, C_MUTED, true);

    /* Main right panel */
    tje_ui_panel(ren, 604, 44, 636, 652, C_PANEL, C_BORDER, C_PINK);
    tje_ui_text(ren, 628, 64, "ROM IMAGE", 2.0f, C_PINK, true);
    SDL_FRect path_r = { 628, 84, 402, 40 };
    tje_ui_rect(ren, path_r.x, path_r.y, path_r.w, path_r.h, (SDL_Color){ 10, 8, 28, 255 });
    tje_ui_rect_outline(ren, path_r.x, path_r.y, path_r.w, path_r.h, C_BORDER, 2);
    char path_disp[512];
    if (cfg->rom_path[0]) {
        const char *base = strrchr(cfg->rom_path, '/');
        if (!base) base = strrchr(cfg->rom_path, '\\');
        base = base ? base + 1 : cfg->rom_path;
        size_t len = strlen(base);
        if (len > 23) {
            char tail[13];
            memcpy(tail, base + len - 11, 11);
            tail[11] = 0;
            snprintf(path_disp, sizeof(path_disp), "%.10s...%s", base, tail);
        } else {
            snprintf(path_disp, sizeof(path_disp), "%s", base);
        }
    } else {
        snprintf(path_disp, sizeof(path_disp), "No ROM selected...");
    }
    tje_ui_text(ren, 640, 96, path_disp, 2.0f, cfg->rom_path[0] ? C_TEXT : C_DIM, false);
    bool browse_focus = (ui->focus == F_BROWSE);
    tje_ui_rect(ren, 1044, 84, 172, 40, browse_focus ? (SDL_Color){ 96, 44, 120, 255 } : C_CTRL);
    tje_ui_rect_outline(ren, 1044, 84, 172, 40, browse_focus ? C_YELLOW : C_BORDER, 2);
    tje_ui_text_center(ren, 1044 + 86, 97, "BROWSE...", 2.0f, browse_focus ? C_YELLOW : C_TEXT, false);

    SDL_Color stc = ui->status_kind == 1 ? C_GREEN : (ui->status_kind == 2 ? C_RED : C_MUTED);
    tje_ui_text_wrap(ren, 628, 134, 588, ui->status_msg, 1.3f, stc, true, 3);
    tje_ui_rect(ren, 628, 178, 588, 2, (SDL_Color){ 88, 68, 146, 255 });

    tje_ui_text(ren, 628, 188, "OPTIONS", 2.0f, C_PINK, true);
    char valbuf[64];
    draw_key_value_row(ren, 208, "PIXEL SCALING", tje_scale_mode_name((TjeScaleMode)cfg->scale_mode),
                       ui->focus == F_SCALE, true);
    draw_toggle_row(ren, 239, "WIDESCREEN (IN-GAME)", cfg->widescreen, ui->focus == F_WIDE);
    draw_toggle_row(ren, 270, "SIDE-BY-SIDE SPLIT-SCREEN", cfg->side_by_side_split, ui->focus == F_SIDE);
    draw_toggle_row(ren, 301, "INTEGER SCALING", cfg->integer_scale, ui->focus == F_INTEGER);
    draw_toggle_row(ren, 332, "VSYNC", cfg->vsync, ui->focus == F_VSYNC);
    draw_toggle_row(ren, 363, "FULLSCREEN", cfg->fullscreen, ui->focus == F_FULLSCREEN);

    /* Volume slider */
    bool vf = ui->focus == F_VOLUME;
    tje_ui_text(ren, 628, 398, "VOLUME", 2.0f, vf ? C_YELLOW : C_TEXT, true);
    SDL_FRect sr = { 964, 392, 170, 30 };
    tje_ui_rect(ren, sr.x, sr.y + 10, sr.w, 10, (SDL_Color){ 34, 28, 72, 255 });
    tje_ui_rect(ren, sr.x, sr.y + 10, sr.w * cfg->volume, 10, vf ? C_YELLOW : C_PINK);
    float kx = sr.x + sr.w * cfg->volume;
    tje_ui_rect(ren, kx - 5, sr.y + 4, 10, 22, vf ? C_YELLOW : C_TEXT);
    tje_ui_rect_outline(ren, sr.x - 2, sr.y, sr.w + 4, 30, vf ? C_YELLOW : C_BORDER, 2);
    snprintf(valbuf, sizeof(valbuf), "%d%%", (int)(cfg->volume * 100.0f + 0.5f));
    tje_ui_text_right(ren, 1216, 398, valbuf, 2.0f, vf ? C_YELLOW : C_MUTED, true);

    tje_ui_rect(ren, 628, 432, 588, 2, (SDL_Color){ 88, 68, 146, 255 });
    tje_ui_text(ren, 628, 440, "NETPLAY (UDP CO-OP)", 2.0f, C_PINK, true);
    draw_key_value_row(ren, 460, "NETPLAY MODE", net_mode_name(cfg->netplay_mode),
                       ui->focus == F_NET_MODE, true);
    draw_toggle_row(ren, 492, "NETPLAY SPLIT-SCREEN", cfg->netplay_split_screen,
                    ui->focus == F_NET_SPLIT);

    bool net_enabled = cfg->netplay_mode != TJE_NET_OFFLINE;
    bool port_enabled = net_enabled;
    tje_ui_text(ren, 628, 530, "PORT", 2.0f,
                (ui->focus == F_NET_PORT && port_enabled) ? C_YELLOW : (port_enabled ? C_TEXT : C_DIM), true);
    char porttxt[32];
    if (ui->editing && ui->edit_field == F_NET_PORT)
        snprintf(porttxt, sizeof(porttxt), "%s", ui->edit_buf);
    else
        snprintf(porttxt, sizeof(porttxt), "%d", cfg->netplay_port);
    draw_text_box(ren, (SDL_FRect){ 1074, 524, 142, 30 }, porttxt,
                  ui->focus == F_NET_PORT && port_enabled, ui->editing && ui->edit_field == F_NET_PORT,
                  port_enabled, now);

    if (cfg->netplay_mode == TJE_NET_JOIN) {
        tje_ui_text(ren, 628, 562, "HOST IP", 2.0f,
                    ui->focus == F_NET_IP ? C_YELLOW : C_TEXT, true);
        char iptxt[64];
        if (ui->editing && ui->edit_field == F_NET_IP)
            snprintf(iptxt, sizeof(iptxt), "%s", ui->edit_buf);
        else
            snprintf(iptxt, sizeof(iptxt), "%s", cfg->netplay_ip);
        draw_text_box(ren, (SDL_FRect){ 952, 556, 264, 30 }, iptxt,
                      ui->focus == F_NET_IP, ui->editing && ui->edit_field == F_NET_IP, true, now);
    } else if (cfg->netplay_mode == TJE_NET_HOST) {
        tje_ui_text(ren, 628, 562, "PLAYER 2 JOINS YOUR IP ON THE PORT ABOVE", 1.4f, C_MUTED, true);
    } else {
        tje_ui_text(ren, 628, 562, "SELECT HOST OR JOIN TO PLAY CO-OP OVER UDP", 1.4f, C_DIM, true);
    }

    const char *nethint = "";
    if (cfg->netplay_mode == TJE_NET_HOST)
        nethint = "STARTS A FRESH GAME AND WAITS FOR PLAYER 2.";
    else if (cfg->netplay_mode == TJE_NET_JOIN)
        nethint = "CONNECTS TO THE HOST AND STARTS THE SAME FRAME.";
    else
        nethint = "OFFLINE PLAY - BOTH PLAYERS ON THIS MACHINE.";
    tje_ui_text(ren, 628, 596, nethint, 1.2f, C_MUTED, true);
    if (ui->editing)
        tje_ui_text(ren, 628, 608, "EDITING: TYPE VALUE, ENTER CONFIRM, ESC CANCEL", 1.2f, C_TEAL, true);

    /* Launch / quit buttons */
    bool launch_focus = (ui->focus == F_LAUNCH);
    bool can_launch = has_rom(ui);
    SDL_Color lfill = can_launch ? (SDL_Color){ 255, 86, 170, 255 } : (SDL_Color){ 66, 54, 98, 255 };
    if (launch_focus) lfill = can_launch ? (SDL_Color){ 255, 120, 190, 255 } : (SDL_Color){ 82, 68, 120, 255 };
    tje_ui_rect(ren, 628, 628, 356, 46, lfill);
    tje_ui_rect_outline(ren, 628, 628, 356, 46, launch_focus ? C_YELLOW : (can_launch ? C_TEXT : C_DIM), 3);
    tje_ui_text_center(ren, 628 + 178, 642, "LAUNCH GAME", 3.0f,
                       can_launch ? (SDL_Color){ 18, 10, 34, 255 } : C_DIM, false);
    bool quit_focus = (ui->focus == F_QUIT);
    tje_ui_rect(ren, 1000, 628, 216, 46, quit_focus ? C_CTRL_FOCUS : C_CTRL);
    tje_ui_rect_outline(ren, 1000, 628, 216, 46, quit_focus ? C_YELLOW : C_BORDER, 2);
    tje_ui_text_center(ren, 1000 + 108, 646, "QUIT", 2.0f, quit_focus ? C_YELLOW : C_TEXT, false);

    tje_ui_text(ren, 640, 700, "NO GAME ASSETS ARE INCLUDED - ASSETS ARE EXTRACTED FROM YOUR OWN ROM", 1.0f, C_DIM, true);
}

static void draw_help_overlay(SDL_Renderer *ren)
{
    tje_ui_dim(ren, 0.78f);
    float x = 180, y = 64, w = 920, h = 592;
    tje_ui_panel(ren, x, y, w, h, (SDL_Color){ 16, 12, 40, 248 }, C_BORDER, C_YELLOW);
    tje_ui_text_center(ren, 640, y + 24, "CONTROLS & FEATURES", 3.0f, C_YELLOW, true);
    const char *lines[] = {
        "CONTROLS SCREEN (LAUNCHER BUTTON OR PAUSE MENU ROW)",
        "  VIEW AND REBIND PLAYER 1 / PLAYER 2 KEYBOARD KEYS AND GAMEPAD",
        "  BUTTONS. SELECT A BINDING, PRESS ENTER / CLICK, THEN PRESS THE",
        "  NEW KEY OR GAMEPAD BUTTON. ESC CANCELS A CAPTURE.",
        "",
        "DEFAULTS (RESETTABLE FROM THE CONTROLS SCREEN)",
        "  PLAYER 1: W/A/S/D MOVE  C = A   V = B   B = C   ENTER = START",
        "  PLAYER 2: I/J/K/L MOVE  . = A   / = B   R SHIFT = C  L SHIFT = START",
        "  GAMEPAD: D-PAD MOVE  WEST = A  SOUTH = B  EAST = C  START = START",
        "  LEFT STICK ALWAYS MOVES (NOT REBINDABLE).",
        "  UI NAVIGATION: ARROWS / MOUSE / D-PAD, ENTER / SOUTH CONFIRM,",
        "  ESC / BACK CANCEL.",
        "",
        "IN-GAME HOTKEYS (FIXED)",
        "  ESC / BACK: PAUSE MENU      F12: SCREENSHOT",
        "  F5: SAVE STATE              F9: LOAD STATE",
        "  F11: FULLSCREEN            F3: FPS COUNTER",
        "  F1: THIS HELP               CTRL+Q: QUIT",
        "",
        "NETPLAY",
        "  HOST: SELECT HOST, CHOOSE PORT, LAUNCH, SHARE YOUR IP.",
        "  JOIN: SELECT JOIN, ENTER HOST IP + PORT, LAUNCH.",
        "  BOTH PLAYERS NEED THE SAME ROM REVISION. INPUTS ARE SENT EACH",
        "  FRAME WITH ROLLBACK; NO RAM HASH OR STATE TRANSFER IS SENT."
    };
    float ly = y + 82;
    for (size_t i = 0; i < sizeof(lines) / sizeof(lines[0]); ++i) {
        SDL_Color c = C_TEXT;
        if (lines[i][0] && lines[i][1] != ' ')
            c = C_TEAL;
        else if (lines[i][0] == ' ' && lines[i][1] == ' ')
            c = C_MUTED;
        tje_ui_text(ren, x + 38, ly, lines[i], 1.6f, c, true);
        ly += 18;
    }
    tje_ui_text_center(ren, 640, y + h - 34, "PRESS F1 OR ESC TO CLOSE", 1.6f, C_PINK, true);
}

static void draw_browser(TjeLauncher *ui, SDL_Renderer *ren)
{
    tje_ui_dim(ren, 0.78f);
    SDL_FRect p = ui->browser_panel;
    tje_ui_panel(ren, p.x, p.y, p.w, p.h, (SDL_Color){ 15, 11, 38, 249 }, C_BORDER, C_TEAL);
    tje_ui_text_center(ren, 640, p.y + 22, "SELECT ROM FILE", 3.0f, C_YELLOW, true);
    tje_ui_text(ren, p.x + 28, p.y + 68, ui->browse_dir, 1.6f, C_TEAL, true);
    tje_ui_text_right(ren, p.x + p.w - 28, p.y + 68, "REV 00 OR REV 02 REQUIRED", 1.2f, C_MUTED, true);

    SDL_FRect l = ui->browser_list;
    tje_ui_rect(ren, l.x, l.y, l.w, l.h, (SDL_Color){ 10, 8, 28, 255 });
    tje_ui_rect_outline(ren, l.x, l.y, l.w, l.h, C_BORDER, 2);
    const float row_h = 28.0f;
    int visible = (int)(l.h / row_h) - 1;
    if (visible < 1) visible = 1;
    if (ui->bsel < ui->bscroll) ui->bscroll = ui->bsel;
    if (ui->bsel >= ui->bscroll + visible) ui->bscroll = ui->bsel - visible + 1;
    int total = 1 + ui->nentries;
    for (int row = 0; row < visible; ++row) {
        int idx = ui->bscroll + row;
        if (idx >= total) break;
        float ry = l.y + 6 + row * row_h;
        bool sel = idx == ui->bsel;
        if (sel)
            tje_ui_rect(ren, l.x + 4, ry - 2, l.w - 8, row_h - 1, (SDL_Color){ 74, 44, 122, 255 });
        char line[600];
        SDL_Color c = C_TEXT;
        if (idx == 0) {
            snprintf(line, sizeof(line), "[..]  PARENT DIRECTORY");
            c = C_TEAL;
        } else {
            BrowseEntry *e = &ui->entries[idx - 1];
            if (e->is_dir) {
                snprintf(line, sizeof(line), "[DIR]  %s", e->name);
                c = C_TEAL;
            } else {
                snprintf(line, sizeof(line), "       %s", e->name);
                if (e->rom_candidate) {
                    c = sel ? C_YELLOW : C_GREEN;
                } else {
                    c = C_DIM;
                }
            }
        }
        tje_ui_text(ren, l.x + 16, ry + 5, line, 1.6f, sel ? C_YELLOW : c, true);
        if (idx > 0 && !ui->entries[idx - 1].is_dir && ui->entries[idx - 1].rom_candidate) {
            char sz[32];
            snprintf(sz, sizeof(sz), "%llu KB", (unsigned long long)(ui->entries[idx - 1].size / 1024));
            tje_ui_text_right(ren, l.x + l.w - 18, ry + 5, sz, 1.4f, sel ? C_YELLOW : C_MUTED, true);
        }
    }
    /* Scrollbar */
    if (total > visible) {
        float track_h = l.h - 16;
        float thumb_h = track_h * (float)visible / (float)total;
        if (thumb_h < 24) thumb_h = 24;
        float max_scroll = (float)(total - visible);
        float t = max_scroll > 0 ? (float)ui->bscroll / max_scroll : 0.0f;
        float ty = l.y + 8 + t * (track_h - thumb_h);
        tje_ui_rect(ren, l.x + l.w - 10, l.y + 8, 5, track_h, (SDL_Color){ 44, 36, 84, 255 });
        tje_ui_rect(ren, l.x + l.w - 10, ty, 5, thumb_h, C_PINK);
    }
    tje_ui_text(ren, p.x + 28, p.y + p.h - 56,
                "ARROWS/MOUSE SELECT  ENTER OPEN/CHOOSE  BACKSPACE UP  ESC CANCEL", 1.4f, C_MUTED, true);
    tje_ui_text_right(ren, p.x + p.w - 28, p.y + p.h - 30, "GREEN = ROM CANDIDATE", 1.2f, C_GREEN, true);
}

static void update_browser(TjeLauncher *ui, const TjeUiEvents *ev, const TjeInput *input,
                           float mx, float my, TjeLauncherEvent *out)
{
    (void)input;
    int total = 1 + ui->nentries;
    const float row_h = 28.0f;
    int visible = (int)(ui->browser_list.h / row_h) - 1;
    if (visible < 1) visible = 1;

    if (ev->escape || ev->cancel) {
        if (!ev->escape && ev->cancel) { /* cancel on B closes */ }
        ui->browser_open = false;
        return;
    }
    if (ev->backspace) {
        browser_go_up(ui);
        return;
    }
    if (ev->up) { if (ui->bsel > 0) ui->bsel--; }
    if (ev->down) { if (ui->bsel < total - 1) ui->bsel++; }
    if (ev->tab_next) { if (ui->bsel < total - 1) ui->bsel++; }
    if (ev->tab_prev) { if (ui->bsel > 0) ui->bsel--; }
    if (ev->wheel_up) { ui->bsel -= 3; if (ui->bsel < 0) ui->bsel = 0; }
    if (ev->wheel_down) { ui->bsel += 3; if (ui->bsel >= total) ui->bsel = total - 1; }
    if (ev->confirm) {
        browser_activate(ui, out);
        return;
    }
    SDL_FRect l = ui->browser_list;
    if (tje_ui_hit(mx, my, l.x, l.y, l.w, l.h)) {
        int row = (int)((my - (l.y + 6)) / row_h);
        int idx = ui->bscroll + row;
        if (row >= 0 && row < visible && idx >= 0 && idx < total) {
            if (ev->mouse_clicked) {
                if (idx == ui->bsel) {
                    ui->bsel = idx;
                    browser_activate(ui, out);
                    return;
                }
                ui->bsel = idx;
            }
        }
    }
}

static void update_launcher(TjeLauncher *ui, const TjeUiEvents *ev, const TjeInput *input,
                            float mx, float my, double now, TjeLauncherEvent *out)
{
    (void)now;
    TjeConfig *cfg = ui->cfg;
    build_layout(ui);

    if (tje_controls_ui_is_open(ui->controls)) {
        tje_controls_ui_update(ui->controls, ev, mx, my, now, 0.0);
        return;
    }

    if (ui->help_open) {
        if (ev->escape || ev->cancel || ev->confirm || ev->help_toggle || ev->mouse_clicked)
            ui->help_open = false;
        return;
    }
    if (ui->browser_open) {
        update_browser(ui, ev, input, mx, my, out);
        return;
    }
    if (ev->help_toggle) {
        ui->help_open = true;
        return;
    }
    if (ev->fullscreen_toggle) {
        cfg->fullscreen = !cfg->fullscreen;
        return;
    }
    if (ev->wheel_up) move_focus(ui, -1);
    if (ev->wheel_down) move_focus(ui, 1);

    if (ui->editing) {
        if (ev->text_changed) {
            size_t cur = strlen(ui->edit_buf);
            size_t add = strlen(ev->text);
            if (cur + add >= sizeof(ui->edit_buf))
                add = sizeof(ui->edit_buf) - 1 - cur;
            if (ui->edit_field == F_NET_PORT) {
                /* only digits, max 5 */
                for (size_t i = 0; i < add; ++i) {
                    char c = ev->text[i];
                    if (c >= '0' && c <= '9' && strlen(ui->edit_buf) < 5) {
                        size_t l = strlen(ui->edit_buf);
                        ui->edit_buf[l] = c;
                        ui->edit_buf[l + 1] = 0;
                    }
                }
            } else {
                for (size_t i = 0; i < add; ++i) {
                    char c = ev->text[i];
                    if ((c >= '0' && c <= '9') || c == '.' || c == ':' || c == '-') {
                        size_t l = strlen(ui->edit_buf);
                        if (l + 1 < sizeof(ui->edit_buf)) {
                            ui->edit_buf[l] = c;
                            ui->edit_buf[l + 1] = 0;
                        }
                    }
                }
            }
        }
        if (ev->backspace) {
            size_t l = strlen(ui->edit_buf);
            if (l > 0) ui->edit_buf[l - 1] = 0;
        }
        if (ev->confirm) {
            commit_edit(ui);
        } else if (ev->escape || ev->cancel) {
            ui->editing = false;
        }
        if (ev->mouse_clicked) {
            /* Clicking another control commits and then processes that click. */
            commit_edit(ui);
        } else {
            return;
        }
    }

    if (ev->up || ev->tab_prev) move_focus(ui, -1);
    if (ev->down || ev->tab_next) move_focus(ui, 1);
    if (ev->left) adjust_focus(ui, -1, false);
    if (ev->right) adjust_focus(ui, 1, false);
    if (ev->confirm && !ui->editing) activate_control(ui, out, false, 0.0f);

    /* Mouse hover focus */
    if (ev->mouse_moved || ev->mouse_clicked) {
        for (int i = 0; i < F_COUNT; ++i) {
            if (i == F_NET_IP && cfg->netplay_mode != TJE_NET_JOIN) continue;
            if (i == F_NET_PORT && cfg->netplay_mode == TJE_NET_OFFLINE) continue;
            SDL_FRect r = ui->ctrl_rect[i];
            if (r.w <= 0) continue;
            if (tje_ui_hit(mx, my, r.x, r.y, r.w, r.h)) {
                if (ev->mouse_moved && !ev->mouse_clicked)
                    ui->focus = i;
                if (ev->mouse_clicked) {
                    ui->focus = i;
                    activate_control(ui, out, true, mx);
                }
                break;
            }
        }
    }
    /* Volume slider drag while mouse down */
    if (ev->mouse_down) {
        SDL_FRect sr = ui->ctrl_rect[F_VOLUME];
        if (tje_ui_hit(mx, my, sr.x - 6, sr.y, sr.w + 12, sr.h)) {
            ui->focus = F_VOLUME;
            float t = (mx - sr.x) / sr.w;
            if (t < 0) t = 0;
            if (t > 1) t = 1;
            cfg->volume = t;
        }
    }
}

TjeLauncherEvent tje_launcher_frame(TjeLauncher *ui, SDL_Renderer *ren,
                                    int win_logical_w, int win_logical_h,
                                    const TjeUiEvents *ev, const TjeInput *input,
                                    double now, double dt)
{
    TjeLauncherEvent out = TJE_LAUNCHER_NONE;
    float mx = 0, my = 0;
    if (win_logical_w > 0 && win_logical_h > 0) {
        mx = ev->mouse_x * 1280.0f / (float)win_logical_w;
        my = ev->mouse_y * 720.0f / (float)win_logical_h;
    }
    TjeUiEvents local = *ev;
    update_launcher(ui, &local, input, mx, my, now, &out);
    if (out == TJE_LAUNCHER_NONE)
        draw_launcher_screen(ui, ren, input, now, dt);
    else
        draw_launcher_screen(ui, ren, input, now, dt);
    if (ui->browser_open)
        draw_browser(ui, ren);
    if (ui->help_open)
        draw_help_overlay(ren);
    if (tje_controls_ui_is_open(ui->controls))
        tje_controls_ui_draw(ui->controls, ren, now);
    return out;
}
