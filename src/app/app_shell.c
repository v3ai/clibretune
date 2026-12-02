/* app_shell.c - menus, sidebar, tabs, status bar, welcome screen, main loop.
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "app.h"
#include "app_ext.h"
#include "feat.h"
#include "app_ttyshot.h"
#include "app_icon.h"
#include "iniext.h"
#include "search_index.h"


static const char *const theme_names[] = { "dark", "light", "midnight", "carbon", "synthwave",
                                           "solarized", "nord", "dracula", "highcontrast" };
#define N_THEMES 9

static void clean_label(char *dst, size_t cap, const char *src)
{
    size_t n = 0;
    if (src == NULL) { src = ""; }
    while (*src != '\0' && n + 1 < cap) {
        if (*src == '&' && src[1] != '&' && src[1] != '\0') { src++; continue; }
        dst[n++] = *src++;
    }
    dst[n] = '\0';
}

static lt_bool icontains(const char *hay, const char *needle)
{
    size_t n = strlen(needle), h, i;
    if (hay == NULL) { return LT_FALSE; }
    h = strlen(hay);
    if (n == 0) { return LT_TRUE; }
    for (i = 0; i + n <= h; i++) {
        if (lt_strnicmp(hay + i, needle, n) == 0) { return LT_TRUE; }
    }
    return LT_FALSE;
}

/* ------------------------------------------------------------------ */
/* File > Connect: the project's saved port when it has one, otherwise the Connect ECU wizard
 * (finds the ECU, picks its definition, opens or creates its project). On the start screen it
 * is the "Connect to my ECU" button: an ECU used before opens its project and connects. */
static void sw_wizard(lt_app *app, const char *arg)
{
    LT_UNUSED(arg);
    (void)lt_app_dialog_push(app, "connect_wizard", "", "Connect ECU");
}

static const char *saved_port(const lt_app *app)
{
    const char *p = app->has_project ? app->project.cfg.conn.port : NULL;
    return p != NULL && p[0] != '\0' ? p : NULL;
}

void lt_app_connect(lt_app *app)
{
    const char *port = saved_port(app);
    if (app->conn == LT_APP_ONLINE || app->conn == LT_APP_DEMO) { return; }
    if (app->ini == NULL) { lt_feat_devices_connect(app); return; }
    if (port != NULL) {
        long baud = app->project.cfg.conn.baud_rate > 0 ? (long)app->project.cfg.conn.baud_rate
                                                         : (long)app->settings.baud;
        /* the saved port is gone or silent: the settings list the ports there are now */
        if (lt_app_connect_serial(app, port, baud) != 0) { (void)lt_app_connect_dialog(app); }
        return;
    }
    lt_feat_guard_switch(app, sw_wizard, "");      /* the wizard may open another project */
}

/* tooltip of the toolbar's connect button (English: lt_hk_tip translates) */
static const char *connect_tip(const lt_app *app)
{
    if (saved_port(app) != NULL) { return "Connect (saved port)"; }
    return app->ini == NULL ? "Connect to my ECU" : "Connect: find the ECU (Connect ECU wizard)";
}

/* ------------------------------------------------------------------ */
/* toolbar                                                             */
static void app_toolbar(lt_app *app)
{
    lt_ui *ui = app->ui;
    const lt_theme *t = lt_ui_theme(ui);
    int has = app->ini != NULL;
    int online = (app->conn == LT_APP_ONLINE || app->conn == LT_APP_DEMO);
    int rec = app->rec != NULL && lt_rec_is_recording(app->rec);
    int burn = lt_app_can_burn(app) ? 1 : 0;
    int cell = lt_ui_cell_mode(ui);
    lt_ui_toolbar_begin(ui);
    lt_ui_push_id(ui, "toolbar");
    if (cell) {
        /* tty: the same actions as a text row */
        if (lt_ui_button_ex(ui, lt_tr("Open"), LT_UI_BTN_FLAT)) {
            lt_app_file_dialog(app, LT_APP_FD_OPEN_PROJECT, LT_UI_FILE_OPEN, NULL, "project.json",
                               "Project|project.json|All files|*");
        }
        if (has && lt_ui_button_ex(ui, lt_tr("Save"), LT_UI_BTN_FLAT)) { lt_app_save_tune(app); }
        if (has && lt_ui_button_ex(ui, burn ? "Burn" : "Burn##x", burn ? LT_UI_BTN_FLAT : LT_UI_BTN_DISABLED) && burn) {
            app->burn_open = 1;
        }
        lt_ui_pop_id(ui);
        lt_ui_toolbar_end(ui);
        return;
    }
    if (lt_ui_icon_button(ui, LT_UI_LUCIDE(LT_ICON_FOLDER_OPEN), lt_tr("Open project"),  0)) {
        lt_app_file_dialog(app, LT_APP_FD_OPEN_PROJECT, LT_UI_FILE_OPEN, NULL, "project.json",
                           "Project|project.json|All files|*");
    }
    if (lt_ui_icon_button(ui, LT_UI_LUCIDE(LT_ICON_SAVE), lt_hk_tip(app, "Save tune", "file.save"), has ? 0 : LT_UI_BTN_DISABLED) && has) {
        lt_app_save_tune(app);
    }
    if (lt_ui_icon_button(ui, LT_UI_LUCIDE(LT_ICON_FLAME), burn ? lt_hk_tip(app, "Burn to ECU", "file.burn") : lt_tr("Nothing to burn"),
                          burn ? LT_UI_BTN_DANGER : LT_UI_BTN_DISABLED) && burn) {
        app->burn_open = 1;
    }
    lt_ui_toolbar_separator(ui);
    if (lt_ui_icon_button(ui, LT_UI_LUCIDE(online ? LT_ICON_UNPLUG : LT_ICON_PLUG_ZAP),
                          online ? lt_hk_tip(app, "Disconnect", "conn.disconnect") :
                              lt_hk_tip(app, connect_tip(app), "conn.connect"),
                          online ? LT_UI_BTN_SELECTED : 0)) {
        if (online) { lt_feat_guard_disconnect(app); } else { lt_app_connect(app); }
    }
    if (lt_ui_icon_button(ui, LT_UI_LUCIDE(LT_ICON_LAYOUT_DASHBOARD), lt_hk_tip(app, "Dashboard", "view.dashboard"), has ? 0 : LT_UI_BTN_DISABLED) && has) {
        lt_app_dashboard_tab_open(app);
    }
    if (lt_ui_icon_button(ui, LT_UI_LUCIDE(LT_ICON_WAND_SPARKLES), lt_hk_tip(app, "AutoTune", "tools.autotune"), has ? 0 : LT_UI_BTN_DISABLED) && has) {
        lt_app_autotune_open(app);
    }
    lt_ui_toolbar_separator(ui);
    if (lt_ui_icon_button(ui, LT_UI_LUCIDE(rec ? LT_ICON_CIRCLE_STOP : LT_ICON_CIRCLE),
                          lt_hk_tip(app, rec ? "Stop data logging" : "Start data logging", "tools.log"),
                          has ? (rec ? LT_UI_BTN_DANGER : 0) : LT_UI_BTN_DISABLED) && has) {
        lt_app_log_toggle(app);
    }
    lt_ui_toolbar_separator(ui);
    if (lt_ui_icon_button(ui, LT_UI_LUCIDE(LT_ICON_SETTINGS), lt_hk_tip(app, "Settings", "app.settings"), 0)) { lt_app_settings_dialog(app); }
    lt_ui_pop_id(ui);
    lt_ui_toolbar_end(ui);
    LT_UNUSED(t);
}

/* ------------------------------------------------------------------ */
/* sidebar node icons: label keyword rules (same table as stock LibreTune,
 * first match wins). Pattern syntax: "|" separates alternatives, a leading
 * "=" means the whole label, a leading "~" means a whole word. */
typedef struct node_rule { const char *pat; int icon; } node_rule;
static const node_rule node_rules[] = {
    { "=setup", LT_ICON_WRENCH }, { "=fuel", LT_ICON_DROPLET }, { "=ignition", LT_ICON_FLAME },
    { "=cranking", LT_ICON_CIRCLE_PLAY }, { "=idle", LT_ICON_WIND },
    { "=advanced", LT_ICON_SETTINGS_2 }, { "=sensor|=sensors", LT_ICON_RADIO },
    { "=can bus|=can-bus|=canbus", LT_ICON_NETWORK }, { "=controller", LT_ICON_CPU },
    { "=expert/extra|=expert / extra|=expert extra", LT_ICON_PUZZLE },
    { "=help|=about", LT_ICON_CIRCLE_HELP }, { "=diagnostics|=diagnostic", LT_ICON_STETHOSCOPE },
    { "=tools|=tool", LT_ICON_WRENCH }, { "=tables|=table", LT_ICON_TABLE_2 },
    { "=curves|=curve|=graphs|=graph", LT_ICON_TRENDING_UP },
    { "vehicle info", LT_ICON_CAR },
    { "limits and protection|limits & protection|limit and protection", LT_ICON_SHIELD_ALERT },
    { "misfire", LT_ICON_TRIANGLE_ALERT }, { "vr sensor|reluctance", LT_ICON_ACTIVITY },
    { "odd fire", LT_ICON_GIT_BRANCH }, { "firing order", LT_ICON_LIST_ORDERED },
    { "~cam|camshaft", LT_ICON_DISC_3 }, { "~crank|crankshaft", LT_ICON_CIRCLE_DOT },
    { "~trigger", LT_ICON_ZAP }, { "battery|alternator", LT_ICON_BATTERY_CHARGING },
    { "key input|immobilizer|immobiliser", LT_ICON_KEY_ROUND },
    { "sd card|sd-card|sdcard", LT_ICON_MEMORY_STICK },
    { "data log|datalog|logging|~log", LT_ICON_SCROLL_TEXT },
    { "standard output", LT_ICON_PLUG }, { "programmable port|programmable output", LT_ICON_TOGGLE_LEFT },
    { "fans and water|fan & water|fans & water|fan and water|~fan|~fans", LT_ICON_FAN },
    { "water pump|~pump", LT_ICON_DROPLETS }, { "tach", LT_ICON_GAUGE }, { "speedo", LT_ICON_ROUTE },
    { "air condition|~ac|a/c", LT_ICON_SNOWFLAKE }, { "status led|~led|~leds", LT_ICON_LIGHTBULB },
    { "check engine|~mil", LT_ICON_CIRCLE_ALERT }, { "boost", LT_ICON_GAUGE },
    { "injector", LT_ICON_DROPLET }, { "afr|lambda|wideband|~o2|oxygen", LT_ICON_WAVES },
    { "knock", LT_ICON_TRIANGLE_ALERT }, { "spark|dwell|coil", LT_ICON_ZAP },
    { "throttle|~tps", LT_ICON_GAUGE }, { "~map|manifold pressure", LT_ICON_GAUGE },
    { "coolant|~clt", LT_ICON_THERMOMETER }, { "~iat|intake air temp", LT_ICON_THERMOMETER },
    { "~oil", LT_ICON_DROPLET },
    { "warm-up|warmup|warm up|~wue|~ase|cold start", LT_ICON_THERMOMETER },
    { "accel enrich|acceleration enrich|accel. enrich", LT_ICON_TRENDING_UP },
    { "launch control", LT_ICON_ROCKET },
    { "flat shift|shift cut|shift light", LT_ICON_ARROW_UP_DOWN }, { "nitrous", LT_ICON_FLAME },
    { "staging", LT_ICON_LAYERS }, { "~vvt", LT_ICON_DISC_3 }, { "wizard", LT_ICON_SPARKLES },
    { "communication|serial|usb", LT_ICON_USB }, { "board|pinout|wiring", LT_ICON_CIRCUIT_BOARD },
    { "security", LT_ICON_SHIELD_CHECK }, { "~custom", LT_ICON_SLIDERS_HORIZONTAL },
    { "warning|alarm", LT_ICON_TRIANGLE_ALERT }
};

static int word_char(char c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
}

/* does one alternative (len bytes at alt) match label? */
static int alt_match(const char *label, const char *alt, size_t len)
{
    size_t ll = strlen(label), i;
    int exact = 0, word = 0;
    if (len > 0 && alt[0] == '=') { exact = 1; alt++; len--; }
    else if (len > 0 && alt[0] == '~') { word = 1; alt++; len--; }
    if (len == 0) { return 0; }
    if (exact) { return ll == len && lt_strnicmp(label, alt, len) == 0; }
    for (i = 0; i + len <= ll; i++) {
        if (lt_strnicmp(label + i, alt, len) != 0) { continue; }
        if (word && ((i > 0 && word_char(label[i - 1])) || (i + len < ll && word_char(label[i + len])))) { continue; }
        return 1;
    }
    return 0;
}

enum { NODE_FOLDER = 0, NODE_TABLE, NODE_DIALOG, NODE_DASH, NODE_LOG, NODE_HELP };

/* icon of the first node_rules pattern matching label (0: none) */
static int rule_icon(const char *label)
{
    size_t i;
    for (i = 0; i < sizeof(node_rules) / sizeof(node_rules[0]); i++) {
        const char *p = node_rules[i].pat;
        while (*p != '\0') {
            const char *e = strchr(p, '|');
            size_t len = e != NULL ? (size_t)(e - p) : strlen(p);
            if (alt_match(label, p, len)) { return node_rules[i].icon; }
            if (e == NULL) { break; }
            p = e + 1;
        }
    }
    return 0;
}

/* rule_icon is ~100 substring searches; the sidebar asks for every visible item every frame,
 * so results are remembered per label (direct-mapped by hash; longer labels are not cached) */
#define ICON_CACHE_N 256
#define ICON_CACHE_LEN 48
typedef struct icon_cache_ent {
    char label[ICON_CACHE_LEN];
    int icon;
} icon_cache_ent;
static icon_cache_ent g_icon_cache[ICON_CACHE_N];

static int rule_icon_cached(const char *label)
{
    size_t n = strlen(label), i;
    lt_u32 h = 2166136261UL;
    icon_cache_ent *e;
    if (n == 0 || n >= ICON_CACHE_LEN) { return rule_icon(label); }
    for (i = 0; i < n; i++) { h = ((h ^ (lt_u32)(unsigned char)label[i]) * 16777619UL) & LT_U32_MASK; }
    e = &g_icon_cache[h % ICON_CACHE_N];
    if (strcmp(e->label, label) != 0) {
        lt_strlcpy(e->label, label, sizeof(e->label));
        e->icon = rule_icon(label);
    }
    return e->icon;
}

static int node_icon(const char *label, int type, lt_color *col, const lt_theme *t)
{
    int icon = rule_icon_cached(label);
    switch (type) {
    case NODE_FOLDER: *col = t->warning; if (icon == 0) { icon = LT_ICON_FOLDER; } break;
    case NODE_TABLE: *col = t->info; if (icon == 0) { icon = LT_ICON_TABLE_2; } break;
    case NODE_DASH: *col = t->accent; if (icon == 0) { icon = LT_ICON_GAUGE; } break;
    case NODE_LOG: *col = t->text2; if (icon == 0) { icon = LT_ICON_SCROLL_TEXT; } break;
    case NODE_HELP: *col = t->primary; if (icon == 0) { icon = LT_ICON_CIRCLE_HELP; } break;
    default: *col = t->success; if (icon == 0) { icon = LT_ICON_SETTINGS_2; } break;
    }
    return icon;
}

static int tab_icon(const char *kind)
{
    if (strcmp(kind, "table") == 0) { return LT_ICON_TABLE_2; }
    if (strcmp(kind, "curve") == 0) { return LT_ICON_TRENDING_UP; }
    if (strcmp(kind, "dashboard") == 0) { return LT_ICON_GAUGE; }
    if (strncmp(kind, "datalog", 7) == 0) { return LT_ICON_SCROLL_TEXT; }
    if (strcmp(kind, "autotune") == 0) { return LT_ICON_WAND_SPARKLES; }
    if (strcmp(kind, "special") == 0) { return LT_ICON_ACTIVITY; }
    if (strcmp(kind, "manual") == 0) { return LT_ICON_BOOK_OPEN; }
    return LT_ICON_SETTINGS_2;
}

/* ------------------------------------------------------------------ */
/* file dialog                                                         */
const char *lt_app_file_result(lt_app *app, int purpose)
{
    if (app->fd_ready == purpose && purpose != LT_APP_FD_NONE) {
        app->fd_ready = LT_APP_FD_NONE;
        return app->fd.path;
    }
    return NULL;
}

static char *dir_of(const char *path)
{
    char *d = lt_strdup(path);
    char *sl = strrchr(d, '/');
    if (sl == NULL) { sl = strrchr(d, '\\'); }
    if (sl != NULL) { *sl = '\0'; } else { lt_strlcpy(d, ".", 2); }
    return d;
}

/* what may replace the open project, run through lt_feat_guard_switch (asks first when changes
 * would be lost) */
static void sw_open(lt_app *app, const char *dir) { (void)lt_app_open_project(app, dir); }
static void sw_import(lt_app *app, const char *path) { lt_feat_import_ts_wizard(app, path); }
static void sw_demo(lt_app *app, const char *arg) { LT_UNUSED(arg); (void)lt_app_start_demo(app, NULL); }
static void sw_new(lt_app *app, const char *arg) { LT_UNUSED(arg); (void)lt_app_new_project_dialog(app); }

static void file_dialog_frame(lt_app *app)
{
    int res;
    const char *title = "Choose file";
    if (!app->fd.open) { return; }
    switch (app->fd_purpose) {
    case LT_APP_FD_LOAD_TUNE: title = "Load tune"; break;
    case LT_APP_FD_SAVE_TUNE: title = "Save tune as"; break;
    case LT_APP_FD_OPEN_INI_DEMO: title = "Choose ECU definition (INI) for demo mode"; break;
    case LT_APP_FD_NEW_PROJECT_INI: title = "Choose ECU definition (INI)"; break;
    case LT_APP_FD_IMPORT_TS: title = "Pick any file inside the TunerStudio project"; break;
    case LT_APP_FD_OPEN_PROJECT: title = "Pick project.json of the project"; break;
    default: break;
    }
    res = lt_ui_file_dialog(app->ui, &app->fd, title);
    if (res != 1) { return; }
    switch (app->fd_purpose) {
    case LT_APP_FD_LOAD_TUNE: (void)lt_feat_load_tune_checked(app, app->fd.path); break;
    case LT_APP_FD_SAVE_TUNE: lt_app_save_tune_as(app, app->fd.path); break;
    case LT_APP_FD_OPEN_INI_DEMO: lt_app_start_demo(app, app->fd.path); break;
    case LT_APP_FD_IMPORT_TS:
    case LT_APP_FD_OPEN_PROJECT: {
        char *d = dir_of(app->fd.path);
        if (app->fd_purpose == LT_APP_FD_IMPORT_TS) { lt_feat_guard_switch(app, sw_import, app->fd.path); }
        else { lt_feat_guard_switch(app, sw_open, d); }
        lt_free(d);
        break;
    }
    default: app->fd_ready = app->fd_purpose; break;
    }
}

/* ------------------------------------------------------------------ */
/* menus                                                               */
static lt_bool env_test(lt_app *app, const char *cond)
{
    if (cond == NULL || cond[0] == '\0') { return LT_TRUE; }
    return lt_expr_cache_test(&app->expr, cond, &app->varenv.env);
}

static void ini_items(lt_app *app, lt_ini_menu_item *const *items, size_t n)
{
    size_t i;
    char lab[160];
    for (i = 0; i < n; i++) {
        const lt_ini_menu_item *it = items[i];
        int flags;
        if (it->kind == LT_MENU_SEPARATOR ||
            (it->target != NULL && strcmp(it->target, "std_separator") == 0)) {
            lt_ui_menu_separator(app->ui);
            continue;
        }
        if (!env_test(app, it->vis_cond)) { continue; }
        flags = env_test(app, it->en_cond) ? 0 : LT_UI_MENU_DISABLED;
        clean_label(lab, sizeof(lab), it->label != NULL ? it->label : it->target);
        if (it->kind == LT_MENU_SUBMENU) {
            if (lt_ui_submenu_begin(app->ui, lab, flags)) {
                ini_items(app, items[i]->items, items[i]->n_items);
                lt_ui_submenu_end(app->ui);
            }
        } else if (lt_ui_menu_item(app->ui, lab, NULL, flags)) {
            if (it->kind == LT_MENU_HELP) { (void)lt_app_help_open(app, it->target); }
            else { lt_app_open_target(app, it->target, it->label); }
        }
    }
}

static void menu_file(lt_app *app)
{
    lt_ui *ui = app->ui;
    int i, online = (app->conn == LT_APP_ONLINE || app->conn == LT_APP_DEMO);
    int has = app->ini != NULL;
    char lab[600];
    if (lt_ui_menu_item(ui, lt_tr("&New Project..."), lt_hk_text(app, "file.new"), 0)) {
        lt_feat_guard_switch(app, sw_new, "");
    }
    if (lt_ui_menu_item(ui, lt_tr("&Open Project..."), NULL, 0)) {
        lt_app_file_dialog(app, LT_APP_FD_OPEN_PROJECT, LT_UI_FILE_OPEN,
                           app->settings.last_project[0] ? NULL : NULL, "project.json",
                           "Project|project.json|All files|*");
    }
    if (lt_ui_submenu_begin(ui, lt_tr("Open &Recent"), app->settings.n_recent ? 0 : LT_UI_MENU_DISABLED)) {
        for (i = 0; i < app->settings.n_recent; i++) {
            lt_snprintf(lab, sizeof(lab), "%s", lt_path_base(app->settings.recent[i]));
            lt_ui_push_id_int(ui, i);
            if (lt_ui_menu_item(ui, lab, NULL, 0)) { lt_feat_guard_switch(app, sw_open, app->settings.recent[i]); }
            lt_ui_pop_id(ui);
        }
        lt_ui_submenu_end(ui);
    }
    if (lt_ui_menu_item(ui, lt_tr("&Import TunerStudio Project..."), NULL, 0)) {
        lt_app_file_dialog(app, LT_APP_FD_IMPORT_TS, LT_UI_FILE_OPEN, NULL, "", "All files|*");
    }
    if (lt_ui_menu_item(ui, lt_tr("Demo mode (simulated ECU)"), NULL, 0)) { lt_feat_guard_switch(app, sw_demo, ""); }
    if (has) {
        if (lt_ui_menu_item(ui, lt_tr("&Close Project"), NULL, 0)) {
            lt_feat_guard_close_project(app);
        }
    }
    lt_ui_menu_separator(ui);
    if (lt_ui_menu_item(ui, lt_tr("&Connect"), lt_hk_text(app, "conn.connect"), online ? LT_UI_MENU_DISABLED : 0)) {
        lt_app_connect(app);
    }
    if (lt_ui_menu_item(ui, lt_tr("Connection &Settings..."), lt_hk_text(app, "conn.settings"), 0)) {
        (void)lt_app_connect_dialog(app);
    }
    if (has && lt_ui_menu_item(ui, lt_tr("Disconnect"), lt_hk_text(app, "conn.disconnect"), online ? 0 : LT_UI_MENU_DISABLED)) {
        lt_feat_guard_disconnect(app);
    }
    lt_ui_menu_separator(ui);
    if (has) {
        if (lt_ui_menu_item(ui, lt_tr("&Load Tune..."), lt_hk_text(app, "file.load_tune"), 0)) {
            lt_app_file_dialog(app, LT_APP_FD_LOAD_TUNE, LT_UI_FILE_OPEN, NULL, "",
                               "Tune files|*.msq;*.xml|All files|*");
        }
        if (lt_ui_menu_item(ui, lt_tr("&Save Tune"), lt_hk_text(app, "file.save"), 0)) { lt_app_save_tune(app); }
        if (lt_ui_menu_item(ui, lt_tr("Save Tune &As..."), lt_hk_text(app, "file.save_as"), 0)) {
            lt_app_file_dialog(app, LT_APP_FD_SAVE_TUNE, LT_UI_FILE_SAVE, NULL, "tune.msq",
                               "Tune files|*.msq;*.xml|All files|*");
        }
        lt_ui_menu_separator(ui);
        if (lt_ui_menu_item(ui, lt_tr("Create Restore Point"), NULL, app->has_project ? 0 : LT_UI_MENU_DISABLED)) {
            char *p = NULL;
            if (app->mem != NULL) { lt_tune_from_mem(app->tune, app->mem); }
            if (lt_restore_create(&app->project, &p) == 0) {
                lt_app_toast(app, 1, "Restore point created");
                lt_free(p);
            } else { lt_app_toast(app, 3, "Restore point failed: %s", lt_err_get()); }
        }
        if (lt_ui_menu_item(ui, lt_tr("Restore Points..."), NULL, app->has_project ? 0 : LT_UI_MENU_DISABLED)) {
            lt_app_restore_points_dialog(app);
        }
        lt_ui_menu_separator(ui);
        if (lt_ui_menu_item(ui, lt_tr("&Burn to ECU"), lt_hk_text(app, "file.burn"), lt_app_can_burn(app) ? 0 : LT_UI_MENU_DISABLED)) {
            app->burn_open = 1;
        }
        lt_ui_menu_separator(ui);
    }
    if (lt_ext_menu_draw(app, LT_EXT_MENU_FILE, 0) > 0) { lt_ui_menu_separator(ui); }
    if (lt_ui_menu_item(ui, lt_tr("E&xit"), lt_hk_text(app, "file.quit"), 0)) { lt_app_request_quit(app); }
}

static void menu_view(lt_app *app)
{
    lt_ui *ui = app->ui;
    int i;
    if (app->ini != NULL) {
        if (lt_ui_menu_item(ui, lt_tr("&Dashboard"), lt_hk_text(app, "view.dashboard"), 0)) { lt_app_dashboard_tab_open(app); }
    }
    if (lt_ui_menu_item(ui, lt_tr("Toggle &Sidebar"), lt_hk_text(app, "view.sidebar"), app->settings.sidebar_on ? LT_UI_MENU_CHECKED : 0)) {
        app->settings.sidebar_on = !app->settings.sidebar_on;
        lt_app_settings_save(app);
    }
    if (lt_ui_menu_item(ui, lt_tr("Show ECU menus in menu bar"), NULL,
                        app->settings.show_ecu_menus ? LT_UI_MENU_CHECKED : 0)) {
        app->settings.show_ecu_menus = !app->settings.show_ecu_menus;
        lt_app_settings_save(app);
    }
    lt_ui_menu_separator(ui);
    if (lt_ui_submenu_begin(ui, lt_tr("&Theme"), 0)) {
        for (i = 0; i < N_THEMES; i++) {
            int on = strcmp(app->settings.theme, theme_names[i]) == 0;
            if (lt_ui_menu_item(ui, theme_names[i], NULL, on ? LT_UI_MENU_CHECKED : 0)) {
                lt_app_apply_theme(app, theme_names[i]);
                lt_app_settings_save(app);
            }
        }
        lt_ui_submenu_end(ui);
    }
    if (lt_ui_submenu_begin(ui, lt_tr("&Units"), 0)) {
        if (lt_ui_menu_item(ui, lt_tr("Metric"), NULL, app->settings.metric ? LT_UI_MENU_CHECKED : 0)) {
            app->settings.metric = 1; app->settings.temp_unit = 0; app->settings.press_unit = 0;
            lt_app_settings_save(app);
        }
        if (lt_ui_menu_item(ui, lt_tr("Imperial"), NULL, app->settings.metric ? 0 : LT_UI_MENU_CHECKED)) {
            app->settings.metric = 0; app->settings.temp_unit = 1; app->settings.press_unit = 1;
            lt_app_settings_save(app);
        }
        lt_ui_submenu_end(ui);
    }
    lt_ext_menu_draw(app, LT_EXT_MENU_VIEW, 1);
}

static void menu_tools(lt_app *app)
{
    lt_ui *ui = app->ui;
    const lt_ini *ini = app->ini;
    int rec = app->rec != NULL && lt_rec_is_recording(app->rec);
    if (lt_ui_menu_item(ui, lt_tr("&AutoTune"), lt_hk_text(app, "tools.autotune"), 0)) { lt_app_autotune_open(app); }
    if (ini->n_dl_entries > 0 || ini->n_channels > 0) {
        if (lt_ui_menu_item(ui, rec ? lt_tr("Stop Data &Logging") : lt_tr("Start Data &Logging"),
                            lt_hk_text(app, "tools.log"), 0)) {
            lt_app_log_toggle(app);
        }
        if (lt_ui_menu_item(ui, lt_tr("Datalog &Viewer..."), NULL, 0)) { lt_app_datalog_open(app, 1); }
        if (lt_ui_menu_item(ui, lt_tr("&Output Channel Status"), NULL, 0)) { lt_app_special_open(app, "och-status"); }
    }
    if (ini->n_loggers > 0) {
        if (lt_ui_menu_item(ui, lt_tr("Tooth Logger"), NULL, 0)) { lt_app_special_open(app, "tooth-logger"); }
        if (lt_ui_menu_item(ui, lt_tr("Composite Logger"), NULL, 0)) { lt_app_special_open(app, "composite-logger"); }
    }
    lt_ui_menu_separator(ui);
    if (lt_ui_menu_item(ui, lt_tr("&Settings..."), lt_hk_text(app, "app.settings"), 0)) { lt_app_settings_dialog(app); }
    lt_ext_menu_draw(app, LT_EXT_MENU_TOOLS, 1);
}

/* an ECU menu titled Help goes into clibretune's own Help menu rather than a second "Help" */
static lt_bool ini_menu_is_help(const char *title)
{
    char lab[160];
    clean_label(lab, sizeof(lab), title);
    return lt_stricmp(lab, "Help") == 0;
}

/* ---- Alt access keys of the ECU's menus ----
 * The shell's menus (File, Edit, View, Tools, Help, as translated) keep their letters. Each ECU
 * menu then gets the letter its INI marked with '&' when that is still free, else the first free
 * letter or digit of its title; a title without one gets no key. taken[] has 36 slots: a-z, 0-9. */
static int key_slot(char c)
{
    if (c >= 'A' && c <= 'Z') { c = (char)(c - 'A' + 'a'); }
    if (c >= 'a' && c <= 'z') { return c - 'a'; }
    if (c >= '0' && c <= '9') { return 26 + (c - '0'); }
    return -1;
}

static void take_key(char *taken, const char *title)
{
    const char *p;
    for (p = title; p != NULL && *p != '\0'; p++) {
        if (*p != '&') { continue; }
        if (p[1] == '&') { p++; continue; }
        if (key_slot(p[1]) >= 0) { taken[key_slot(p[1])] = 1; }
        return;
    }
}

/* visible text of a menu title ('&' markers dropped, "&&" -> '&'); *mark = position of the
 * letter the title marked with '&' (-1 none) */
static size_t title_visible(const char *title, char *vis, size_t cap, int *mark)
{
    size_t n = 0, i;
    *mark = -1;
    for (i = 0; title != NULL && title[i] != '\0' && n + 1 < cap; i++) {
        if (title[i] == '&') {
            if (title[i + 1] == '&') { vis[n++] = '&'; i++; continue; }
            if (*mark < 0 && title[i + 1] != '\0') { *mark = (int)n; }
            continue;
        }
        vis[n++] = title[i];
    }
    vis[n] = '\0';
    return n;
}

/* the letter of title to use as access key: its own '&' letter when free (pass 0), else the
 * first free letter or digit (pass 1); -1 none. The chosen key is marked taken. */
static int pick_key(const char *title, char *taken, int pass)
{
    char vis[160];
    int mark, i;
    size_t n = title_visible(title, vis, sizeof(vis), &mark);
    if (pass == 0) {
        if (mark < 0 || key_slot(vis[mark]) < 0 || taken[key_slot(vis[mark])]) { return -1; }
        taken[key_slot(vis[mark])] = 1;
        return mark;
    }
    for (i = 0; i < (int)n; i++) {
        if (key_slot(vis[i]) >= 0 && !taken[key_slot(vis[i])]) { taken[key_slot(vis[i])] = 1; return i; }
    }
    return -1;
}

/* title with '&' before visible position pos (a literal '&' doubled); returns the key, 0 none */
static char keyed_label(const char *title, int pos, char *out, size_t cap)
{
    char vis[160];
    int mark, slot;
    size_t n = title_visible(title, vis, sizeof(vis), &mark), i, o = 0;
    for (i = 0; i < n && o + 3 < cap; i++) {
        if ((int)i == pos) { out[o++] = '&'; }
        if (vis[i] == '&') { out[o++] = '&'; }
        out[o++] = vis[i];
    }
    out[o] = '\0';
    if (pos < 0 || pos >= (int)n) { return 0; }
    slot = key_slot(vis[pos]);
    return (char)(slot < 26 ? 'a' + slot : '0' + slot - 26);
}

static void shell_keys(lt_app *app, char *taken)
{
    memset(taken, 0, 36);
    take_key(taken, lt_tr("&File"));
    if (app->ini != NULL) { take_key(taken, lt_tr("&Edit")); take_key(taken, lt_tr("&Tools")); }
    take_key(taken, lt_tr("&View"));
    take_key(taken, lt_tr("&Help"));
}

/* the ECU menus drawn one by one, or as submenus of a single Tuning menu */
static int ini_menus_grouped(lt_app *app)
{
    const lt_ini *ini = app->ini;
    size_t i, total = 0;
    for (i = 0; i < ini->n_menus; i++) {
        if (ini_menu_is_help(ini->menus[i].title)) { continue; }
        total += (size_t)lt_ui_text_width(app->ui, ini->menus[i].title) + (size_t)lt_ui_px(app->ui, 24);
    }
    return (int)total > lt_ui_surface(app->ui).w - lt_ui_px(app->ui, 520);
}

/* access key positions of the ECU menus (-1 none): first each menu whose own '&' letter is still
 * free, in INI order, then the others by their first free letter */
#define MENU_KEYS 64
static void menu_key_plan(lt_app *app, int *pos, size_t n)
{
    const lt_ini *ini = app->ini;
    char taken[36];
    size_t i;
    int pass;
    shell_keys(app, taken);
    for (i = 0; i < n; i++) { pos[i] = -1; }
    for (pass = 0; pass < 2; pass++) {
        for (i = 0; i < n; i++) {
            if (pos[i] >= 0 || ini_menu_is_help(ini->menus[i].title)) { continue; }
            pos[i] = pick_key(ini->menus[i].title, taken, pass);
        }
    }
}

/* the Tuning menu that holds every ECU menu when the bar is narrow */
static char tuning_label(lt_app *app, char *out, size_t cap)
{
    char taken[36];
    int pos;
    shell_keys(app, taken);
    pos = pick_key(lt_tr("&Tuning"), taken, 0);
    if (pos < 0) { pos = pick_key(lt_tr("&Tuning"), taken, 1); }
    return keyed_label(lt_tr("&Tuning"), pos, out, cap);
}

char lt_app_menu_access_key(lt_app *app, size_t idx, char *label, size_t cap)
{
    const lt_ini *ini = app->ini;
    int pos[MENU_KEYS];
    char buf[160], key;
    size_t n;
    if (label != NULL && cap > 0) { label[0] = '\0'; }
    if (ini == NULL || app->ui == NULL) { return 0; }
    if (ini_menus_grouped(app)) {
        if (idx != (size_t)-1) { return 0; }
        key = tuning_label(app, buf, sizeof(buf));
    } else {
        n = LT_MIN(ini->n_menus, (size_t)MENU_KEYS);
        if (idx >= ini->n_menus || ini_menu_is_help(ini->menus[idx].title)) { return 0; }
        menu_key_plan(app, pos, n);
        key = keyed_label(ini->menus[idx].title, idx < n ? pos[idx] : -1, buf, sizeof(buf));
    }
    if (label != NULL) { lt_strlcpy(label, buf, cap); }
    return key;
}

static void menu_ini(lt_app *app)
{
    lt_ui *ui = app->ui;
    size_t i, n;
    char lab[160];
    int pos[MENU_KEYS];
    const lt_ini *ini = app->ini;
    if (ini == NULL || !app->settings.show_ecu_menus || ini->n_menus == 0) { return; }
    if (ini_menus_grouped(app)) {
        (void)tuning_label(app, lab, sizeof(lab));
        if (lt_ui_menu_begin(ui, lab)) {
            for (i = 0; i < ini->n_menus; i++) {
                if (ini_menu_is_help(ini->menus[i].title)) { continue; }
                clean_label(lab, sizeof(lab), ini->menus[i].title);
                if (lt_ui_submenu_begin(ui, lab, 0)) {
                    ini_items(app, ini->menus[i].items, ini->menus[i].n_items);
                    lt_ui_submenu_end(ui);
                }
            }
            lt_ui_menu_end(ui);
        }
        return;
    }
    n = LT_MIN(ini->n_menus, (size_t)MENU_KEYS);
    menu_key_plan(app, pos, n);
    for (i = 0; i < ini->n_menus; i++) {
        if (ini_menu_is_help(ini->menus[i].title)) { continue; }
        (void)keyed_label(ini->menus[i].title, i < n ? pos[i] : -1, lab, sizeof(lab));
        lt_ui_push_id_int(ui, (int)i);
        if (lt_ui_menu_begin(ui, lab)) {
            ini_items(app, ini->menus[i].items, ini->menus[i].n_items);
            lt_ui_menu_end(ui);
        }
        lt_ui_pop_id(ui);
    }
}

static void menubar(lt_app *app)
{
    lt_ui *ui = app->ui;
    if (!lt_ui_menubar_begin(ui)) { return; }
    if (lt_ui_menu_begin(ui, lt_tr("&File"))) { menu_file(app); lt_ui_menu_end(ui); }
    if (app->ini != NULL && lt_ui_menu_begin(ui, lt_tr("&Edit"))) {
        if (lt_ui_menu_item(ui, lt_tr("&Undo"), lt_hk_text(app, "edit.undo"), 0)) { lt_feat_edit_do(app, "edit.undo"); }
        if (lt_ui_menu_item(ui, lt_tr("&Redo"), lt_hk_text(app, "edit.redo"), 0)) { lt_feat_edit_do(app, "edit.redo"); }
        lt_ui_menu_separator(ui);
        if (lt_ui_menu_item(ui, lt_tr("Cu&t"), lt_hk_text(app, "edit.cut"), 0)) { lt_feat_edit_do(app, "edit.cut"); }
        if (lt_ui_menu_item(ui, lt_tr("&Copy"), lt_hk_text(app, "edit.copy"), 0)) { lt_feat_edit_do(app, "edit.copy"); }
        if (lt_ui_menu_item(ui, lt_tr("&Paste"), lt_hk_text(app, "edit.paste"), 0)) { lt_feat_edit_do(app, "edit.paste"); }
        if (lt_ui_menu_item(ui, lt_tr("Select &All"), lt_hk_text(app, "edit.select_all"), 0)) { lt_feat_edit_do(app, "edit.select_all"); }
        lt_ui_menu_separator(ui);
        if (lt_ui_menu_item(ui, lt_tr("Reset Tune to &Defaults"), NULL, 0)) { app->reset_open = 1; }
        lt_ui_menu_end(ui);
    }
    if (lt_ui_menu_begin(ui, lt_tr("&View"))) { menu_view(app); lt_ui_menu_end(ui); }
    if (app->ini != NULL && lt_ui_menu_begin(ui, lt_tr("&Tools"))) { menu_tools(app); lt_ui_menu_end(ui); }
    if (app->ini != NULL && app->settings.show_ecu_menus && app->ini->n_menus > 0) {
        lt_ui_menubar_separator(ui);
        menu_ini(app);
    }
    lt_ui_menubar_separator(ui);
    if (lt_ui_menu_begin(ui, lt_tr("&Help"))) {
        lt_ext_menu_draw(app, LT_EXT_MENU_HELP, 0);
        if (app->ini != NULL && app->settings.show_ecu_menus) {
            size_t i;
            for (i = 0; i < app->ini->n_menus; i++) {
                if (!ini_menu_is_help(app->ini->menus[i].title)) { continue; }
                lt_ui_menu_separator(ui);
                ini_items(app, app->ini->menus[i].items, app->ini->menus[i].n_items);
            }
        }
        lt_ui_menu_end(ui);
    }
    lt_ui_menubar_end(ui);
}

/* ------------------------------------------------------------------ */
/* sidebar                                                             */
static lt_bool item_matches(const lt_ini_menu_item *it, const char *q)
{
    return icontains(it->label, q) || icontains(it->target, q);
}

static lt_bool subtree_matches(const lt_ini_menu_item *it, const char *q)
{
    size_t i;
    if (item_matches(it, q)) { return LT_TRUE; }
    for (i = 0; i < it->n_items; i++) {
        if (subtree_matches(it->items[i], q)) { return LT_TRUE; }
    }
    return LT_FALSE;
}

static void sidebar_items(lt_app *app, lt_ini_menu_item *const *items, size_t n, const char *q,
                          lt_bool parent_match, const char *active, int *counter, int *in_focus)
{
    size_t i;
    char lab[160];
    lt_ui *ui = app->ui;
    const lt_theme *th = lt_ui_theme(ui);
    for (i = 0; i < n; i++) {
        const lt_ini_menu_item *it = items[i];
        int r, ico;
        lt_color ic;
        if (it->kind == LT_MENU_SEPARATOR ||
            (it->target != NULL && strcmp(it->target, "std_separator") == 0)) { continue; }
        if (!env_test(app, it->vis_cond)) { continue; }
        clean_label(lab, sizeof(lab), it->label != NULL ? it->label : it->target);
        lt_ui_push_id_int(ui, (*counter)++);
        if (it->kind == LT_MENU_SUBMENU) {
            lt_bool self = item_matches(it, q);
            if (q[0] != '\0' && !parent_match && !subtree_matches(it, q)) { lt_ui_pop_id(ui); continue; }
            ico = node_icon(lab, NODE_FOLDER, &ic, th);
            r = lt_ui_tree_node_ex(ui, lab, LT_UI_LUCIDE(ico), ic, q[0] ? LT_UI_TREE_FORCE_OPEN : 0);
            if (lt_ui_last_focused(ui)) { *in_focus = 1; }
            if (r & LT_UI_TREE_OPEN) {
                sidebar_items(app, items[i]->items, items[i]->n_items, q, parent_match || self,
                              active, counter, in_focus);
                lt_ui_tree_end(ui);
            }
        } else {
            int fl = LT_UI_TREE_LEAF, type = NODE_DIALOG;
            int en = env_test(app, it->en_cond);
            if (q[0] != '\0' && !parent_match && !item_matches(it, q)) { lt_ui_pop_id(ui); continue; }
            if (it->target != NULL && active != NULL && strcmp(it->target, active) == 0) {
                fl |= LT_UI_TREE_SELECTED;
            }
            if (!en) { fl |= LT_UI_TREE_DISABLED; }
            if (it->kind == LT_MENU_HELP) { type = NODE_HELP; }
            else if (lt_ini_find_table(app->ini, it->target ? it->target : "")) { type = NODE_TABLE; }
            else if (it->target != NULL && (strstr(it->target, "realtime") != NULL || strstr(it->target, "dash") != NULL)) {
                type = NODE_DASH;
            }
            ico = node_icon(lab, type, &ic, th);
            r = lt_ui_tree_node_ex(ui, lab, LT_UI_LUCIDE(ico), ic, fl);
            if (lt_ui_last_focused(ui)) { *in_focus = 1; }
            if (r & LT_UI_TREE_CLICKED) { lt_app_open_target(app, it->target, it->label); }
        }
        lt_ui_pop_id(ui);
    }
}

/* ---- the settings search: fields inside the dialogs, below the tree ---- */
#define SEARCH_MAX 50

static int sidx_cond(void *ud, const char *c) { return env_test((lt_app *)ud, c) ? 1 : 0; }

static lt_sidx *search_index(lt_app *app)
{
    if (app->sidx == NULL && app->ini != NULL) { app->sidx = lt_sidx_build(app->ini); }
    return app->sidx;
}

/* the field's dialog as a tab; the dialog view then focuses the field and outlines it */
static void open_field(lt_app *app, const lt_sidx_hit *h)
{
    lt_app_open_target(app, h->target, h->title);
    app->reveal.comp = h->comp;
    lt_strlcpy(app->reveal.tab, h->target, sizeof(app->reveal.tab));
    app->reveal.t0 = 0.0;
    app->reveal.frames = 0;
    if (!lt_sidx_visible(app->sidx, h->entry, sidx_cond, app)) {
        lt_app_toast(app, 0, lt_tr("\"%s\" is hidden by another setting in %s"), h->caption, h->title);
    }
}

/* the best leaf of the filtered tree for Enter: an enabled one before a disabled one, then the
 * best score (lt_sidx_score, so that it compares with the fields), then the first */
static void search_best_leaf(lt_app *app, lt_ini_menu_item *const *items, size_t n, const char *q,
                             lt_bool parent_match, const lt_ini_menu_item **best, int *rank)
{
    size_t i;
    for (i = 0; i < n; i++) {
        const lt_ini_menu_item *it = items[i];
        if (it->kind == LT_MENU_SEPARATOR ||
            (it->target != NULL && strcmp(it->target, "std_separator") == 0)) { continue; }
        if (!env_test(app, it->vis_cond)) { continue; }
        if (it->kind == LT_MENU_SUBMENU) {
            search_best_leaf(app, it->items, it->n_items, q, parent_match || item_matches(it, q), best, rank);
        } else if (it->target != NULL && (parent_match || item_matches(it, q))) {
            char lab[160];
            int s, s2, r;
            clean_label(lab, sizeof(lab), it->label != NULL ? it->label : it->target);
            s = lt_sidx_score(lab, q);
            s2 = lt_sidx_score(it->target, q);
            if (s2 > s) { s = s2; }
            if (s == 0) { s = 1; }                    /* shown for its folder's name */
            r = (env_test(app, it->en_cond) ? 1000 : 0) + s;
            if (r > *rank) { *rank = r; *best = it; }
        }
    }
}

/* Enter in the search box: the best match of the tree and the settings; the tree on a tie */
static void search_open_best(lt_app *app)
{
    const lt_ini *ini = app->ini;
    const lt_ini_menu_item *leaf = NULL;
    const lt_sidx_hit *hits = NULL;
    size_t i, nh;
    int rank = 0;
    for (i = 0; i < ini->n_menus; i++) {
        search_best_leaf(app, ini->menus[i].items, ini->menus[i].n_items, app->search,
                         icontains(ini->menus[i].title, app->search), &leaf, &rank);
    }
    nh = lt_sidx_query(search_index(app), app->search, SEARCH_MAX, &hits, NULL);
    if (leaf != NULL && (nh == 0 || rank % 1000 >= hits[0].score)) {
        lt_app_open_target(app, leaf->target, leaf->label);
    } else if (nh > 0) {
        open_field(app, &hits[0]);
    } else {
        lt_app_toast(app, 2, "Nothing in the sidebar matches \"%s\"", app->search);
    }
}

static size_t u8_cols(const char *s)
{
    size_t n = 0;
    for (; *s != '\0'; s++) { if (((unsigned char)*s & 0xC0) != 0x80) { n++; } }
    return n;
}

/* "Caption - Dialog" in cols terminal columns (0: no limit): the dialog's name is shortened at
 * its end first, so that the caption keeps its words as long as it can */
static void field_row_label(char *out, size_t cap, const char *caption, const char *title, int cell,
                            int cols, const char *suffix)
{
    const char *dash = cell ? " - " : " \xE2\x80\x94 ";
    size_t lc = u8_cols(caption), ls = u8_cols(suffix), keep, n = 0, chars = 0;
    char t[160];
    lt_snprintf(out, cap, "%s%s%s%s", caption, dash, title, suffix);
    if (!cell || cols <= 0 || u8_cols(out) <= (size_t)cols) { return; }
    keep = (size_t)cols > lc + 3 + ls + 1 ? (size_t)cols - lc - 3 - ls - 1 : 0;    /* 1: the ellipsis */
    if (keep < 4) {                     /* not even a word of it: the caption alone */
        lt_snprintf(out, cap, "%s%s", caption, suffix);
        return;
    }
    while (title[n] != '\0' && n + 4 < sizeof(t)) {
        if (((unsigned char)title[n] & 0xC0) != 0x80) {
            if (chars == keep) { break; }
            chars++;
        }
        t[n] = title[n];
        n++;
    }
    t[n] = '\0';
    lt_snprintf(out, cap, "%s%s%s\xE2\x80\xA6%s", caption, dash, t, suffix);
}

/* the "Settings" part of the results: "Caption - Dialog" rows, best first */
static size_t search_fields(lt_app *app, int *in_focus)
{
    lt_ui *ui = app->ui;
    const lt_theme *t = lt_ui_theme(ui);
    int cell = lt_ui_cell_mode(ui), w1 = -1;
    const lt_sidx_hit *hits = NULL;
    size_t nh, total = 0, k;
    char lab[300], cap[160];
    lt_sidx *x = search_index(app);
    if (x == NULL) { return 0; }
    nh = lt_sidx_query(x, app->search, SEARCH_MAX, &hits, &total);
    if (nh == 0) { return 0; }
    lt_ui_layout_row_px(ui, 1, &w1, t->tree_row_h);
    {
        lt_rect hr = lt_ui_layout_next(ui);
        size_t j;
        lt_snprintf(cap, sizeof(cap), "%s", lt_tr("Settings"));
        if (!cell) { for (j = 0; cap[j] != '\0'; j++) { if (cap[j] >= 'a' && cap[j] <= 'z') { cap[j] = (char)(cap[j] - 32); } } }
        lt_ui_draw_text_in_f(ui, lt_rect_make(hr.x + (cell ? 8 : t->padding), hr.y, hr.w - (cell ? 8 : 2 * t->padding), hr.h),
                             cap, t->text2, 0, (int)LT_FONT_SANS_SEMIBOLD, LT_UI_FS_SM);
    }
    lt_ui_push_id(ui, "settings-results");
    for (k = 0; k < nh; k++) {
        const lt_sidx_hit *h = &hits[k];
        int vis = lt_sidx_visible(x, h->entry, sidx_cond, app), r;
        lt_snprintf(cap, sizeof(cap), "%s%s", vis ? "" : " ", vis ? "" : lt_tr("(hidden by another setting)"));
        field_row_label(lab, sizeof(lab), h->caption, h->title, cell, (lt_ui_layout_width(ui) - 32) / 8, cap);
        lt_ui_push_id_int(ui, (int)k);
        r = lt_ui_tree_node_ex(ui, lab, LT_UI_LUCIDE(LT_ICON_SLIDERS_HORIZONTAL), vis ? t->success : t->muted,
                               LT_UI_TREE_LEAF | (vis ? 0 : LT_UI_TREE_DISABLED));
        if (h->comp->name != NULL && strcmp(h->comp->name, h->caption) != 0) {
            lt_snprintf(lab, sizeof(lab), "%s (%s) %s %s", h->caption, h->comp->name, cell ? "-" : "\xE2\x80\x94", h->title);
        }
        lt_ui_tooltip(ui, lab);
        if (lt_ui_last_focused(ui)) { *in_focus = 1; }
        if (r & LT_UI_TREE_CLICKED) { open_field(app, h); }
        lt_ui_pop_id(ui);
    }
    lt_ui_pop_id(ui);
    if (total > nh) {
        lt_snprintf(lab, sizeof(lab), lt_tr("%d more: type more to narrow the list"), (int)(total - nh));
        lt_ui_layout_indent(ui, cell ? 1 : 8);
        lt_ui_label_wrap(ui, lab, t->muted);
        lt_ui_layout_indent(ui, cell ? -1 : -8);
    }
    return nh;
}

/* Esc in the search box or its results: empty it and give the focus back */
static void search_leave(lt_app *app)
{
    app->search[0] = '\0';
    lt_ui_set_focus(app->ui, app->search_ret);
    app->search_in = 0;
}

static void sidebar(lt_app *app, lt_rect r)
{
    lt_ui *ui = app->ui;
    const lt_theme *t = lt_ui_theme(ui);
    const lt_ini *ini = app->ini;
    int w1 = -1, counter = 0, sres = 0, shown = 0, in_focus = 0, left = 0;
    int cell = lt_ui_cell_mode(ui);
    int hh = t->tab_h, sh = cell ? 16 : lt_ui_px(ui, 30);
    size_t i, nfields = 0;
    char lab[160], title[160];
    const char *active = NULL;
    lt_rect hdr, srow, sin, tree;
    lt_u32 sid = 0, focus0 = lt_ui_focus(ui);
    lt_app_tab *at = lt_app_tab_active(app);
    if (at != NULL) { active = at->target; }
    if (!app->search_in) { app->search_ret = focus0; }             /* where Esc goes back to */
    lt_ui_region_begin(ui, r, t->sidebar);
    /* header: project name in small caps */
    hdr = lt_rect_make(r.x, r.y, r.w, hh);
    lt_ui_draw_fill(ui, hdr, t->bg_toolbar);
    if (!cell) { lt_ui_draw_hline(ui, r.x, r.x + r.w - 1, hdr.y + hdr.h - 1, t->border_subtle); }
    {
        const char *nm = ini == NULL ? "Project"
                       : (app->has_project ? app->project.cfg.name
                          : (ini->signature != NULL ? ini->signature : "Definition"));
        size_t k;
        lt_strlcpy(title, nm, sizeof(title));
        if (!cell) { for (k = 0; title[k] != '\0'; k++) { if (title[k] >= 'a' && title[k] <= 'z') { title[k] = (char)(title[k] - 32); } } }
        lt_ui_draw_text_in_f(ui, lt_rect_make(hdr.x + t->padding, hdr.y, hdr.w - 2 * t->padding, hdr.h), title,
                             t->text2, 0, (int)LT_FONT_SANS_SEMIBOLD, LT_UI_FS_SM);
    }
    /* search row */
    srow = lt_rect_make(r.x, r.y + hh, r.w, sh);
    lt_ui_draw_fill(ui, srow, t->bg_toolbar);
    if (!cell) { lt_ui_draw_hline(ui, r.x, r.x + r.w - 1, srow.y + srow.h - 1, t->border_subtle); }
    {
        int ix = srow.x + (cell ? 0 : lt_ui_px(ui, 6)), bw = cell ? 16 : lt_ui_px(ui, 22);
        int gap = cell ? 0 : lt_ui_px(ui, 4);
        lt_rect ib;
        lt_ui_draw_icon(ui, lt_rect_make(ix, srow.y, cell ? 16 : lt_ui_px(ui, 14), srow.h),
                        cell ? LT_UI_ICON_SEARCH : LT_UI_LUCIDE(LT_ICON_SEARCH), t->muted);
        ix += cell ? 16 : lt_ui_px(ui, 14) + gap;
        sin = lt_rect_make(ix, srow.y + (srow.h - (cell ? lt_ui_px(ui, 16) : bw)) / 2, srow.x + srow.w - ix - bw - 2 * gap - (cell ? 0 : lt_ui_px(ui, 2)),
                           cell ? 16 : bw);
        lt_ui_region_begin(ui, sin, 0);
        lt_ui_layout_row_px(ui, 1, &w1, sin.h);
        lt_ui_layout_gap(ui, 0, 0);
        lt_ui_text_style(ui, (int)LT_FONT_SANS, LT_UI_FS_SM);
        sres = lt_ui_text(ui, "search", app->search, sizeof(app->search), 0);
        lt_ui_text_style_reset(ui);
        sid = lt_ui_last_id(ui);
        if (ini != NULL && lt_ui_last_focused(ui)) {
            in_focus = 1;
            if (lt_ui_key_take(ui, LT_KEY_DOWN, 0)) { lt_ui_focus_next(ui, LT_TRUE); }   /* into the results */
        }
        if (sres & LT_UI_CANCEL) {
            (void)lt_ui_key_take(ui, LT_KEY_ESCAPE, 0);   /* an untouched field leaves its Esc */
            search_leave(app);
            left = 1;
        }
        if ((sres & LT_UI_SUBMIT) && ini != NULL && app->search[0] != '\0') { search_open_best(app); }
        if (ini != NULL && (app->search_focus || lt_hk_pressed(app, "sidebar.search"))) {
            app->search_focus = 0;
            lt_ui_set_focus(ui, sid);
            in_focus = 1;
        }
        if (app->search[0] == '\0' && !lt_ui_text_focused(ui)) {
            lt_rect sr = lt_ui_last_rect(ui);
            lt_ui_draw_text_in_f(ui, lt_rect_make(sr.x + t->pad_x, sr.y, sr.w - 2 * t->pad_x, sr.h),
                                 lt_hk_tip(app, "Search...", "sidebar.search"), t->muted, 0, (int)LT_FONT_SANS, LT_UI_FS_SM);
        } else if (app->search[0] != '\0') {
            lt_rect cr = lt_rect_make(sin.x + sin.w - lt_ui_px(ui, 20), sin.y + 2, lt_ui_px(ui, 18), sin.h - 4);
            lt_ui_region_begin(ui, cr, 0);
            lt_ui_layout_row_px(ui, 1, &w1, cr.h);
            lt_ui_layout_gap(ui, 0, 0);
            if (lt_ui_icon_button(ui, cell ? LT_UI_ICON_CLOSE : LT_UI_LUCIDE(LT_ICON_X), lt_tr("Clear search"),
                                  LT_UI_BTN_NOTAB)) { app->search[0] = '\0'; }
            lt_ui_region_end(ui);
        }
        lt_ui_region_end(ui);
        ib = lt_rect_make(sin.x + sin.w + gap, sin.y, bw, sin.h);
        lt_ui_region_begin(ui, ib, 0);
        lt_ui_layout_row_px(ui, 1, &w1, ib.h);
        lt_ui_layout_gap(ui, 0, 0);
        lt_ui_push_id(ui, "expand");
        if (lt_ui_icon_button(ui, cell ? LT_UI_ICON_PLUS : LT_UI_LUCIDE(LT_ICON_CHEVRONS_UP_DOWN),
                              app->tree_expanded ? "Collapse all" : "Expand all", 0)) {
            app->tree_expanded = !app->tree_expanded;
            lt_ui_tree_set_all(ui, app->tree_expanded);
        }
        lt_ui_pop_id(ui);
        lt_ui_region_end(ui);
    }
    /* tree, then the settings that match the search */
    tree = lt_rect_make(r.x, srow.y + srow.h, r.w, r.h - hh - sh);
    if (ini == NULL) { lt_ui_region_end(ui); return; }
    lt_ui_region_begin(ui, tree, 0);
    lt_ui_layout_row(ui, 1, &w1, -1);
    if (lt_ui_scroll_begin(ui, "tree")) {
        lt_ui_layout_gap(ui, 0, 0);
        lt_ui_layout_row_px(ui, 1, &w1, t->tree_row_h);
        lt_ui_tree_prev(ui, sid);                    /* Up from the first entry: the search box */
        for (i = 0; i < ini->n_menus; i++) {
            const lt_ini_menu *m = &ini->menus[i];
            size_t k;
            lt_bool any = LT_FALSE;
            lt_color ic;
            int ico, res;
            if (app->search[0] != '\0') {
                if (!icontains(m->title, app->search)) {
                    for (k = 0; k < m->n_items && !any; k++) { any = subtree_matches(m->items[k], app->search); }
                    if (!any) { continue; }
                }
            }
            shown++;
            clean_label(lab, sizeof(lab), m->title);
            lt_ui_push_id_int(ui, 100000 + (int)i);
            ico = node_icon(lab, NODE_FOLDER, &ic, t);
            res = lt_ui_tree_node_ex(ui, lab, LT_UI_LUCIDE(ico), ic,
                                     app->search[0] ? LT_UI_TREE_FORCE_OPEN : (i < 2 ? LT_UI_TREE_DEFAULT_OPEN : 0));
            if (lt_ui_last_focused(ui)) { in_focus = 1; }
            if (res & LT_UI_TREE_OPEN) {
                sidebar_items(app, m->items, m->n_items, app->search,
                              app->search[0] != '\0' && icontains(m->title, app->search), active, &counter,
                              &in_focus);
                lt_ui_tree_end(ui);
            }
            lt_ui_pop_id(ui);
        }
        if (app->search[0] != '\0') { nfields = search_fields(app, &in_focus); }
        if (shown == 0 && nfields == 0 && app->search[0] != '\0') {
            lt_ui_layout_indent(ui, cell ? 1 : 8);
            lt_ui_label_wrap(ui, lt_tr("No menu entry or setting matches."), t->muted);
        }
        lt_ui_scroll_end(ui);
    }
    lt_ui_region_end(ui);
    lt_ui_region_end(ui);
    if (!left && in_focus && app->search[0] != '\0' && lt_ui_key_pressed(ui, LT_KEY_ESCAPE, 0)) {
        search_leave(app);
        left = 1;
    }
    /* Up/Down between the entries move the focus from one to another while they are drawn */
    if (app->search_in && lt_ui_focus(ui) != focus0) { in_focus = 1; }
    app->search_in = left ? 0 : in_focus;
}

/* ------------------------------------------------------------------ */
/* status bar                                                          */

/* terminal status bar: connection | activity ...... project | [Burn] | rate | units | version.
 * Optional items drop out (rightmost first) when the terminal is narrow. */
static void statusbar_cell(lt_app *app)
{
    lt_ui *ui = app->ui;
    const lt_theme *t = lt_ui_theme(ui);
    char conn[200], mid[200], proj[120], rate[24], ver[24];
    const char *units = app->settings.metric ? "Metric" : "Imperial";
    const char *sep = "\xE2\x94\x82";
    lt_color cc;
    lt_bool burn = lt_app_can_burn(app);
    lt_rect sf = lt_ui_surface(ui), left;
    int y = sf.h - 16, x, cols = sf.w / 8, used, n_units, n_rate, n_ver, n_proj;
    int rec = app->rec != NULL && lt_rec_is_recording(app->rec);

    lt_ui_statusbar_begin(ui);
    switch (app->conn) {
    case LT_APP_ONLINE: cc = t->success; break;
    case LT_APP_DEMO: cc = t->accent; break;
    case LT_APP_CONNECTING: cc = t->warning; break;
    default: cc = t->error; break;
    }
    if (app->conn == LT_APP_OFFLINE) { lt_snprintf(conn, sizeof(conn), "Disconnected"); }
    else { lt_snprintf(conn, sizeof(conn), "%s: %s", lt_app_conn_label(app), app->signature); }
    mid[0] = '\0';
    if (app->conn == LT_APP_ONLINE || app->conn == LT_APP_DEMO) {
        double rpm = 0.0;
        if (lt_app_channel(app, "RPMValue", &rpm) || lt_app_channel(app, "rpm", &rpm)) {
            lt_snprintf(mid, sizeof(mid), "RPM %.0f  %s", rpm, app->status);
        }
    }
    if (mid[0] == '\0') { lt_snprintf(mid, sizeof(mid), "%s", app->status); }
    lt_snprintf(proj, sizeof(proj), "%s%s", app->has_project ? app->project.cfg.name : "(no project)",
                app->modified ? " *" : "");
    if (app->conn == LT_APP_ONLINE || app->conn == LT_APP_DEMO) { lt_snprintf(rate, sizeof(rate), "%.0f Hz", app->data_rate); }
    else { rate[0] = '\0'; }
    lt_snprintf(ver, sizeof(ver), "v%s", LT_APP_VERSION);
    n_units = (int)strlen(units) + 3;
    n_rate = rate[0] != '\0' ? (int)strlen(rate) + 3 : 0;
    n_ver = (int)strlen(ver) + 3;
    n_proj = (int)strlen(proj) + 3;
    if (rec) { lt_snprintf(conn + strlen(conn), sizeof(conn) - strlen(conn), "  \xE2\x97\x8F REC"); }
    /* right side, built from the edge inwards; what does not fit is dropped */
    x = sf.w;
    used = 0;
    if (cols >= 60 && used + n_ver + 8 < cols / 2) {
        x -= n_ver * 8; used += n_ver;
        lt_ui_draw_text(ui, x, y, sep, t->border_subtle);
        lt_ui_draw_text(ui, x + 16, y, ver, t->muted);
    }
    if (cols >= 80 && used + n_units + 8 < cols / 2) {
        x -= n_units * 8; used += n_units;
        lt_ui_draw_text(ui, x, y, sep, t->border_subtle);
        lt_ui_draw_text(ui, x + 16, y, units, t->muted);
    }
    if (n_rate > 0 && cols >= 70 && used + n_rate + 8 < cols / 2) {
        x -= n_rate * 8; used += n_rate;
        lt_ui_draw_text(ui, x, y, sep, t->border_subtle);
        lt_ui_draw_text(ui, x + 16, y, rate, t->muted);
    }
    {
        lt_rect br = lt_rect_make(x - 56, y, 48, 16);
        x -= 56 + 8;
        used += 7;
        lt_ui_layout_set_rect(ui, br);
        if (lt_ui_button_ex(ui, lt_tr("Burn"), burn ? LT_UI_BTN_ACCENT : LT_UI_BTN_DISABLED) && burn) { app->burn_open = 1; }
    }
    if (used + n_proj + 20 < cols) {
        x -= n_proj * 8; used += n_proj;
        lt_ui_draw_text(ui, x + 16, y, proj, app->modified ? t->warning : t->text2);
        lt_ui_draw_text(ui, x, y, sep, t->border_subtle);
    }
    left = lt_rect_make(8, y, x - 8, 16);
    lt_ui_draw_text(ui, 8, y, "\xE2\x97\x8F", cc);
    {
        char both[420];
        lt_snprintf(both, sizeof(both), "%s", conn);
        lt_ui_draw_text_in(ui, lt_rect_make(left.x + 16, left.y, left.w - 16, left.h), both, t->text, 0);
        if (mid[0] != '\0') {
            int cw = (int)strlen(conn) * 8 + 16 + 8;
            if (cw + 40 < left.w) {
                lt_ui_draw_text(ui, left.x + cw, y, sep, t->border_subtle);
                lt_ui_draw_text_in(ui, lt_rect_make(left.x + cw + 16, y, left.w - cw - 16, 16), mid, t->text2, 0);
            }
        }
    }
    lt_ui_statusbar_end(ui);
}

static void statusbar(lt_app *app)
{
    lt_ui *ui = app->ui;
    const lt_theme *t = lt_ui_theme(ui);
    int w[8];
    char conn[200], mid[200], proj[200], rate[48];
    const char *units = app->settings.metric ? "Metric" : "Imperial";
    const char *logt;
    lt_color cc;
    lt_rect r;
    int rec = app->rec != NULL && lt_rec_is_recording(app->rec);
    if (lt_ui_cell_mode(ui)) { statusbar_cell(app); return; }
    lt_ui_text_style(ui, (int)LT_FONT_SANS, LT_UI_FS_SM);
    switch (app->conn) {
    case LT_APP_ONLINE: cc = t->success; break;
    case LT_APP_DEMO: cc = t->accent; break;
    case LT_APP_CONNECTING: cc = t->warning; break;
    default: cc = t->error; break;
    }
    if (app->conn == LT_APP_OFFLINE) { lt_snprintf(conn, sizeof(conn), "Disconnected"); }
    else { lt_snprintf(conn, sizeof(conn), "%s: %s", lt_app_conn_label(app), app->signature); }
    mid[0] = '\0';
    if (app->conn == LT_APP_ONLINE || app->conn == LT_APP_DEMO) {
        double rpm = 0.0;
        if (lt_app_channel(app, "RPMValue", &rpm) || lt_app_channel(app, "rpm", &rpm)) {
            lt_snprintf(mid, sizeof(mid), "RPM %.0f   %s", rpm, app->status);
        }
    }
    if (mid[0] == '\0') { lt_snprintf(mid, sizeof(mid), "%s", app->status); }
    {
        char chn[160];
        if (lt_feat_statusbar_channels(app, chn, sizeof(chn)) > 0) {      /* chosen channels (G-104) */
            lt_snprintf(mid, sizeof(mid), "%s   %s", chn, app->status);
        }
    }
    lt_snprintf(proj, sizeof(proj), "%s%s", app->has_project ? app->project.cfg.name : "",
                app->modified ? " (modified)" : "");
    if (app->conn == LT_APP_ONLINE || app->conn == LT_APP_DEMO) { lt_snprintf(rate, sizeof(rate), "%.0f Hz", app->data_rate); }
    else { rate[0] = '\0'; }
    logt = rec ? "Logging" : "Not Logging";
    lt_ui_statusbar_begin(ui);
    w[0] = LT_MIN(lt_ui_text_width(ui, conn) + lt_ui_px(ui, 24), lt_ui_surface(ui).w / 2);
    w[1] = -1;
    w[2] = LT_MAX(1, lt_feat_guard_statusbar_width(app));     /* "3 unburned changes [Burn]" */
    w[3] = proj[0] ? lt_ui_text_width(ui, proj) + lt_ui_px(ui, 16) : 1;
    w[4] = rate[0] ? lt_ui_text_width(ui, rate) + lt_ui_px(ui, 16) : 1;
    w[5] = lt_ui_text_width(ui, units) + lt_ui_px(ui, 16);
    w[6] = lt_ui_px(ui, 20) + lt_ui_text_width(ui, logt) + lt_ui_px(ui, 8);
    w[7] = lt_ui_text_width(ui, "v" LT_APP_VERSION) + lt_ui_px(ui, 8);
    lt_ui_layout_row_px(ui, 8, w, 0);
    lt_ui_layout_indent(ui, 0);
    r = lt_ui_layout_next(ui);
    lt_ui_draw_circle_fill(ui, r.x + (double)lt_ui_px(ui, 6), r.y + r.h / 2.0, 3.5 * (double)lt_ui_scale_pct(ui) / 100.0, cc);
    lt_ui_draw_text_in(ui, lt_rect_make(r.x + lt_ui_px(ui, 16), r.y, r.w - lt_ui_px(ui, 16), r.h), conn, t->text2, 0);
    lt_ui_layout_set_rect(ui, r);                       /* click: connection metrics (G-06) */
    if (lt_ui_button_ex(ui, lt_tr(""), LT_UI_BTN_FLAT)) { lt_feat_connset_metrics(app); }
    lt_ui_tooltip(ui, "Connection metrics");
    r = lt_ui_layout_next(ui);
    lt_ui_draw_text_in(ui, r, mid, t->muted, 1);
    r = lt_ui_layout_next(ui);
    lt_feat_guard_statusbar(app, r);
    r = lt_ui_layout_next(ui);
    lt_ui_draw_text_in(ui, r, proj, app->modified ? t->warning : t->text2, 2);
    r = lt_ui_layout_next(ui);
    lt_ui_draw_text_in(ui, r, rate, t->muted, 2);
    r = lt_ui_layout_next(ui);
    lt_ui_draw_text_in(ui, r, units, t->muted, 2);
    r = lt_ui_layout_next(ui);
    lt_ui_draw_lucide(ui, lt_rect_make(r.x, r.y, lt_ui_px(ui, 16), r.h), rec ? LT_ICON_CIRCLE_DOT : LT_ICON_CIRCLE, 12, 2.0,
                      rec ? t->error : t->muted);
    lt_ui_draw_text_in(ui, lt_rect_make(r.x + lt_ui_px(ui, 20), r.y, r.w - lt_ui_px(ui, 20), r.h), logt, rec ? t->error : t->muted, 0);
    r = lt_ui_layout_next(ui);
    lt_ui_draw_text_in_f(ui, r, "v" LT_APP_VERSION, t->muted, 2, (int)LT_FONT_MONO, LT_UI_FS_XS);
    lt_ui_statusbar_end(ui);
    lt_ui_text_style_reset(ui);
}

/* ------------------------------------------------------------------ */
/* welcome                                                             */
static void welcome(lt_app *app, lt_rect area)
{
    lt_feat_start_draw(app, area);            /* feat_start.c */
}

/* ------------------------------------------------------------------ */
/* tab area                                                            */
#define TAB_RECTS 64
static void tab_area(lt_app *app, lt_rect main_r)
{
    lt_ui *ui = app->ui;
    const lt_theme *t = lt_ui_theme(ui);
    int cell = lt_ui_cell_mode(ui);
    int w1 = -1, i, closed = -1, k;
    lt_rect inner, body, tab_r[TAB_RECTS];
    lt_app_tab *at;
    lt_ui_draw_fill(ui, main_r, t->bg_app);
    inner = cell ? lt_rect_inset(main_r, t->padding, 0) : main_r;
    lt_ui_region_begin(ui, inner, 0);
    lt_ui_layout_gap(ui, 0, 0);
    lt_ui_layout_row(ui, 1, &w1, 0);
    lt_ui_tabbar_begin(ui, "tabs", &app->active_tab);
    for (i = 0; i < app->n_tabs && i < TAB_RECTS; i++) {
        int fl = ((app->tabs[i]->closable && !app->tabs[i]->pinned) ? LT_UI_TAB_CLOSABLE : 0) | (app->tabs[i]->dirty ? LT_UI_TAB_DIRTY : 0);
        int ic = app->tabs[i]->pinned ? LT_ICON_LOCK : tab_icon(app->tabs[i]->kind);
        lt_ui_push_id_int(ui, i);
        if (lt_ui_tab_icon(ui, app->tabs[i]->title, cell ? 0 : LT_UI_LUCIDE(ic), fl) & LT_UI_TAB_CLOSED) { closed = i; }
        tab_r[i] = lt_ui_last_rect(ui);
        lt_ui_pop_id(ui);
    }
    lt_ui_tabbar_end(ui);
    lt_feat_tabs_bar(app, tab_r, app->n_tabs < TAB_RECTS ? app->n_tabs : TAB_RECTS);
    lt_ui_layout_row(ui, 1, &w1, -1);
    body = lt_ui_layout_next(ui);
    at = lt_app_tab_active(app);
    if (at != NULL) {
        lt_ui_region_begin(ui, body, 0);
        for (k = 0; k < app->n_tab_kinds; k++) {
            if (strcmp(app->tab_kinds[k].kind, at->kind) == 0) { app->tab_kinds[k].draw(app, at, body); break; }
        }
        lt_ui_region_end(ui);
    }
    lt_ui_region_end(ui);
    if (closed >= 0 && closed < app->n_tabs && !app->tabs[closed]->pinned) { lt_app_tab_close(app, app->tabs[closed]); }
}

/* ------------------------------------------------------------------ */
/* quit, shortcuts, dialogs                                            */
void lt_app_request_quit(lt_app *app)
{
    lt_feat_guard_quit(app);          /* asks first when unburned or unsaved changes would be lost */
}

static void shortcuts(lt_app *app)
{
    lt_ui *ui = app->ui;
    int i;
    if (lt_hk_pressed(app, "file.quit")) { lt_app_request_quit(app); }
    if (lt_hk_pressed(app, "file.new")) { lt_feat_guard_switch(app, sw_new, ""); }
    if (lt_hk_pressed(app, "view.sidebar")) {
        app->settings.sidebar_on = !app->settings.sidebar_on;
        lt_app_settings_save(app);
    }
    lt_ext_shortcuts(app);
    if (lt_hk_pressed(app, "conn.connect")) { lt_app_connect(app); }
    if (lt_hk_pressed(app, "conn.settings")) { (void)lt_app_connect_dialog(app); }
    if (app->ini == NULL) { return; }
    if (!app->settings.sidebar_on && lt_hk_pressed(app, "sidebar.search")) {   /* show it, then search */
        app->settings.sidebar_on = 1;
        app->search_focus = 1;
        lt_app_settings_save(app);
    }
    if (lt_hk_pressed(app, "file.load_tune")) {
        lt_app_file_dialog(app, LT_APP_FD_LOAD_TUNE, LT_UI_FILE_OPEN, NULL, "", "Tune files|*.msq;*.xml|All files|*");
    }
    if (lt_hk_pressed(app, "file.save")) { lt_app_save_tune(app); }
    if (lt_hk_pressed(app, "file.save_as")) {
        lt_app_file_dialog(app, LT_APP_FD_SAVE_TUNE, LT_UI_FILE_SAVE, NULL, "tune.msq", "Tune files|*.msq;*.xml|All files|*");
    }
    if (lt_hk_pressed(app, "file.burn") && lt_app_can_burn(app)) { app->burn_open = 1; }
    if (lt_hk_pressed(app, "conn.disconnect")) { lt_feat_guard_disconnect(app); }
    if (lt_hk_pressed(app, "view.dashboard")) { lt_app_dashboard_tab_open(app); }
    if (lt_hk_pressed(app, "tools.log")) { lt_app_log_toggle(app); }
    if (lt_hk_pressed(app, "app.settings")) { lt_app_settings_dialog(app); }
    if (lt_hk_pressed(app, "tab.close")) { lt_feat_tabs_close_active(app); }
    if (lt_hk_pressed(app, "tab.next") && app->n_tabs > 0) {
        app->active_tab = (app->active_tab + 1) % app->n_tabs;
    }
    if (lt_hk_pressed(app, "tab.prev") && app->n_tabs > 0) {
        app->active_tab = (app->active_tab + app->n_tabs - 1) % app->n_tabs;
    }
    if (!lt_hk_capturing(app)) {
        for (i = 1; i <= 9; i++) {
            if (lt_ui_key_pressed(ui, '0' + i, LT_MOD_CTRL) && i <= app->n_tabs) { app->active_tab = i - 1; }
        }
    }
}

static void app_dialogs(lt_app *app)
{
    lt_ui *ui = app->ui;
    int res, i, k;
    if (app->burn_open) {
        res = lt_ui_msgbox(ui, "burn", "Burn to ECU",
                           "Burn writes the current tune to the ECU's permanent flash memory.\n"
                           "Make sure the engine is not running. Continue?", "Burn|Cancel", &app->burn_open);
        if (res == 1) { lt_app_burn(app); }
    }
    if (app->reset_open) {
        res = lt_ui_msgbox(ui, "resetdef", lt_tr("Reset Tune to Defaults"),
                           lt_tr("Every value in the tune is replaced by the default from the ECU "
                                 "definition, and sent to the ECU when connected. Undo does not bring "
                                 "the old values back. Continue?"), lt_tr("Reset|Cancel"), &app->reset_open);
        if (res == 1) { lt_app_reset_defaults(app); }
    }
    if (app->quit_open) {
        res = lt_ui_msgbox(ui, "quit", "Unsaved changes", "The tune has unsaved changes.",
                           "Save|Discard|Cancel", &app->quit_open);
        if (res == 1) { if (app->has_project) { lt_app_save_tune(app); app->quit = 1; } else { app->quit = 1; } }
        else if (res == 2) { app->modified = 0; app->quit = 1; }
    }
    if (app->close_proj_open) {
        res = lt_ui_msgbox(ui, "closeproj", "Unsaved changes", "The tune has unsaved changes.",
                           "Save|Discard|Cancel", &app->close_proj_open);
        if (res == 1) { lt_app_save_tune(app); lt_app_close_project(app); }
        else if (res == 2) { lt_app_close_project(app); }
    }
    lt_ext_overlays(app);
    for (i = 0; i < app->n_dialogs; i++) {
        lt_app_dialog *d = app->dialogs[i];
        unsigned gen = app->dlg_gen;
        for (k = 0; k < app->n_dlg_kinds; k++) {
            if (strcmp(app->dlg_kinds[k].kind, d->kind) == 0) { app->dlg_kinds[k].draw(app, d); break; }
        }
        /* the dialog opened a project (Create, Switch, Demo...): that closed and freed every
         * dialog, d included (a new one may even sit at the same address); the rest are drawn
         * next frame */
        if (app->dlg_gen != gen || i >= app->n_dialogs || app->dialogs[i] != d) { break; }
        if (!d->open) {
            int j;
            lt_ui_discard_frame(ui);    /* the dialog drew this frame; its callbacks may use its data */
            if (k < app->n_dlg_kinds && app->dlg_kinds[k].close != NULL) { app->dlg_kinds[k].close(app, d); }
            for (j = i; j < app->n_dialogs - 1; j++) { app->dialogs[j] = app->dialogs[j + 1]; }
            app->n_dialogs--;
            lt_free(d);
            i--;
        }
    }
    /* last, so it is the topmost modal: Browse... in a dialog opens it over that dialog */
    file_dialog_frame(app);
}

/* sidebar width is stored in logical px; the splitter works in device px. Drag the border
 * (180 px .. half the window), double-click it for the default width; the width is saved when
 * the drag ends. */
#define SIDEBAR_DEF_W 260
#define SIDEBAR_MIN_W 180
static void sidebar_split(lt_app *app, lt_rect cr, lt_rect *side, lt_rect *main_r)
{
    lt_ui *ui = app->ui;
    int dev = lt_ui_px(ui, app->settings.sidebar_w), old = dev, fl;
    int sw = lt_ui_theme(ui)->splitter_w;
    if (lt_ui_cell_mode(ui)) {
        /* terminal: a quarter of the width (22..36 columns) until the user sets one: drag the
         * border or press Ctrl+Left / Ctrl+Right (double-click: automatic again); the choice is
         * kept in the settings */
        int cols = cr.w / 8, cell_w, before;
        cell_w = app->settings.sidebar_cols > 0 ? app->settings.sidebar_cols * 8
                                                : LT_CLAMP(cols * 24 / 100, 22, 36) * 8;
        before = cell_w;
        if (lt_ui_key_pressed(ui, LT_KEY_LEFT, LT_MOD_CTRL) && !lt_ui_text_focused(ui)) { cell_w -= 16; }
        if (lt_ui_key_pressed(ui, LT_KEY_RIGHT, LT_MOD_CTRL) && !lt_ui_text_focused(ui)) { cell_w += 16; }
        cell_w = LT_CLAMP(cell_w, 14 * 8, LT_MAX(14 * 8, LT_MIN(cr.w / 2, 80 * 8)));
        fl = lt_ui_splitter_ex(ui, "sidebar", cr, 1, &cell_w, 14 * 8, LT_MAX(14 * 8, LT_MIN(cr.w / 2, 80 * 8)),
                               side, main_r);
        if (fl & LT_UI_SPLIT_DOUBLE) {
            app->settings.sidebar_cols = 0;
            lt_app_settings_save(app);
            lt_ui_request_redraw(ui);
        } else if (cell_w != before) {
            app->settings.sidebar_cols = cell_w / 8;
            lt_ui_request_redraw(ui);
            if (!lt_ui_mouse_down(ui, LT_MB_LEFT)) { lt_app_settings_save(app); }    /* the keys */
        }
        if (fl & LT_UI_SPLIT_RELEASED) { lt_app_settings_save(app); }
        return;
    }
    fl = lt_ui_splitter_ex(ui, "sidebar", cr, 1, &dev, lt_ui_px(ui, SIDEBAR_MIN_W), cr.w - cr.w / 2 - sw,
                           side, main_r);
    if (fl & LT_UI_SPLIT_DOUBLE) {
        app->settings.sidebar_w = SIDEBAR_DEF_W;
        lt_app_settings_save(app);
        lt_ui_request_redraw(ui);
        return;
    }
    /* only a drag changes the setting: clamped to a small window, the width comes back in a
     * bigger one */
    if ((fl & LT_UI_SPLIT_MOVED) && dev != old) {
        app->settings.sidebar_w = (int)((lt_s64)dev * 100 / lt_ui_scale_pct(ui));
    }
    if (fl & LT_UI_SPLIT_RELEASED) { lt_app_settings_save(app); }
}

/* ------------------------------------------------------------------ */
void lt_app_frame(lt_app *app)
{
    lt_ui *ui = app->ui;
    lt_rect cr, side, main_r;
    char title[200];
    lt_units_set(app->settings.temp_unit, app->settings.press_unit, app->settings.afr_unit,
                 app->settings.metric);
    if (lt_dashx_kiosk_frame(app)) { return; }
    menubar(app);
    if (!lt_ui_cell_mode(ui)) { app_toolbar(app); }
    statusbar(app);
    cr = lt_ui_client_rect(ui);
    if (app->ini == NULL) {
        welcome(app, cr);                     /* the start screen needs the whole width */
    } else {
        if (app->settings.sidebar_on) {
            sidebar_split(app, cr, &side, &main_r);
            sidebar(app, side);
        } else {
            main_r = cr;
        }
        tab_area(app, main_r);
    }
    shortcuts(app);
    app_dialogs(app);
    lt_snprintf(title, sizeof(title), "clibretune%s%s",
                app->has_project ? " - " : "", app->has_project ? app->project.cfg.name : "");
    if (strcmp(title, app->title) != 0) {
        lt_strlcpy(app->title, title, sizeof(app->title));
        if (app->backend != NULL && app->backend->set_title != NULL) { app->backend->set_title(app->backend, title); }
    }
}

/* ------------------------------------------------------------------ */
/* window + main loop                                                  */
static void render_surface_new(lt_app *app);

static void init_surface(lt_app *app, int w, int h)
{
    /* a second screenshot of the same app (tests) replaces the first one's surface */
    lt_ui_destroy(app->ui);
    app->ui = NULL;
    lt_cells_free(&app->cells);
    lt_canvas_free(&app->canvas);
    if (app->cell_mode) {
        lt_cells_init(&app->cells, w, h);
        lt_gfx_init_cells(&app->gfx, &app->cells);
    } else {
        lt_canvas_init(&app->canvas, w, h);
        lt_gfx_init_canvas(&app->gfx, &app->canvas);
    }
    app->ui = lt_ui_create();
    lt_ui_set_backend(app->ui, app->backend);
    lt_ui_set_scale_pct(app->ui, app->scale_pct);
    lt_app_apply_theme(app, app->settings.theme);
    render_surface_new(app);
}

#define WIN_DEF_W 1280          /* stock LibreTune window, logical px */
#define WIN_DEF_H 800
#define WIN_MIN_W 1024
#define WIN_MIN_H 700

static int round25(double pct)
{
    return (int)(pct / 25.0 + 0.5) * 25;
}

int lt_app_pick_scale(const char *env, int setting_pct, double hint)
{
    int pct = 0;
    if (env != NULL && env[0] != '\0' && lt_stricmp(env, "auto") != 0) {
        pct = atoi(env);
        if (pct >= 1 && pct <= 3) { pct *= 100; }
    }
    if (pct <= 0) { pct = setting_pct; }
    if (pct <= 0) { pct = round25(hint * 100.0); }
    return LT_CLAMP(pct, 100, 300);
}

void lt_app_pick_window(const lt_app_settings *s, int pct, int scr_w, int scr_h,
                        int *w, int *h, int *x, int *y, int *flags)
{
    int lw = WIN_DEF_W, lh = WIN_DEF_H, pw, ph;
    *x = 0; *y = 0; *flags = 0;
    if (s->win_w >= WIN_MIN_W && s->win_h >= WIN_MIN_H && s->win_w <= 16384 && s->win_h <= 16384) {
        int sw = (int)((lt_s64)s->win_w * pct / 100), sh = (int)((lt_s64)s->win_h * pct / 100);
        if (scr_w <= 0 || scr_h <= 0 || (sw <= scr_w && sh <= scr_h)) { lw = s->win_w; lh = s->win_h; }
    }
    pw = (int)((lt_s64)lw * pct / 100);
    ph = (int)((lt_s64)lh * pct / 100);
    if (scr_w > 0 && scr_h > 0) {            /* never larger than the desktop */
        if (pw > scr_w) { pw = scr_w; }
        if (ph > scr_h) { ph = scr_h; }
    }
    *w = pw; *h = ph;
    if (s->win_pos) {
        int ok = 1;
        if (scr_w > 0 && scr_h > 0) {
            ok = s->win_x > -(pw - 100) && s->win_x < scr_w - 100 && s->win_y >= 0 && s->win_y < scr_h - 100;
        } else {
            ok = s->win_x >= 0 && s->win_y >= 0;
        }
        if (ok) { *x = s->win_x; *y = s->win_y; *flags |= LT_GEOM_POS; }
    }
    if (s->win_max) { *flags |= LT_GEOM_MAX; }
}

static void apply_min_size(lt_app *app)
{
    int sw = 0, sh = 0, mw = (int)((lt_s64)WIN_MIN_W * app->scale_pct / 100);
    int mh = (int)((lt_s64)WIN_MIN_H * app->scale_pct / 100);
    if (lt_backend_screen_size(app->backend, &sw, &sh)) {
        if (mw > sw) { mw = sw; }
        if (mh > sh) { mh = sh; }
    }
    lt_backend_set_min_size(app->backend, mw, mh);
}

int lt_app_detected_scale(lt_app *app)
{
    return lt_app_pick_scale(NULL, 0, lt_backend_scale_hint(app->backend));
}

void lt_app_set_scale_setting(lt_app *app, int pct)
{
    char *e = lt_plat_getenv("LT_SCALE");
    app->settings.scale_pct = pct == 0 ? 0 : LT_CLAMP(pct, 100, 300);
    app->scale_pct = lt_app_pick_scale(e, app->settings.scale_pct, lt_backend_scale_hint(app->backend));
    lt_free(e);
    if (app->ui != NULL) { lt_ui_set_scale_pct(app->ui, app->scale_pct); lt_ui_request_redraw(app->ui); }
    if (app->backend != NULL && !app->cell_mode) { apply_min_size(app); }
}

int lt_app_open_window(lt_app *app, const char *backend, int w, int h)
{
    lt_backend *be = lt_backend_select(backend != NULL ? backend : app->settings.backend);
    char *e, *dbg;
    double hint;
    int sw = 0, sh = 0, x, y, flags;
    if (be == NULL) { lt_err_set("no GUI backend available"); return -1; }
    hint = lt_backend_scale_hint(be);
    dbg = lt_plat_getenv("LT_SCALE_DEBUG");
    e = lt_plat_getenv("LT_SCALE");
    app->scale_pct = lt_app_pick_scale(e, app->settings.scale_pct, hint);
    app->backend = be;
    if (!be->cell_mode) {
        /* w x h is the default LOGICAL size; the saved size (if any) wins */
        (void)lt_backend_screen_size(be, &sw, &sh);
        lt_app_pick_window(&app->settings, app->scale_pct, sw, sh, &w, &h, &x, &y, &flags);
        apply_min_size(app);
        lt_backend_set_initial_geometry(be, x, y, flags);
    }
    if (dbg != NULL) {
        /* the whole decision in one place, for "why is my window small" reports */
        char setting[16];
        if (app->settings.scale_pct == 0) { lt_strlcpy(setting, "auto", sizeof(setting)); }
        else { lt_snprintf(setting, sizeof(setting), "%d%%", app->settings.scale_pct); }
        fprintf(stderr, "scale: build %s, backend %s, LT_SCALE=%s, Settings=%s, detected=%.2f"
                " -> using %d%%\n", lt_app_build_id(), be->name, e != NULL ? e : "(unset)",
                setting, hint, app->scale_pct);
        fprintf(stderr, "scale: screen %dx%d px, saved window %dx%d (logical), opening %dx%d px\n",
                sw, sh, app->settings.win_w, app->settings.win_h, w, h);
    }
    lt_free(dbg);
    lt_free(e);
    if (be->open(be, "clibretune", w, h) != 0) {
        lt_err_set("cannot open backend '%s': %s", be->name, lt_err_get());
        lt_backend_destroy(be);
        app->backend = NULL;
        return -1;
    }
    app->cell_mode = be->cell_mode ? 1 : 0;
    (void)lt_backend_set_icon(be, lt_app_icon_render_straight);
    be->size(be, &w, &h);
    init_surface(app, w, h);
    return 0;
}

/* remember window geometry (logical size) for the next start */
static void save_geometry(lt_app *app)
{
    lt_app_settings *s = &app->settings;
    int gx = 0, gy = 0, gm = 0, w = 0, h = 0, pct = app->scale_pct > 0 ? app->scale_pct : 100;
    if (app->backend == NULL || app->cell_mode || app->headless) { return; }
    if (lt_backend_get_geometry(app->backend, &gx, &gy, &gm)) {
        s->win_max = gm ? 1 : 0;
        s->win_x = gx; s->win_y = gy; s->win_pos = 1;
    }
    if (!s->win_max) {                       /* keep the last normal size while maximized */
        app->backend->size(app->backend, &w, &h);
        if (w > 0 && h > 0) {
            s->win_w = (int)((lt_s64)w * 100 / pct);
            s->win_h = (int)((lt_s64)h * 100 / pct);
        }
    }
}

/* Rendering mode. Pixel frames are retained (gfx_rec.c): the frame's draw calls are recorded and
 * only the screen tiles whose calls changed are rasterized; those tiles are also exactly what has
 * to be presented. LT_RENDER=immediate draws every call directly and finds the changed pixels by
 * comparing whole frames (lt_diff_rects). LT_RENDER_VERIFY=1 renders every retained frame a second
 * time from scratch and exits with status 3 at the first pixel that differs. LT_RENDER_FULL=1
 * re-renders every tile of every frame (benchmarks of full redraws: tools/bench_ui.sh --full). */
#define PRESENT_MAX_RECTS 48
typedef struct render_state {
    int init, retained, verify, full;
    lt_tiles *tiles;
    long verified;
    lt_rect rects[PRESENT_MAX_RECTS];
    int nrects;
    int be_owned;               /* app->canvas.px is the backend's memory (canvas_pixels) */
    int want_w, want_h;         /* window size in pixels (0: the canvas size) */
} render_state;

static void render_state_free(lt_app *app, void *state)
{
    render_state *rs = (render_state *)state;
    if (rs->be_owned) {
        /* backend memory: never freed by the app */
        app->canvas.px = NULL;
        rs->be_owned = 0;
    }
    if (rs->verify && rs->verified > 0) {
        fprintf(stderr, "render verify: %ld frames identical\n", rs->verified);
    }
    lt_tiles_free(rs->tiles);
    rs->tiles = NULL;
}

static render_state *render_get(lt_app *app)
{
    render_state *rs = (render_state *)lt_ext_state(app, "shell.render", sizeof(render_state),
                                                    render_state_free);
    if (!rs->init) {
        char *e = lt_plat_getenv("LT_RENDER");
        rs->init = 1;
        rs->retained = !(e != NULL && strcmp(e, "immediate") == 0);
        lt_free(e);
        e = lt_plat_getenv("LT_RENDER_VERIFY");
        rs->verify = e != NULL && e[0] != '0';
        lt_free(e);
        e = lt_plat_getenv("LT_RENDER_FULL");
        rs->full = e != NULL && e[0] != '0';
        lt_free(e);
        rs->tiles = lt_tiles_new();
    }
    return rs;
}

/* a new, blank surface (init_surface): tiles cached for the old one are stale */
static void render_surface_new(lt_app *app)
{
    lt_diff_invalidate(&app->diff);
    lt_tiles_invalidate(render_get(app)->tiles);
}

/* Present the frame. Backends that take rectangles get only the changed parts (the re-rendered
 * tiles in retained mode, else the 64x64 tiles that differ from the previously presented frame)
 * as a few merged rectangles; the others get their bounding box. Returns the number of pixels
 * handed to the backend. */
static double present_frame(lt_app *app, const render_state *rs, int retained)
{
    lt_backend *be = app->backend;
    lt_rect rects[PRESENT_MAX_RECTS];
    const lt_rect *rp = rects;
    int n, i;
    double px = 0.0;
    if (app->cell_mode) {
        be->present(be, NULL, &app->cells, app->gfx.dirty);
        return 0.0;
    }
    if (!be->rect_present && be->present_rects == NULL) {
        be->present(be, &app->canvas, NULL, app->gfx.dirty);
        return (double)app->gfx.dirty.w * (double)app->gfx.dirty.h;
    }
    if (retained) {
        n = rs->nrects;
        rp = rs->rects;
    } else {
        n = lt_diff_rects(&app->diff, &app->canvas, app->gfx.dirty, rects, PRESENT_MAX_RECTS);
    }
    lt_backend_present_rects(be, &app->canvas, rp, n);
    for (i = 0; i < n; i++) { px += (double)rp[i].w * (double)rp[i].h; }
    return px;
}

/* every pixel of the next frame must be rendered and presented */
static void canvas_replaced(lt_app *app, render_state *rs)
{
    lt_gfx_init_canvas(&app->gfx, &app->canvas);
    lt_diff_invalidate(&app->diff);
    lt_tiles_invalidate(rs->tiles);
}

/* Zero copy: draw straight into the memory the backend shows (canvas_pixels), when it has some.
 * A different pointer (or size) means the old contents are gone; going back to an app-owned
 * canvas likewise starts from scratch. Called before every pixel frame. */
static void canvas_acquire(lt_app *app, render_state *rs)
{
    lt_canvas *c = &app->canvas;
    int w, h;
    lt_u32 *px;
    if (app->backend == NULL || app->cell_mode) { return; }
    w = rs->want_w > 0 ? rs->want_w : c->w;
    h = rs->want_h > 0 ? rs->want_h : c->h;
    px = lt_backend_canvas_pixels(app->backend, w, h);
    if (px != NULL) {
        if (rs->be_owned && px == c->px && c->w == w && c->h == h) { return; }
        if (!rs->be_owned) { lt_canvas_free(c); }
        c->px = px; c->w = w; c->h = h; c->pitch = w;
        lt_canvas_touch(c);
        rs->be_owned = 1;
        canvas_replaced(app, rs);
    } else if (rs->be_owned) {
        c->px = NULL;
        rs->be_owned = 0;
        lt_canvas_init(c, w, h);
        canvas_replaced(app, rs);
    } else if (c->w != w || c->h != h) {
        lt_canvas_resize(c, w, h);
        canvas_replaced(app, rs);
    }
}

/* LT_PERF=1: per-second frame statistics on stderr (frame = draw + present: avg, 95th
 * percentile and max; draw and present averages; bytes handed to the backend per second; the
 * processor time of the frame, avg and 95th percentile, which a busy machine inflates far less
 * than the wall clock); in screenshot mode one summary line at the end. LT_PERF_SKIP=N leaves
 * the first N frames out (warm-up: caches, layout). */
typedef struct perf_stats {
    int on, init, skip;
    double t0, draw_sum, draw_max, pres_sum;
    double bytes;
    long frames;
    double *ft;                 /* frame times of this period (for the percentile) */
    double *ct;                 /* processor time of the same frames */
    long ft_cap;
} perf_stats;
static perf_stats g_perf;

static int perf_cmp(const void *a, const void *b)
{
    double x = *(const double *)a, y = *(const double *)b;
    return x < y ? -1 : (x > y ? 1 : 0);
}

static void perf_report(perf_stats *p, double now)
{
    if (p->frames > 0) {
        double span = now - p->t0, sum = 0.0, csum = 0.0, p95, mx;
        long i, k;
        if (span < 1.0) { span = 1.0; }
        qsort(p->ft, (size_t)p->frames, sizeof(double), perf_cmp);
        qsort(p->ct, (size_t)p->frames, sizeof(double), perf_cmp);
        for (i = 0; i < p->frames; i++) { sum += p->ft[i]; csum += p->ct[i]; }
        k = (p->frames * 95 + 99) / 100 - 1;
        if (k < 0) { k = 0; }
        p95 = p->ft[k];
        mx = p->ft[p->frames - 1];
        fprintf(stderr, "perf: %ld frames, frame avg %.3f p95 %.3f max %.3f ms, draw avg %.3f ms "
                "max %.3f ms, present avg %.3f ms, %.2f MB/s presented, cpu avg %.3f p95 %.3f ms\n",
                p->frames, sum / (double)p->frames, p95, mx, p->draw_sum / (double)p->frames,
                p->draw_max, p->pres_sum / (double)p->frames,
                p->bytes / (span / 1000.0) / 1048576.0, csum / (double)p->frames, p->ct[k]);
    }
    p->t0 = now; p->draw_sum = 0.0; p->draw_max = 0.0; p->pres_sum = 0.0;
    p->bytes = 0.0; p->frames = 0;
}

static void perf_add(perf_stats *p, double draw, double pres, double pixels, double cpu)
{
    if (p->skip > 0) { p->skip--; return; }
    if (p->frames >= p->ft_cap) {
        p->ft_cap = p->ft_cap < 256 ? 256 : p->ft_cap * 2;
        p->ft = (double *)lt_realloc(p->ft, (size_t)p->ft_cap * sizeof(double));
        p->ct = (double *)lt_realloc(p->ct, (size_t)p->ft_cap * sizeof(double));
    }
    p->ft[p->frames] = draw + pres;
    p->ct[p->frames] = cpu;
    p->draw_sum += draw; p->pres_sum += pres; p->bytes += pixels * 4.0;
    if (draw > p->draw_max) { p->draw_max = draw; }
    p->frames++;
}

static void run_frame(lt_app *app)
{
    perf_stats *p = &g_perf;
    render_state *rs = render_get(app);
    int retained = rs->retained && !app->cell_mode;
    double t0, t1, t2, tw, pixels = 0.0;
    clock_t c0 = clock();
    if (!p->init) {
        char *e = lt_plat_getenv("LT_PERF");
        p->init = 1;
        p->on = (e != NULL && e[0] != '\0' && e[0] != '0') ? 1 : 0;
        lt_free(e);
        e = lt_plat_getenv("LT_PERF_SKIP");
        p->skip = e != NULL ? atoi(e) : 0;
        lt_free(e);
        p->t0 = lt_plat_now_ms();
    }
    tw = lt_plat_now_ms();
    canvas_acquire(app, rs);            /* may wait for the window system: counted as present */
    t0 = lt_plat_now_ms();
    tw = t0 - tw;
    if (retained) {
        if (rs->full) { lt_tiles_invalidate(rs->tiles); }
        lt_tiles_begin(rs->tiles, &app->gfx);
    }
    lt_ui_begin(app->ui, &app->gfx, t0);
    lt_app_frame(app);
    lt_ui_end(app->ui);
    if (retained && lt_ui_frame_discarded(app->ui)) {
        /* nothing was drawn: the canvas keeps (and shows) the previous frame */
        lt_tiles_cancel(rs->tiles, &app->gfx);
        rs->nrects = 0;
        app->gfx.dirty = lt_rect_make(0, 0, 0, 0);
    } else if (retained) {
        rs->nrects = lt_tiles_end(rs->tiles, &app->gfx, rs->rects, PRESENT_MAX_RECTS);
    }
    t1 = lt_plat_now_ms();
    if (app->backend != NULL) {
        pixels = present_frame(app, rs, retained);
    } else if (p->on && !app->cell_mode) {      /* headless: still measure what would be presented */
        if (retained) {
            int i;
            for (i = 0; i < rs->nrects; i++) { pixels += (double)rs->rects[i].w * (double)rs->rects[i].h; }
        } else {
            lt_rect rr[PRESENT_MAX_RECTS];
            int n = lt_diff_rects(&app->diff, &app->canvas, app->gfx.dirty, rr, PRESENT_MAX_RECTS), i;
            for (i = 0; i < n; i++) { pixels += (double)rr[i].w * (double)rr[i].h; }
        }
    }
    lt_gfx_reset_dirty(&app->gfx);
    t2 = lt_plat_now_ms();
    if (retained && rs->verify) {
        int vx, vy;
        long bad = lt_tiles_verify(rs->tiles, &app->gfx, &vx, &vy);
        if (bad != 0) {
            fprintf(stderr, "render verify: frame %ld differs from a full render in %ld pixels "
                    "(first at %d,%d)\n", rs->verified + 1, bad, vx, vy);
            exit(3);
        }
        rs->verified++;
    }
    if (p->on) {
        perf_add(p, t1 - t0, t2 - t1 + tw, pixels,
                 (double)(clock() - c0) * 1000.0 / (double)CLOCKS_PER_SEC);
        if (!app->headless && t2 - p->t0 >= 1000.0) { perf_report(p, t2); }
    }
}

int lt_app_run(lt_app *app)
{
    lt_event ev;
    lt_backend *be = app->backend;
    int got, timeout, hint, frames = 0, max_frames = 0;
    double last_frame_ms = 0.0;
    char *fenv = lt_plat_getenv("LT_MAX_FRAMES");
    if (fenv != NULL) { max_frames = atoi(fenv); lt_free(fenv); }
    while (!app->quit) {
        hint = lt_ui_wait_hint_ms(app->ui);
        timeout = lt_ui_needs_redraw(app->ui) ? 0 : hint;
        {
            /* ECU link: wake when reply bytes are expected or the next poll is due */
            int sw = lt_app_service_wait_ms(app);
            if (sw >= 0 && (timeout < 0 || sw < timeout)) { timeout = sw; }
        }
        if (app->anim_ms > 0.0 && timeout != 0) {
            /* a live gauge view animates: wake when its next frame is due (no fixed sleep) */
            double left = app->anim_ms - (lt_plat_now_ms() - last_frame_ms);
            int lt = left <= 0.0 ? 0 : (int)left;
            if (timeout < 0 || lt < timeout) { timeout = lt; }
        }
        got = be->poll(be, &ev, timeout);
        while (got) {
            if (ev.type == LT_EV_QUIT) {
                lt_app_request_quit(app);
            } else if (ev.type == LT_EV_SCALE) {
                if (app->settings.scale_pct == 0) {
                    char *se = lt_plat_getenv("LT_SCALE");
                    app->scale_pct = lt_app_pick_scale(se, 0, (double)ev.x / 100.0);
                    lt_free(se);
                    lt_ui_set_scale_pct(app->ui, app->scale_pct);
                    apply_min_size(app);
                    lt_ui_request_redraw(app->ui);
                }
            } else if (ev.type == LT_EV_EXPOSE) {
                lt_diff_invalidate(&app->diff);      /* the window contents were lost */
                lt_tiles_invalidate(render_get(app)->tiles);
                lt_ui_request_redraw(app->ui);
            } else if (ev.type == LT_EV_RESIZE) {
                if (app->cell_mode) {
                    lt_cells_resize(&app->cells, ev.x, ev.y);
                    lt_gfx_init_cells(&app->gfx, &app->cells);
                } else if (ev.x > 0 && ev.y > 0) {
                    render_state *rs = render_get(app);
                    rs->want_w = ev.x; rs->want_h = ev.y;
                    if (!rs->be_owned) {
                        /* backend memory is never resized here: the next frame asks for it */
                        lt_canvas_resize(&app->canvas, ev.x, ev.y);
                        lt_gfx_init_canvas(&app->gfx, &app->canvas);
                    }
                }
                lt_ui_request_redraw(app->ui);
            } else {
                lt_ui_input(app->ui, &ev);
            }
            got = be->poll(be, &ev, 0);
        }
        if (lt_app_service(app)) { lt_ui_request_redraw(app->ui); }
        /* Redraw only when something changed (input, new ECU data, explicit
         * request) or when the toolkit's own timer (tooltips, toasts, caret
         * blink) has come due. Redrawing unconditionally every poll tick made
         * the app CPU-bound and input laggy. */
        if (lt_ui_needs_redraw(app->ui) ||
            (hint >= 0 && lt_plat_now_ms() - last_frame_ms >= (double)hint) ||
            (app->anim_ms > 0.0 && lt_plat_now_ms() - last_frame_ms >= app->anim_ms - 1.0)) {
            last_frame_ms = lt_plat_now_ms();
            app->anim_ms = 0.0;
            run_frame(app);
            frames++;
            if (max_frames > 0 && frames >= max_frames) { app->quit = 1; }
        }
    }
    save_geometry(app);
    lt_app_settings_save(app);
    return 0;
}

static void write_ppm(const lt_canvas *c, const char *path)
{
    FILE *f = fopen(path, "wb");
    int x, y;
    if (f == NULL) { return; }
    fprintf(f, "P6\n%d %d\n255\n", c->w, c->h);
    for (y = 0; y < c->h; y++) {
        for (x = 0; x < c->w; x++) {
            lt_u32 v = c->px[y * c->pitch + x];
            fputc((int)((v >> 16) & 255), f);
            fputc((int)((v >> 8) & 255), f);
            fputc((int)(v & 255), f);
        }
    }
    fclose(f);
}

/* LT_SHOT_SCRIPT (pixel screenshots, benchmarks): after the LT_SHOT_FRAMES frames, one frame per
 * token, in pixel coordinates: m:X/Y mouse move, d:X/Y left button down, u:X/Y up, w:X/Y/N wheel,
 * anything else is an LT_SHOT_KEYS key or text token (ctrl+tab, esc, text:12, ...). With LT_PERF
 * the statistics restart before the script, so they cover the scripted frames only; the token
 * "reset" (no frame) restarts them again, after setup steps. */
static void shot_script(lt_app *app, const char *script, int sleep_ms)
{
    const char *p = script;
    char tok[96];
    lt_event evs[24];
    if (g_perf.on) { perf_report(&g_perf, lt_plat_now_ms()); fflush(stderr); }
    while (*p != '\0') {
        size_t len = 0;
        int n = 0, k, a = 0, b = 0, c = 0;
        while (*p == ',' || *p == ' ') { p++; }
        while (*p != '\0' && *p != ' ' && *p != ',' && len + 1 < sizeof(tok)) { tok[len++] = *p++; }
        tok[len] = '\0';
        if (len == 0) { break; }
        if (strcmp(tok, "reset") == 0) {
            if (g_perf.on) { perf_report(&g_perf, lt_plat_now_ms()); fflush(stderr); }
            continue;
        }
        memset(evs, 0, sizeof(evs));
        if (len > 2 && tok[1] == ':' && strchr("mduw", tok[0]) != NULL) {
            sscanf(tok + 2, "%d/%d/%d", &a, &b, &c);
            evs[0].x = a; evs[0].y = b; evs[0].button = LT_MB_LEFT; evs[0].wheel = c;
            evs[0].type = tok[0] == 'm' ? LT_EV_MOUSE_MOVE : (tok[0] == 'd' ? LT_EV_MOUSE_DOWN :
                          (tok[0] == 'u' ? LT_EV_MOUSE_UP : LT_EV_WHEEL));
            n = 1;
        } else {
            n = lt_app_shot_parse(tok, evs, (int)LT_COUNTOF(evs));
        }
        lt_app_service(app);
        for (k = 0; k < n; k++) { lt_ui_input(app->ui, &evs[k]); }
        run_frame(app);
        if (sleep_ms > 0) { lt_plat_sleep_ms(sleep_ms); }
    }
}

int lt_app_screenshot(lt_app *app, const char *ppm_path, int w, int h, int frames)
{
    int i;
    char *click = lt_plat_getenv("LT_SHOT_CLICK");
    int cx = -1, cy = -1, button = LT_MB_LEFT, sleep_ms = 60;
    lt_event ev;
    lt_bool tty = lt_app_shot_is_tty();
    {
        char *sl = lt_plat_getenv("LT_SHOT_SLEEP");     /* ms between frames (default 60) */
        if (sl != NULL) { sleep_ms = atoi(sl); lt_free(sl); }
    }
    app->cell_mode = tty ? 1 : 0;
    app->headless = 1;
    {
        char *se = lt_plat_getenv("LT_SCALE");
        if (se == NULL) { se = lt_plat_getenv("LT_SHOT_SCALE"); }
        app->scale_pct = lt_app_pick_scale(se, app->settings.scale_pct, 1.0);
        lt_free(se);
    }
    init_surface(app, w, h);
    if (click == NULL) {
        click = lt_plat_getenv("LT_SHOT_RCLICK");   /* same, with the right mouse button */
        if (click != NULL) { button = LT_MB_RIGHT; }
    }
    if (click != NULL) { sscanf(click, "%d,%d", &cx, &cy); lt_free(click); }
    if (tty) {
        char *fr = lt_plat_getenv("LT_SHOT_FRAMES");      /* more frames = longer gauge history */
        if (fr != NULL && atoi(fr) > 0) { frames = atoi(fr); }
        lt_free(fr);
    }
    for (i = 0; i < frames; i++) {
        lt_app_service(app);
        if (cx >= 0 && i == frames - 3) {
            memset(&ev, 0, sizeof(ev));
            ev.type = LT_EV_MOUSE_MOVE; ev.x = cx; ev.y = cy; lt_ui_input(app->ui, &ev);
            run_frame(app);
            ev.type = LT_EV_MOUSE_DOWN; ev.button = button; lt_ui_input(app->ui, &ev);
            run_frame(app);
            ev.type = LT_EV_MOUSE_UP; lt_ui_input(app->ui, &ev);
        }
        run_frame(app);
        if (sleep_ms > 0) { lt_plat_sleep_ms(sleep_ms); }
    }
    if (tty) {
        char *keys = lt_plat_getenv("LT_SHOT_KEYS");
        if (keys != NULL) {
            lt_event evs[256];
            int n = lt_app_shot_parse(keys, evs, 256), k;
            for (k = 0; k < n; k++) {
                lt_ui_input(app->ui, &evs[k]);
                run_frame(app);
            }
            lt_free(keys);
            run_frame(app);
            run_frame(app);
        }
        {
            /* LT_SHOT_SETTLE=N: N more service+draw frames after the scripted keys, so that
             * asynchronous work started by them (network requests) can finish */
            char *se = lt_plat_getenv("LT_SHOT_SETTLE");
            int settle = se != NULL ? atoi(se) : 0;
            lt_free(se);
            for (i = 0; i < settle; i++) {
                lt_app_service(app);
                run_frame(app);
                lt_plat_sleep_ms(30);
            }
        }
        return lt_app_shot_write(&app->cells);
    }
    {
        char *sc = lt_plat_getenv("LT_SHOT_SCRIPT");
        if (sc != NULL) { shot_script(app, sc, sleep_ms); lt_free(sc); }
    }
    if (g_perf.on) { perf_report(&g_perf, lt_plat_now_ms()); }
    write_ppm(&app->canvas, ppm_path);
    return 0;
}
