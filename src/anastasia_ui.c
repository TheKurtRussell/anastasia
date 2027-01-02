/*
 * Anastasia UI — pure LVGL (no ESP-IDF / BSP dependencies).
 *
 * Builds the launcher shell: status bar, home grid (Clock / Settings), the
 * Clock app (digital + analog) and Settings (theme, clock mode, timezone).
 * Compiles for the Tab5 firmware and for the desktop LVGL simulator alike.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include "lvgl.h"
#include "anastasia_ui.h"
#include "ui_internal.h"
#include "chime.h"
#include "music.h"

/* ----------------------------------------------------------------------------
 * Themes (design tokens). Cobalt Blue is the default; Teal and Magenta ship too.
 * -------------------------------------------------------------------------- */
static const theme_t THEMES[] = {
    { "Cobalt Blue", 0x0B0F14, 0x151C24, 0xE7ECF0, 0x8E9AA6, 0x3B82F6 },
    { "Teal",        0x0E1214, 0x151C20, 0xE7ECEE, 0x99A3A7, 0x1D9E75 },
    { "Magenta",     0x120C12, 0x1E161E, 0xF0E7EE, 0xA6939F, 0xD4537E },
};

/* ----------------------------------------------------------------------------
 * App state
 * -------------------------------------------------------------------------- */
static int   g_theme   = 0;
static int   g_analog  = 0;
static int   g_tz      = -5;
static long  g_base    = 7 * 3600 + 4 * 60;   /* demo clock base 07:04:00 */
static long  g_elapsed = 0;

static lv_obj_t *s_root;
static lv_obj_t *s_status_time;
static lv_obj_t *s_content;
static lv_obj_t *s_digital;
static lv_obj_t *s_analog_face;
static lv_obj_t *s_hand_h, *s_hand_m, *s_hand_s;
static lv_point_precise_t s_pts_h[2], s_pts_m[2], s_pts_s[2];
static lv_obj_t *s_roll_h, *s_roll_m;
static lv_obj_t *s_wifi_pass_ta, *s_wifi_status_lbl, *s_wifi_detail_lbl, *s_wifi_list, *s_wifi_scan_lbl;
static char s_wifi_sel_ssid[33];
static bool s_wifi_filled;
static lv_obj_t *s_dash_batt, *s_dash_temp, *s_dash_cpu, *s_dash_ram, *s_dash_psram, *s_dash_up;
static lv_obj_t *s_pages, *s_dots;
static lv_obj_t *s_expr_label, *s_result_label, *s_degbtn_label;   /* calculator */
static lv_obj_t *s_cc, *s_cc_wifi, *s_cc_air, *s_cc_rot, *s_cc_snd;   /* control center */
static int  s_cc_drag_y0;       /* top-edge drag tracking */
static bool s_cc_drag_armed;
static int  s_rotation = 3;     /* see anastasia_host_display_rotate */

static void show_home(void);
static void show_clock(void);
static void show_settings(void);
static void show_set_time(void);
static void show_wifi(void);
static void show_dashboard(void);
static void show_calculator(void);
static void calc_build(void);
static void show_graph(void);
static lv_obj_t *back_button(lv_obj_t *parent);
static void dashboard_refresh(void);
static void cc_close(void);

static inline const theme_t *theme(void) { return &THEMES[g_theme]; }

int  ui_w(void) { return (int)lv_display_get_horizontal_resolution(lv_display_get_default()) - 40; }
int  ui_h(void) { return (int)lv_display_get_vertical_resolution(lv_display_get_default()) - 44 - 40; }
bool ui_portrait(void) { return ui_w() < ui_h(); }
static void (*s_rebuild)(void), (*s_save)(void);
void ui_on_rotate(void (*rebuild)(void), void (*save)(void)) { s_rebuild = rebuild; s_save = save; }

/* Scale an RGB hex colour by a factor (for icon gradients). */
static uint32_t shade(uint32_t c, float f)
{
    uint32_t r = (uint32_t)(((c >> 16) & 0xFF) * f);
    uint32_t g = (uint32_t)(((c >> 8) & 0xFF) * f);
    uint32_t b = (uint32_t)((c & 0xFF) * f);
    return (r << 16) | (g << 8) | b;
}

static const char *WEEKDAYS[7] = { "Sunday", "Monday", "Tuesday", "Wednesday",
                                   "Thursday", "Friday", "Saturday" };
static const char *MONTHS[12]  = { "January", "February", "March", "April", "May",
                                   "June", "July", "August", "September", "October",
                                   "November", "December" };

/* Current time: real RTC via the host, else the demo counter (simulator). */
static void get_now(anastasia_datetime_t *dt)
{
    if (anastasia_host_now(dt)) return;

    long t = (g_base + g_elapsed) % 86400;
    if (t < 0) t += 86400;
    dt->hour = (int)(t / 3600);
    dt->minute = (int)((t / 60) % 60);
    dt->second = (int)(t % 60);
    dt->year = 2026; dt->month = 12; dt->day = 30; dt->weekday = 3; /* demo date */
}

/* "7" for 0/12, 12-hour hour. */
static int hour12(int h) { return h % 12 ? h % 12 : 12; }

/* ----------------------------------------------------------------------------
 * Helpers
 * -------------------------------------------------------------------------- */
static lv_obj_t *card(lv_obj_t *parent)
{
    lv_obj_t *c = lv_obj_create(parent);
    lv_obj_set_style_bg_color(c, lv_color_hex(theme()->surface), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(c, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_border_width(c, 0, LV_PART_MAIN);
    lv_obj_set_style_radius(c, 16, LV_PART_MAIN);
    lv_obj_set_style_pad_all(c, 16, LV_PART_MAIN);
    return c;
}

static lv_obj_t *text(lv_obj_t *parent, const char *s, uint32_t color, const lv_font_t *font)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_label_set_text(l, s);
    lv_obj_set_style_text_color(l, lv_color_hex(color), LV_PART_MAIN);
    if (font) lv_obj_set_style_text_font(l, font, LV_PART_MAIN);
    return l;
}

/* ----------------------------------------------------------------------------
 * Status bar
 * -------------------------------------------------------------------------- */
static void build_statusbar(void)
{
    lv_obj_t *bar = lv_obj_create(s_root);
    lv_obj_set_size(bar, LV_PCT(100), 44);
    lv_obj_align(bar, LV_ALIGN_TOP_MID, 0, 0);
    lv_obj_set_style_bg_opa(bar, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(bar, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_hor(bar, 20, LV_PART_MAIN);
    lv_obj_clear_flag(bar, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *name = text(bar, "Anastasia", theme()->muted, NULL);
    lv_obj_align(name, LV_ALIGN_LEFT_MID, 0, 0);

    s_status_time = text(bar, "7:04 AM", theme()->text, NULL);
    lv_obj_align(s_status_time, LV_ALIGN_RIGHT_MID, 0, 0);
}

/* Clock in the status bar, with a mute mark while alarms would be silent. Only
 * touches the label when it changes, so nothing is redrawn every second. */
static void show_sound_status(void)
{
    if (!s_status_time) return;
    anastasia_datetime_t dt; get_now(&dt);
    bool mute = !anastasia_host_sound_get() || !anastasia_host_volume_get();
    char buf[32];
    snprintf(buf, sizeof(buf), "%s%d:%02d %s", mute ? LV_SYMBOL_MUTE "   " : "",
             hour12(dt.hour), dt.minute, dt.hour < 12 ? "AM" : "PM");
    if (strcmp(lv_label_get_text(s_status_time), buf) != 0) lv_label_set_text(s_status_time, buf);
}

/* ----------------------------------------------------------------------------
 * Navigation
 * -------------------------------------------------------------------------- */
static lv_obj_t *s_full, *s_trigger;           /* see ui_full; the swipe-down strip */
static void clear_content(void)
{
    ui_music_leave();
    ui_files_leave();
    ui_photos_leave();
    ui_org_leave();                 /* saves an open note before its text box goes away */
    s_digital = s_analog_face = NULL;
    s_hand_h = s_hand_m = s_hand_s = NULL;
    s_roll_h = s_roll_m = NULL;
    s_wifi_pass_ta = s_wifi_status_lbl = s_wifi_detail_lbl = NULL;
    s_wifi_list = s_wifi_scan_lbl = NULL;
    s_dash_batt = s_dash_temp = s_dash_cpu = s_dash_ram = s_dash_psram = s_dash_up = NULL;
    s_pages = s_dots = NULL;
    s_expr_label = s_result_label = s_degbtn_label = NULL;
    if (s_content) lv_obj_clean(s_content);
    if (s_full) { lv_obj_delete(s_full); s_full = NULL; }
    ui_on_rotate(show_home, NULL);
}

static void nav_home_cb(lv_event_t *e)      { (void)e; show_home(); }
static void nav_set_time_cb(lv_event_t *e)  { (void)e; show_set_time(); }
static void nav_wifi_cb(lv_event_t *e)      { (void)e; show_wifi(); }
static void nav_dashboard_cb(lv_event_t *e) { (void)e; show_dashboard(); }

/* Shared with the other UI files (ui_internal.h). */
const theme_t *ui_theme(void) { return theme(); }
lv_obj_t *ui_begin(void) { clear_content(); return s_content; }
void ui_go_home(void) { show_home(); }
int ui_rotation(void) { return s_rotation; }
lv_obj_t *ui_full(void)
{
    s_full = lv_obj_create(s_root);
    lv_obj_remove_style_all(s_full);
    lv_obj_set_size(s_full, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_color(s_full, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(s_full, LV_OPA_COVER, 0);
    lv_obj_clear_flag(s_full, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_move_to_index(s_full, lv_obj_get_index(s_trigger));
    return s_full;
}
lv_obj_t *ui_back_home(lv_obj_t *p) { return back_button(p); }
lv_obj_t *ui_card(lv_obj_t *p) { return card(p); }
lv_obj_t *ui_text(lv_obj_t *p, const char *s, uint32_t c, const lv_font_t *f) { return text(p, s, c, f); }
void ui_now(anastasia_datetime_t *dt) { get_now(dt); }
void ui_dark_keyboard(lv_obj_t *kb)
{
    lv_color_t s = lv_color_hex(theme()->surface), t = lv_color_hex(theme()->text);
    lv_obj_set_style_text_font(kb, &lv_font_montserrat_20, 0);
    lv_obj_set_style_bg_color(kb, lv_color_hex(theme()->bg), 0);
    lv_obj_set_style_bg_color(kb, lv_color_mix(t, s, 40), LV_PART_ITEMS);
    lv_obj_set_style_text_color(kb, t, LV_PART_ITEMS);
    lv_obj_set_style_shadow_width(kb, 0, LV_PART_ITEMS);
    lv_obj_set_style_bg_color(kb, s, LV_PART_ITEMS | LV_STATE_CHECKED);      /* shift, enter, arrows */
    lv_obj_set_style_text_color(kb, t, LV_PART_ITEMS | LV_STATE_CHECKED);
    lv_obj_set_style_bg_color(kb, lv_color_hex(theme()->accent), LV_PART_ITEMS | LV_STATE_PRESSED);
    lv_obj_set_style_bg_color(kb, lv_color_hex(theme()->accent), LV_PART_ITEMS | LV_STATE_CHECKED | LV_STATE_PRESSED);
}
void ui_close_control_center(void) { cc_close(); }

/* ----------------------------------------------------------------------------
 * App framework + iOS-style springboard. A registry drives swipeable pages of
 * app icons. Add an app = add one entry here plus its show_ function.
 * -------------------------------------------------------------------------- */
typedef struct {
    const char *name;
    const char *icon;      /* an LV_SYMBOL_* */
    uint32_t    color;     /* icon gradient base colour */
    void (*open)(void);
} app_entry_t;

#define ICON_CAMERA "camera"                          /* drawn: the font has none */
static const app_entry_t APPS[] = {
    { "Clock",      LV_SYMBOL_BELL,     0x0A84FF, show_clock      },
    { "Calendar",   NULL,               0xFF453A, show_calendar   },   /* icon = today's date */
    { "Notes",      LV_SYMBOL_EDIT,     0xE0A800, show_notes      },
    { "Reminders",  LV_SYMBOL_LIST,     0x30A14E, show_reminders  },
    { "Music",      LV_SYMBOL_AUDIO,    0xFF2D55, show_music      },
    { "Camera",     ICON_CAMERA,        0x636366, show_camera     },
    { "Photos",     LV_SYMBOL_IMAGE,    0x32ADE6, show_photos     },
    { "Files",      LV_SYMBOL_DIRECTORY, 0x5E5CE6, show_files      },
    { "Calculator", LV_SYMBOL_PLUS,     0xFF9F0A, show_calculator },
    { "Settings",   LV_SYMBOL_SETTINGS, 0x8E8E93, show_settings   },
};
#define APP_COUNT   ((int)(sizeof(APPS) / sizeof(APPS[0])))
#define APPS_PER_PAGE (ui_portrait() ? 20 : 12)     /* 4 x 5, or 6 x 2 */

static void app_open_cb(lv_event_t *e)
{
    const app_entry_t *app = (const app_entry_t *)lv_event_get_user_data(e);
    if (app && app->open) app->open();
}

/* One iOS-style icon: rounded gradient square (the tap target) + label below. */
static void app_icon(lv_obj_t *page, const app_entry_t *app)
{
    lv_obj_t *cell = lv_obj_create(page);
    lv_obj_remove_style_all(cell);
    lv_obj_set_size(cell, 132, 148);
    lv_obj_set_flex_flow(cell, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(cell, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_clear_flag(cell, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_clear_flag(cell, LV_OBJ_FLAG_CLICKABLE);

    lv_obj_t *icon = lv_button_create(cell);
    lv_obj_set_size(icon, 106, 106);
    lv_obj_set_style_radius(icon, 26, LV_PART_MAIN);
    lv_obj_set_style_border_width(icon, 0, LV_PART_MAIN);
    lv_obj_set_style_bg_color(icon, lv_color_hex(app->color), LV_PART_MAIN);
    lv_obj_set_style_bg_grad_color(icon, lv_color_hex(shade(app->color, 0.62f)), LV_PART_MAIN);
    lv_obj_set_style_bg_grad_dir(icon, LV_GRAD_DIR_VER, LV_PART_MAIN);
    lv_obj_set_ext_click_area(icon, 12);
    lv_obj_add_event_cb(icon, app_open_cb, LV_EVENT_CLICKED, (void *)app);
    lv_obj_set_flex_flow(icon, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(icon, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_clear_flag(icon, LV_OBJ_FLAG_SCROLLABLE);
    if (app->icon && !strcmp(app->icon, ICON_CAMERA)) {
        static const struct { int x, y, w, h, r; uint32_t c; } P[] = {
            { 41, 27, 24, 14, 5, 0xFFFFFF }, { 23, 35, 60, 42, 10, 0xFFFFFF }, { 41, 44, 24, 24, 12, 0x48484A }, { 47, 50, 12, 12, 6, 0xFFFFFF } };
        for (int i = 0; i < 4; i++) {
            lv_obj_t *o = ui_plain(icon, P[i].x, P[i].y, P[i].w, P[i].h);
            lv_obj_add_flag(o, LV_OBJ_FLAG_IGNORE_LAYOUT); lv_obj_align(o, LV_ALIGN_CENTER, P[i].x + P[i].w / 2 - 53, P[i].y + P[i].h / 2 - 53);
            lv_obj_set_style_radius(o, P[i].r, 0); lv_obj_set_style_bg_color(o, lv_color_hex(P[i].c), 0); lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
        }
    } else if (app->icon) text(icon, app->icon, 0xFFFFFF, &lv_font_montserrat_28);
    else {
        anastasia_datetime_t dt; get_now(&dt);
        char day[4]; snprintf(day, sizeof(day), "%d", dt.day % 100);
        text(icon, day, 0xFFFFFF, &lv_font_montserrat_48);
    }

    lv_obj_t *lbl = text(cell, app->name, theme()->text, NULL);
    lv_obj_set_style_pad_top(lbl, 8, LV_PART_MAIN);
}

static void pages_changed_cb(lv_event_t *e)
{
    (void)e;
    if (!s_pages || !s_dots) return;
    lv_obj_t *act = lv_tileview_get_tile_act(s_pages);
    int idx = act ? (int)(intptr_t)lv_obj_get_user_data(act) : 0;
    uint32_t n = lv_obj_get_child_count(s_dots);
    for (uint32_t i = 0; i < n; i++) {
        lv_obj_t *d = lv_obj_get_child(s_dots, i);
        bool on = ((int)i == idx);
        lv_obj_set_style_bg_color(d, lv_color_hex(on ? theme()->text : theme()->muted), 0);
        lv_obj_set_style_opa(d, on ? LV_OPA_COVER : LV_OPA_50, 0);
    }
}

static void show_home(void)
{
    clear_content();

    int pages = (APP_COUNT + APPS_PER_PAGE - 1) / APPS_PER_PAGE;
    if (pages < 1) pages = 1;

    s_pages = lv_tileview_create(s_content);
    lv_obj_remove_style_all(s_pages);
    lv_obj_set_size(s_pages, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_opa(s_pages, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_add_event_cb(s_pages, pages_changed_cb, LV_EVENT_VALUE_CHANGED, NULL);

    for (int p = 0; p < pages; p++) {
        lv_obj_t *tile = lv_tileview_add_tile(s_pages, (uint8_t)p, 0, LV_DIR_HOR);
        lv_obj_set_user_data(tile, (void *)(intptr_t)p);
        bool pt = ui_portrait();                       /* portrait fills from the top left */
        lv_obj_set_style_pad_all(tile, pt ? 28 : 48, LV_PART_MAIN);
        lv_obj_set_style_pad_row(tile, pt ? 48 : 24, LV_PART_MAIN);
        lv_obj_set_style_pad_column(tile, pt ? 32 : 44, LV_PART_MAIN);
        lv_obj_set_flex_flow(tile, LV_FLEX_FLOW_ROW_WRAP);
        lv_obj_set_flex_align(tile, pt ? LV_FLEX_ALIGN_START : LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER,
                              pt ? LV_FLEX_ALIGN_START : LV_FLEX_ALIGN_CENTER);
        lv_obj_clear_flag(tile, LV_OBJ_FLAG_SCROLLABLE);
        for (int i = p * APPS_PER_PAGE; i < APP_COUNT && i < (p + 1) * APPS_PER_PAGE; i++)
            app_icon(tile, &APPS[i]);
    }

    /* Page dots. */
    s_dots = lv_obj_create(s_content);
    lv_obj_remove_style_all(s_dots);
    lv_obj_set_size(s_dots, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_align(s_dots, LV_ALIGN_BOTTOM_MID, 0, -14);
    lv_obj_set_flex_flow(s_dots, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_gap(s_dots, 10, LV_PART_MAIN);
    lv_obj_clear_flag(s_dots, LV_OBJ_FLAG_SCROLLABLE);
    for (int p = 0; p < pages; p++) {
        lv_obj_t *d = lv_obj_create(s_dots);
        lv_obj_remove_style_all(d);
        lv_obj_set_size(d, 10, 10);
        lv_obj_set_style_radius(d, LV_RADIUS_CIRCLE, LV_PART_MAIN);
        lv_obj_set_style_bg_opa(d, LV_OPA_COVER, LV_PART_MAIN);
        lv_obj_set_style_bg_color(d, lv_color_hex(p == 0 ? theme()->text : theme()->muted), LV_PART_MAIN);
        lv_obj_set_style_opa(d, p == 0 ? LV_OPA_COVER : LV_OPA_50, LV_PART_MAIN);
    }
    if (pages < 2) lv_obj_add_flag(s_dots, LV_OBJ_FLAG_HIDDEN);
}

/* ----------------------------------------------------------------------------
 * Clock app
 * -------------------------------------------------------------------------- */
static lv_obj_t *back_button(lv_obj_t *parent)
{
    lv_obj_t *b = lv_button_create(parent);
    lv_obj_set_style_bg_color(b, lv_color_hex(theme()->surface), LV_PART_MAIN);
    lv_obj_set_style_border_width(b, 0, LV_PART_MAIN);
    /* Big, explicit target placed a little down from the top so neither the
     * button nor its extended hit area overlaps the Control Center strip
     * (top 44px) — that overlap was the "tap at just the right place" dead zone. */
    lv_obj_set_size(b, 168, 60);
    lv_obj_align(b, LV_ALIGN_TOP_LEFT, 0, 6);
    lv_obj_add_event_cb(b, nav_home_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_set_ext_click_area(b, 18);
    lv_obj_t *l = text(b, LV_SYMBOL_LEFT "  Home", theme()->text, &lv_font_montserrat_20);
    lv_obj_center(l);
    return b;
}

static void analog_tick(void)
{
    if (!s_analog_face || !s_hand_h) return;
    anastasia_datetime_t dt; get_now(&dt);
    int h = dt.hour, m = dt.minute, s = dt.second;
    lv_coord_t cx = lv_obj_get_width(s_analog_face) / 2;
    lv_coord_t cy = lv_obj_get_height(s_analog_face) / 2;
    float ah = (float)((h % 12) * 30 + m * 0.5f) * (float)M_PI / 180.0f;
    float am = (float)(m * 6) * (float)M_PI / 180.0f;
    float as = (float)(s * 6) * (float)M_PI / 180.0f;

    s_pts_h[0].x = cx; s_pts_h[0].y = cy;
    s_pts_h[1].x = cx + (lv_coord_t)(sinf(ah) * 55); s_pts_h[1].y = cy - (lv_coord_t)(cosf(ah) * 55);
    s_pts_m[0].x = cx; s_pts_m[0].y = cy;
    s_pts_m[1].x = cx + (lv_coord_t)(sinf(am) * 80); s_pts_m[1].y = cy - (lv_coord_t)(cosf(am) * 80);
    s_pts_s[0].x = cx; s_pts_s[0].y = cy;
    s_pts_s[1].x = cx + (lv_coord_t)(sinf(as) * 90); s_pts_s[1].y = cy - (lv_coord_t)(cosf(as) * 90);

    lv_line_set_points(s_hand_h, s_pts_h, 2);
    lv_line_set_points(s_hand_m, s_pts_m, 2);
    lv_line_set_points(s_hand_s, s_pts_s, 2);
}

static lv_obj_t *make_hand(lv_obj_t *face, int w, uint32_t color)
{
    lv_obj_t *ln = lv_line_create(face);
    lv_obj_set_style_line_width(ln, w, LV_PART_MAIN);
    lv_obj_set_style_line_color(ln, lv_color_hex(color), LV_PART_MAIN);
    lv_obj_set_style_line_rounded(ln, true, LV_PART_MAIN);
    return ln;
}

static void show_clock(void)
{
    clear_content();
    ui_on_rotate(show_clock, NULL);
    back_button(s_content);

    if (!g_analog) {
        anastasia_datetime_t dt; get_now(&dt);
        char buf[16];
        snprintf(buf, sizeof(buf), "%d:%02d:%02d", hour12(dt.hour), dt.minute, dt.second);
        s_digital = text(s_content, buf, theme()->text, &lv_font_montserrat_48);
        lv_obj_align(s_digital, LV_ALIGN_CENTER, 0, -10);
        char datebuf[48];
        snprintf(datebuf, sizeof(datebuf), "%s, %s %d",
                 WEEKDAYS[dt.weekday % 7], MONTHS[(dt.month + 11) % 12], dt.day);
        lv_obj_t *d = text(s_content, datebuf, theme()->muted, NULL);
        lv_obj_align(d, LV_ALIGN_CENTER, 0, 40);
    } else {
        s_analog_face = lv_obj_create(s_content);
        lv_obj_set_size(s_analog_face, 220, 220);
        lv_obj_center(s_analog_face);
        lv_obj_set_style_radius(s_analog_face, LV_RADIUS_CIRCLE, LV_PART_MAIN);
        lv_obj_set_style_bg_color(s_analog_face, lv_color_hex(theme()->surface), LV_PART_MAIN);
        lv_obj_set_style_border_width(s_analog_face, 2, LV_PART_MAIN);
        lv_obj_set_style_border_color(s_analog_face, lv_color_hex(theme()->muted), LV_PART_MAIN);
        lv_obj_clear_flag(s_analog_face, LV_OBJ_FLAG_SCROLLABLE);
        s_hand_h = make_hand(s_analog_face, 6, theme()->text);
        s_hand_m = make_hand(s_analog_face, 4, theme()->text);
        s_hand_s = make_hand(s_analog_face, 2, theme()->accent);
        analog_tick();
    }
}

/* ----------------------------------------------------------------------------
 * Calculator  (expression-based, scientific)
 * Shows the full expression chain; evaluates with proper precedence via a
 * small recursive-descent parser (functions, constants, ^, parentheses).
 * -------------------------------------------------------------------------- */
#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif
#ifndef M_E
#define M_E 2.71828182845904523536
#endif

static char      s_expr[160];         /* the expression being built (the chain) */
static char      s_result[40];        /* live preview / committed result */
static bool      s_calc_committed;    /* last action was '=' */
static bool      s_calc_deg = true;   /* trig in degrees */

/* ---- recursive-descent evaluator --------------------------------------- */
static const char *s_ep;              /* parse cursor */
static bool        s_eok;             /* parse still valid */
static double      s_px;              /* value of x */
static int         s_pdepth;          /* nesting guard: the device stack is small */
static double parse_expr(void);

static void p_sp(void) { while (*s_ep == ' ') s_ep++; }

static double p_primary(void)
{
    p_sp();
    if (*s_ep == '(') {
        if (s_pdepth >= 24) { s_eok = false; return 0; }
        s_ep++; s_pdepth++; double v = parse_expr(); s_pdepth--; p_sp();
        if (*s_ep == ')') s_ep++; else if (*s_ep) s_eok = false;
        return v;
    }
    if (!strncmp(s_ep, "asin", 4)) { s_ep += 4; double a = p_primary(); return s_calc_deg ? asin(a) * 180.0 / M_PI : asin(a); }
    if (!strncmp(s_ep, "acos", 4)) { s_ep += 4; double a = p_primary(); return s_calc_deg ? acos(a) * 180.0 / M_PI : acos(a); }
    if (!strncmp(s_ep, "atan", 4)) { s_ep += 4; double a = p_primary(); return s_calc_deg ? atan(a) * 180.0 / M_PI : atan(a); }
    if (!strncmp(s_ep, "sqrt", 4)) { s_ep += 4; return sqrt(p_primary()); }
    if (!strncmp(s_ep, "sin",  3)) { s_ep += 3; double a = p_primary(); return sin(s_calc_deg ? a * M_PI / 180.0 : a); }
    if (!strncmp(s_ep, "cos",  3)) { s_ep += 3; double a = p_primary(); return cos(s_calc_deg ? a * M_PI / 180.0 : a); }
    if (!strncmp(s_ep, "tan",  3)) { s_ep += 3; double a = p_primary(); return tan(s_calc_deg ? a * M_PI / 180.0 : a); }
    if (!strncmp(s_ep, "log",  3)) { s_ep += 3; return log10(p_primary()); }
    if (!strncmp(s_ep, "ln",   2)) { s_ep += 2; return log(p_primary()); }
    if (!strncmp(s_ep, "pi",   2)) { s_ep += 2; return M_PI; }
    if (*s_ep == 'e') { s_ep++; return M_E; }
    if (*s_ep == 'x') { s_ep++; return s_px; }
    /* Number. Only a capital E is an exponent (as calc_fmt writes it), so that
     * "2e+3" means 2*e + 3; and "0x" must not be read as hexadecimal. */
    size_t n = strspn(s_ep, "0123456789."), k = n;
    if (n && s_ep[n] == 'E') { k++; if (s_ep[k] == '+' || s_ep[k] == '-') k++; k += strspn(s_ep + k, "0123456789"); }
    char num[48], *end;
    if (!n || k >= sizeof(num)) { s_eok = false; return 0; }
    memcpy(num, s_ep, k); num[k] = 0;
    double v = strtod(num, &end);
    if (*end) { s_eok = false; return 0; }
    s_ep += k; return v;
}

static double p_unary(void);
static double p_power(void)
{
    double b = p_primary(); p_sp();
    if (*s_ep == '^') {                                        /* right assoc */
        if (s_pdepth >= 24) { s_eok = false; return 0; }
        s_ep++; s_pdepth++; double e = p_unary(); s_pdepth--;
        return pow(b, e);
    }
    return b;
}
static double p_unary(void)
{
    p_sp();
    if (*s_ep == '-' || *s_ep == '+') {
        bool neg = false;
        for (; *s_ep == '-' || *s_ep == '+'; s_ep++) neg ^= *s_ep == '-';
        double v = p_power(); return neg ? -v : v;
    }
    return p_power();
}
static double p_term(void)
{
    double v = p_unary(); p_sp();
    /* "2x", "2pi", "3(x+1)", "(a)(b)": a missing operator means multiply. */
    while (*s_ep == '*' || *s_ep == '/' || *s_ep == '(' || (*s_ep >= 'a' && *s_ep <= 'z')) {
        bool implied = *s_ep != '*' && *s_ep != '/';
        char op = implied ? '*' : *s_ep++; double r = implied ? p_power() : p_unary();
        if (!s_eok) return 0;
        if (op == '*') v *= r; else v = (r != 0.0) ? v / r : NAN;
        p_sp();
    }
    return v;
}
static double parse_expr(void)
{
    double v = p_term(); p_sp();
    while (*s_ep == '+' || *s_ep == '-') {
        char op = *s_ep++; double r = p_term();
        if (op == '+') v += r; else v -= r;
        p_sp();
    }
    return v;
}
/* False only if the text is not a valid expression; *out may be NAN/INF. */
static bool calc_fx(const char *expr, double x, double *out)
{
    if (!expr[0]) return false;
    s_ep = expr; s_eok = true; s_px = x; s_pdepth = 0;
    *out = parse_expr(); p_sp();
    return s_eok && *s_ep == 0;
}
static bool calc_has_x(void) { return strchr(s_expr, 'x') != NULL; }
static bool calc_eval(const char *expr, double *out)
{
    return !strchr(expr, 'x') && calc_fx(expr, 0, out) && isfinite(*out);
}

static void calc_fmt(double v, char *out, size_t n)
{
    if (fabs(v) < 1e15 && v == (double)(long long)v) snprintf(out, n, "%lld", (long long)v);
    else {
        snprintf(out, n, "%.10g", v);
        char *e = strchr(out, 'e'); if (e) *e = 'E';   /* lower-case e is the constant */
    }
}

/* ---- input + display --------------------------------------------------- */
#define CALC_TEXT_W (ui_portrait() ? ui_w() - 48 : 992)     /* usable width inside the display card */

/* Chain on top, answer below. A chain wider than the card keeps its newest end
 * visible. The answer is blank while the expression is incomplete ("2*8+"). */
static void calc_refresh(void)
{
    if (s_expr_label) {
        char shown[sizeof(s_expr) + 4];
        const char *tail = s_expr;
        snprintf(shown, sizeof(shown), "%s", tail);
        lv_point_t sz;
        for (;;) {
            lv_text_get_size(&sz, shown, &lv_font_montserrat_28, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
            if (sz.x <= CALC_TEXT_W || !*tail) break;
            tail++;
            snprintf(shown, sizeof(shown), "...%s", tail);
        }
        lv_label_set_text(s_expr_label, shown);
    }
    if (s_result_label) {
        lv_label_set_text(s_result_label, s_result[0] ? s_result : s_expr[0] ? "" : "0");
        lv_obj_set_style_text_color(s_result_label,
            lv_color_hex(s_calc_committed ? theme()->text : theme()->muted), 0);
    }
}

/* Delete the last key press, so "sin(" goes in one tap rather than four. */
static void calc_backspace(void)
{
    static const char *const MULTI[] = { "asin(", "acos(", "atan(", "sqrt(", "sin(", "cos(",
                                         "tan(", "log(", "ln(", "/100", "pi" };
    size_t n = strlen(s_expr);
    for (size_t i = 0; i < sizeof(MULTI) / sizeof(MULTI[0]); i++) {
        size_t m = strlen(MULTI[i]);
        if (n >= m && !strcmp(s_expr + n - m, MULTI[i])) { s_expr[n - m] = 0; return; }
    }
    if (n) s_expr[n - 1] = 0;
}

/* Live answer under the chain; a function of x points at the Graph key. */
static void calc_preview(void)
{
    double v;
    s_result[0] = 0;
    if (calc_has_x()) { if (calc_fx(s_expr, 1, &v)) strcpy(s_result, "f(x)"); }
    else if (calc_eval(s_expr, &v)) calc_fmt(v, s_result, sizeof(s_result));
}

static void calc_input(const char *tok)
{
    if (!strcmp(tok, "DEG")) {
        s_calc_deg = !s_calc_deg;
        if (s_degbtn_label) lv_label_set_text(s_degbtn_label, s_calc_deg ? "DEG" : "RAD");
        if (!s_calc_committed || strcmp(s_result, "Error")) calc_preview();
        calc_refresh(); return;
    }
    if (!strcmp(tok, "C")) { s_expr[0] = 0; s_result[0] = 0; s_calc_committed = false; calc_refresh(); return; }
    if (!strcmp(tok, "GRAPH")) {
        double v;
        if (calc_fx(s_expr, 1, &v)) { show_graph(); return; }
        strcpy(s_result, s_expr[0] ? "Error" : "Try x^2"); s_calc_committed = s_expr[0] != 0;
        calc_refresh(); return;
    }
    if (!strcmp(tok, "=")) {
        double v;
        if (!s_expr[0]) return;
        if (calc_has_x() && calc_fx(s_expr, 1, &v)) { show_graph(); return; }
        if (calc_eval(s_expr, &v)) calc_fmt(v, s_result, sizeof(s_result));
        else strcpy(s_result, "Error");
        s_calc_committed = true; calc_refresh(); return;
    }
    if (!strcmp(tok, "B")) {
        if (s_calc_committed) { s_expr[0] = 0; s_result[0] = 0; }
        else calc_backspace();
    } else {
        bool isop = strchr("+-*/^", tok[0]) != NULL;     /* includes /100 */
        if (s_calc_committed) {
            if (isop && s_result[0] && strcmp(s_result, "Error") != 0)
                snprintf(s_expr, sizeof(s_expr), (tok[0] == '^' && s_result[0] == '-') ? "(%s)" : "%s", s_result);
            else s_expr[0] = 0;
        }
        if (strlen(s_expr) + strlen(tok) < sizeof(s_expr) - 1) strcat(s_expr, tok);
    }
    s_calc_committed = false;
    calc_preview();
    calc_refresh();
}

static void calc_btn_cb(lv_event_t *e)
{
    calc_input((const char *)lv_event_get_user_data(e));
}

static lv_obj_t *calc_button(lv_obj_t *grid, const char *label, const char *token, uint32_t color)
{
    lv_obj_t *b = lv_button_create(grid);
    lv_obj_set_size(b, ui_portrait() ? 126 : 156, ui_portrait() ? 124 : 88);
    lv_obj_set_style_bg_color(b, lv_color_hex(color), LV_PART_MAIN);
    lv_obj_set_style_border_width(b, 0, LV_PART_MAIN);
    lv_obj_set_style_radius(b, 14, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(b, 0, LV_PART_MAIN);
    lv_obj_add_event_cb(b, calc_btn_cb, LV_EVENT_CLICKED, (void *)token);
    lv_obj_t *l = text(b, label, 0xFFFFFF, &lv_font_montserrat_28);
    lv_obj_center(l);
    return l;
}

static void show_calculator(void)
{
    s_expr[0] = 0; s_result[0] = 0; s_calc_committed = false;
    calc_build();
}

/* Build the screen around the current expression (kept when back from a graph). */
static void calc_build(void)
{
    clear_content();
    ui_on_rotate(calc_build, NULL);
    lv_obj_t *bk = back_button(s_content);
    if (!s_calc_committed) calc_preview();

    /* Graph key, under Home */
    lv_obj_t *gb = lv_obj_get_parent(calc_button(s_content, "Graph", "GRAPH", theme()->accent));
    lv_obj_set_size(gb, 168, 52);
    if (ui_portrait()) { lv_obj_set_height(gb, 60); lv_obj_align(gb, LV_ALIGN_TOP_RIGHT, 0, 6); }
    else lv_obj_align(gb, LV_ALIGN_TOP_LEFT, 0, 84);

    /* Two-line display. Each line has its own row: 32px chain + 54px answer in
     * a 136px card with 16px padding (104px inside), so they cannot overlap. */
    lv_obj_t *disp = card(s_content);
    lv_obj_set_size(disp, ui_portrait() ? ui_w() : 1040, 136);
    lv_obj_align(disp, LV_ALIGN_TOP_RIGHT, 0, ui_portrait() ? 84 : 0);
    lv_obj_clear_flag(disp, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_clear_flag(disp, LV_OBJ_FLAG_CLICKABLE);
    s_expr_label = text(disp, "", theme()->text, &lv_font_montserrat_28);
    lv_obj_align(s_expr_label, LV_ALIGN_TOP_RIGHT, -8, 0);
    s_result_label = text(disp, "0", theme()->text, &lv_font_montserrat_48);
    lv_obj_align(s_result_label, LV_ALIGN_BOTTOM_RIGHT, -8, 0);

    /* Scientific keypad: 7 columns x 5 rows, or 5 x 7 in portrait. */
    lv_obj_t *grid = lv_obj_create(s_content);
    lv_obj_remove_style_all(grid);
    lv_obj_set_size(grid, ui_portrait() ? ui_w() : 1164, ui_portrait() ? 952 : 488);
    lv_obj_align(grid, LV_ALIGN_TOP_MID, 0, ui_portrait() ? 236 : 148);
    lv_obj_set_flex_flow(grid, LV_FLEX_FLOW_ROW_WRAP);
    lv_obj_set_flex_align(grid, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_gap(grid, 12, LV_PART_MAIN);
    lv_obj_clear_flag(grid, LV_OBJ_FLAG_SCROLLABLE);

    typedef struct { const char *label, *token; } ckey_t;
    static const ckey_t WIDE[35] = {
        {"DEG","DEG"}, {"(","("}, {")",")"}, {"C","C"}, {LV_SYMBOL_BACKSPACE,"B"}, {"%","/100"}, {"/","/"},
        {"sin","sin("}, {"cos","cos("}, {"tan","tan("}, {"7","7"}, {"8","8"}, {"9","9"}, {"*","*"},
        {"asin","asin("}, {"acos","acos("}, {"atan","atan("}, {"4","4"}, {"5","5"}, {"6","6"}, {"-","-"},
        {"ln","ln("}, {"log","log("}, {"sqrt","sqrt("}, {"1","1"}, {"2","2"}, {"3","3"}, {"+","+"},
        {"pi","pi"}, {"e","e"}, {"^","^"}, {"0","0"}, {".","."}, {"x","x"}, {"=","="},
    }, TALL[35] = {
        {"sin","sin("}, {"cos","cos("}, {"tan","tan("}, {"ln","ln("}, {"log","log("},
        {"asin","asin("}, {"acos","acos("}, {"atan","atan("}, {"sqrt","sqrt("}, {"^","^"},
        {"(","("}, {")",")"}, {"pi","pi"}, {"e","e"}, {"%","/100"},
        {"C","C"}, {"7","7"}, {"8","8"}, {"9","9"}, {"/","/"},
        {LV_SYMBOL_BACKSPACE,"B"}, {"4","4"}, {"5","5"}, {"6","6"}, {"*","*"},
        {"x","x"}, {"1","1"}, {"2","2"}, {"3","3"}, {"-","-"},
        {"DEG","DEG"}, {"0","0"}, {".","."}, {"=","="}, {"+","+"},
    };
    for (int i = 0; i < 35; i++) {
        const ckey_t *k = ui_portrait() ? &TALL[i] : &WIDE[i];
        bool digit = (k->token[0] >= '0' && k->token[0] <= '9') || k->token[0] == '.';
        bool oper  = strlen(k->token) == 1 && strchr("+-*/=", k->token[0]);
        bool deg   = !strcmp(k->token, "DEG");
        lv_obj_t *l = calc_button(grid, deg && !s_calc_deg ? "RAD" : k->label, k->token,
                                  digit ? theme()->surface : oper ? theme()->accent : 0x636366);
        if (deg) s_degbtn_label = l;
    }

    calc_refresh();
    lv_obj_move_foreground(bk);   /* keep Back tappable above everything */
}

/* ----------------------------------------------------------------------------
 * Graph  (plots y = f(x) for the calculator's current expression)
 * Drag to pan, -/+ to zoom, Reset to refit, tap to read a point.
 *
 * Pixels go straight into an RGB565 canvas. f() is sampled once per pixel
 * column and cached: a drag moves the view by whole columns, so only the newly
 * exposed ones are evaluated (the parser runs on software doubles).
 * -------------------------------------------------------------------------- */
static int GW = 1240, GH = 560;        /* set by show_graph to fit the screen */

static lv_obj_t   *s_gr_canvas, *s_gr_read;
static uint16_t   *s_gr_px;            /* GW*GH pixels, then y cache, then scratch */
static double     *s_gr_y, *s_gr_tmp;  /* f at each column; NAN = undefined */
static lv_timer_t *s_gr_timer;
static long long   s_gr_ox, s_gr_cox;  /* world column at the left edge: view, cache */
static bool        s_gr_cached, s_gr_dirty;
static double      s_gr_ux, s_gr_uy;   /* units per pixel */
static double      s_gr_top;           /* y at the top edge */
static bool        s_gr_degx;          /* x axis is in degrees */
static bool        s_gr_trace; static double s_gr_tx;
static lv_point_t  s_gr_down, s_gr_last; static bool s_gr_moved;

static double graph_f(double x)
{
    double y;
    return (calc_fx(s_expr, x, &y) && isfinite(y)) ? y : NAN;
}

static void graph_sample(void)
{
    long long d = s_gr_ox - s_gr_cox;
    int from = 0, to = GW;
    if (s_gr_cached && d > -GW && d < GW) {
        if (d > 0)      { memmove(s_gr_y, s_gr_y + d, (size_t)(GW - d) * sizeof(double)); from = (int)(GW - d); }
        else if (d < 0) { memmove(s_gr_y - d, s_gr_y, (size_t)(GW + d) * sizeof(double)); to = (int)-d; }
        else            to = 0;
    }
    for (int i = from; i < to; i++) s_gr_y[i] = graph_f((double)(s_gr_ox + i) * s_gr_ux);
    s_gr_cox = s_gr_ox; s_gr_cached = true;
}

static int cmp_dbl(const void *a, const void *b)
{
    double x = *(const double *)a, y = *(const double *)b;
    return (x > y) - (x < y);
}

/* Default view: x = -10..10 (-360..360 for trig in degrees), y fitted to the
 * curve. Poles (tan, 1/x) would flatten everything else, so when the extremes
 * dwarf the middle 90% of the curve, fit to that instead. */
static void graph_reset(void)
{
    s_gr_degx = s_calc_deg && (strstr(s_expr, "sin(") || strstr(s_expr, "cos(") || strstr(s_expr, "tan("))
                && !strstr(s_expr, "asin(") && !strstr(s_expr, "acos(") && !strstr(s_expr, "atan(");
    s_gr_ux = (s_gr_degx ? 720.0 : 20.0) / GW;
    s_gr_ox = -GW / 2;
    s_gr_cached = false; s_gr_trace = false;
    graph_sample();

    int n = 0;
    for (int i = 0; i < GW; i++) if (!isnan(s_gr_y[i])) s_gr_tmp[n++] = s_gr_y[i];
    double lo = -5, hi = 5;
    if (n) {
        qsort(s_gr_tmp, (size_t)n, sizeof(double), cmp_dbl);
        lo = s_gr_tmp[0]; hi = s_gr_tmp[n - 1];
        double a = s_gr_tmp[n / 20], b = s_gr_tmp[n - 1 - n / 20];
        if (b > a && hi - lo > 4 * (b - a)) { lo = a; hi = b; }
        double span = hi - lo, big = fmax(fabs(lo), fabs(hi));
        if (span <= big * 1e-9) { span = big > 0 ? big : 2; lo -= span / 2; hi += span / 2; }
        if (lo > 0 && lo < span) lo = 0;          /* keep the x axis in view when close */
        if (hi < 0 && -hi < span) hi = 0;
        double pad = (hi - lo) * 0.1; lo -= pad; hi += pad;
    }
    s_gr_uy = (hi - lo) / GH; s_gr_top = hi;
    s_gr_dirty = true;
}

static double graph_step(double upp, double min_px, bool deg)
{
    double want = upp * min_px;
    if (deg) {
        static const double D[] = { 15, 30, 45, 90, 180, 360 };
        if (want > 10) for (int i = 0; i < 6; i++) if (D[i] >= want) return D[i];
    }
    double p = pow(10, floor(log10(want)));
    return want <= p ? p : want <= 2 * p ? 2 * p : want <= 5 * p ? 5 * p : 10 * p;
}

static void graph_num(double v, double step, char *out, size_t n)
{
    int dec = step >= 1 ? 0 : (int)ceil(-log10(step) - 1e-9);
    if (fabs(v) >= 1e6 || dec > 6) snprintf(out, n, "%.6g", v);
    else snprintf(out, n, "%.*f", dec, v);
}

/* Blend c over a pixel, a = 0..1 (soft curve edges). */
static inline void gr_blend(int x, int y, uint16_t c, float a)
{
    if (y < 0 || y >= GH || x < 0 || x >= GW || a <= 0) return;
    uint16_t *p = &s_gr_px[y * GW + x], o = *p;
    if (a >= 1) { *p = c; return; }
    int k = (int)(a * 32);
    int r = (o >> 11) + ((((c >> 11) - (o >> 11)) * k) >> 5);
    int g = ((o >> 5) & 63) + (((((c >> 5) & 63) - ((o >> 5) & 63)) * k) >> 5);
    int b = (o & 31) + ((((c & 31) - (o & 31)) * k) >> 5);
    *p = (uint16_t)((r << 11) | (g << 5) | b);
}

/* Pixel row of sample i; NAN when undefined or off the ends. */
static float gr_row(int i)
{
    if (i < 0 || i >= GW || isnan(s_gr_y[i])) return NAN;
    double r = (s_gr_top - s_gr_y[i]) / s_gr_uy;
    return (float)(r < -1e6 ? -1e6 : r > 1e6 ? 1e6 : r);
}

/* Should samples i and i+1 be joined? A tall jump is only a real line if f at
 * the midpoint lies between them; across a pole (tan, 1/x) it does not. */
static bool gr_joined(int i, float a, float b)
{
    if (isnan(a) || isnan(b)) return false;
    if ((a < 0 && b < 0) || (a >= GH && b >= GH)) return false;
    if (fabsf(a - b) < 40) return true;
    double m = graph_f(((double)(s_gr_ox + i) + 0.5) * s_gr_ux), y0 = s_gr_y[i], y1 = s_gr_y[i + 1];
    return !isnan(m) && m >= fmin(y0, y1) && m <= fmax(y0, y1);
}

static void graph_label(lv_layer_t *ly, char *txt, int x, int y, lv_text_align_t al)
{
    lv_draw_label_dsc_t d; lv_draw_label_dsc_init(&d);
    d.color = lv_color_hex(theme()->muted); d.font = LV_FONT_DEFAULT;
    d.text = txt; d.text_local = 1; d.align = al;
    lv_area_t a = { x, y, x + 89, y + 17 };
    lv_draw_label(ly, &d, &a);
}

static void graph_render(void)
{
    graph_sample();
    const lv_color_t cbg = lv_color_hex(theme()->bg), cmu = lv_color_hex(theme()->muted);
    const uint16_t bg   = lv_color_to_u16(cbg);
    const uint16_t grid = lv_color_to_u16(lv_color_mix(cmu, cbg, 50));
    const uint16_t axis = lv_color_to_u16(lv_color_mix(cmu, cbg, 190));
    const uint16_t line = lv_color_to_u16(lv_color_hex(theme()->accent));
    const uint16_t mark = lv_color_to_u16(lv_color_hex(theme()->text));

    for (int i = 0; i < GW * GH; i++) s_gr_px[i] = bg;

    const double sx = graph_step(s_gr_ux, 90, s_gr_degx), sy = graph_step(s_gr_uy, 60, false);
    const double x0 = (double)s_gr_ox * s_gr_ux, ybot = s_gr_top - GH * s_gr_uy;
    const long long kx = (long long)ceil(x0 / sx), ky = (long long)ceil(ybot / sy);
    #define GR_PX(k) ((int)lround((double)(k) * sx / s_gr_ux - (double)s_gr_ox))
    #define GR_PY(k) ((int)lround((s_gr_top - (double)(k) * sy) / s_gr_uy))

    for (long long k = kx; ; k++) {
        int px = GR_PX(k); if (px >= GW) break;
        if (px >= 0) for (int y = 0; y < GH; y++) s_gr_px[y * GW + px] = k ? grid : axis;
    }
    for (long long k = ky; ; k++) {
        int py = GR_PY(k); if (py < 0) break;
        if (py < GH) for (int x = 0; x < GW; x++) if (!k || s_gr_px[py * GW + x] == bg) s_gr_px[py * GW + x] = k ? grid : axis;
    }

    /* Curve: each column covers the span to halfway toward its neighbours,
     * thickened by slope so steep and flat parts look equally wide. */
    float prev = NAN, cur = gr_row(0); bool jl = false;
    for (int i = 0; i < GW; i++) {
        float next = gr_row(i + 1);
        bool jr = i + 1 < GW && gr_joined(i, cur, next);
        if (!isnan(cur)) {
            float ml = jl ? fabsf(cur - prev) : 0, mr = jr ? fabsf(next - cur) : 0;
            float m = fminf(ml, mr), half = 1.6f * sqrtf(1 + m * m);
            float lo = cur, hi = cur;
            if (jl) { float h = (cur + prev) / 2; lo = fminf(lo, h); hi = fmaxf(hi, h); }
            if (jr) { float h = (cur + next) / 2; lo = fminf(lo, h); hi = fmaxf(hi, h); }
            lo -= half; hi += half;
            if (hi > 0 && lo < GH) {
                int a = lo < 0 ? 0 : (int)lo, b = hi >= GH ? GH - 1 : (int)hi;
                for (int y = a; y <= b; y++)
                    gr_blend(i, y, line, fminf(hi, y + 1.0f) - fmaxf(lo, (float)y));
            }
        }
        prev = cur; cur = next; jl = jr;
    }

    /* Tapped point */
    if (s_gr_trace) {
        double ty = graph_f(s_gr_tx);
        double mx = s_gr_tx / s_gr_ux - (double)s_gr_ox, my = (s_gr_top - ty) / s_gr_uy;
        if (!isnan(ty) && mx > -12 && mx < GW + 12 && my > -12 && my < GH + 12)
            for (int y = (int)my - 10; y <= (int)my + 10; y++)
                for (int x = (int)mx - 10; x <= (int)mx + 10; x++) {
                    float r = hypotf((float)(x - mx), (float)(y - my));
                    gr_blend(x, y, line, 9.5f - r); gr_blend(x, y, mark, 6.0f - r);
                }
    }

    /* Axis numbers follow the axes, pinned to the edge when an axis is off screen. */
    lv_layer_t ly; lv_canvas_init_layer(s_gr_canvas, &ly);
    char buf[32];
    int ax = (int)fmax(-1e6, fmin(1e6, (double)-s_gr_ox));
    int ay = (int)fmax(-1e6, fmin(1e6, s_gr_top / s_gr_uy));
    int ly_y = ay + 5 < 2 ? 2 : ay + 5 > GH - 20 ? GH - 20 : ay + 5;
    bool left = ax + 6 > GW - 96;
    int ly_x = left ? GW - 96 : ax + 6 < 6 ? 6 : ax + 6;
    for (long long k = kx; ; k++) {
        int px = GR_PX(k); if (px >= GW) break;
        if (!k || px < 24 || px > GW - 24) continue;
        graph_num((double)k * sx, sx, buf, sizeof(buf)); graph_label(&ly, buf, px - 45, ly_y, LV_TEXT_ALIGN_CENTER);
    }
    for (long long k = ky; ; k++) {
        int py = GR_PY(k); if (py < 0) break;
        if (!k || py < 12 || py > GH - 12 || abs(py + 1 - (ly_y + 9)) < 20) continue;
        graph_num((double)k * sy, sy, buf, sizeof(buf));
        graph_label(&ly, buf, ly_x, py - 8, left ? LV_TEXT_ALIGN_RIGHT : LV_TEXT_ALIGN_LEFT);
    }
    lv_canvas_finish_layer(s_gr_canvas, &ly);
    lv_obj_invalidate(s_gr_canvas);

    /* Readout */
    bool any = false;
    for (int i = 0; i < GW && !any; i++) any = !isnan(s_gr_y[i]);
    if (s_gr_trace) {
        char xs[32], ys[32], r[80];
        calc_fmt(s_gr_tx, xs, sizeof(xs));
        double ty = graph_f(s_gr_tx);
        if (fabs(ty) < s_gr_uy * 1e-6) ty = 0;                /* sin(180) etc. */
        if (isnan(ty)) strcpy(ys, "undefined"); else snprintf(ys, sizeof(ys), "%.6g", ty);
        snprintf(r, sizeof(r), "x = %s     y = %s", xs, ys);
        lv_label_set_text(s_gr_read, r);
    } else lv_label_set_text(s_gr_read, any ? "Tap the graph to read a point" : "No points in this view");
}

/* One redraw per tick at most, however many touch samples arrive. */
static void graph_timer_cb(lv_timer_t *t)
{
    (void)t;
    if (s_gr_dirty) { s_gr_dirty = false; graph_render(); }
}

static void graph_tap(int px)
{
    double x = (double)(s_gr_ox + px) * s_gr_ux;
    double step = graph_step(s_gr_ux, 90, s_gr_degx), near = round(x / step) * step;
    if (fabs(x - near) < 12 * s_gr_ux) x = near;              /* snap to grid lines */
    else { double q = pow(10, floor(log10(s_gr_ux * 2))); x = round(x / q) * q; }
    s_gr_tx = x; s_gr_trace = true; s_gr_dirty = true;
}

static void graph_touch_cb(lv_event_t *e)
{
    lv_indev_t *in = lv_indev_active(); if (!in) return;
    lv_point_t p; lv_indev_get_point(in, &p);
    lv_event_code_t c = lv_event_get_code(e);
    if (c == LV_EVENT_PRESSED) { s_gr_down = s_gr_last = p; s_gr_moved = false; }
    else if (c == LV_EVENT_PRESSING) {
        if (!s_gr_moved && abs(p.x - s_gr_down.x) < 12 && abs(p.y - s_gr_down.y) < 12) return;
        s_gr_moved = true;
        if (p.x == s_gr_last.x && p.y == s_gr_last.y) return;
        s_gr_ox  -= p.x - s_gr_last.x;
        s_gr_top += (p.y - s_gr_last.y) * s_gr_uy;
        s_gr_last = p; s_gr_dirty = true;
    } else if (c == LV_EVENT_RELEASED && !s_gr_moved) {
        lv_area_t a; lv_obj_get_coords(s_gr_canvas, &a);
        graph_tap(s_gr_down.x - a.x1);
    }
}

static void graph_zoom_cb(lv_event_t *e)
{
    intptr_t dir = (intptr_t)lv_event_get_user_data(e);
    if (!dir) { graph_reset(); return; }
    double f = dir > 0 ? 0.5 : 2.0;
    if (s_gr_ux * f < 1e-7 || s_gr_ux * f > 1e5 || s_gr_uy * f < 1e-12 || s_gr_uy * f > 1e30) return;
    double cx = (double)(s_gr_ox + GW / 2) * s_gr_ux, cy = s_gr_top - GH / 2 * s_gr_uy;
    s_gr_ux *= f; s_gr_uy *= f;
    s_gr_ox  = llround(cx / s_gr_ux) - GW / 2;
    s_gr_top = cy + GH / 2 * s_gr_uy;
    s_gr_cached = false; s_gr_dirty = true;
}

static void graph_delete_cb(lv_event_t *e)
{
    (void)e;
    if (s_gr_timer) lv_timer_delete(s_gr_timer);
    free(s_gr_px);
    s_gr_timer = NULL; s_gr_px = NULL; s_gr_canvas = s_gr_read = NULL;
}

static void graph_back_cb(lv_event_t *e) { (void)e; calc_build(); }

static lv_obj_t *graph_button(const char *label, int w, int x, lv_event_cb_t cb, intptr_t arg)
{
    lv_obj_t *b = lv_button_create(s_content);
    lv_obj_set_size(b, w, 60);
    lv_obj_set_pos(b, x, 6);
    lv_obj_set_style_bg_color(b, lv_color_hex(theme()->surface), LV_PART_MAIN);
    lv_obj_set_style_shadow_width(b, 0, LV_PART_MAIN);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, (void *)arg);
    lv_obj_center(text(b, label, theme()->text, w > 130 ? NULL : &lv_font_montserrat_28));
    return b;
}

/* Turned: same scale, same centre, same marked point. */
static void graph_rebuild(void)
{
    double ux = s_gr_ux, uy = s_gr_uy, cx = (double)(s_gr_ox + GW / 2) * ux, cy = s_gr_top - GH / 2 * uy;
    bool tr = s_gr_trace;
    show_graph();
    if (!s_gr_canvas) return;
    s_gr_ux = ux; s_gr_uy = uy; s_gr_trace = tr;
    s_gr_ox = llround(cx / ux) - GW / 2; s_gr_top = cy + GH / 2 * uy;
    s_gr_cached = false; graph_render();
}

static void show_graph(void)
{
    clear_content();
    ui_on_rotate(graph_rebuild, NULL);
    const bool pt = ui_portrait();
    GW = ui_w(); GH = ui_h() - (pt ? 148 : 76);
    graph_button(LV_SYMBOL_LEFT "  Calculator", 168, 0, graph_back_cb, 0);

    const size_t px = (size_t)GW * GH * 2, ys = GW * sizeof(double);
    s_gr_px = (uint16_t *)anastasia_host_alloc(px + 2 * ys);
    if (!s_gr_px) {
        lv_obj_center(text(s_content, "Not enough memory to draw the graph", theme()->muted, &lv_font_montserrat_28));
        return;
    }
    s_gr_y = (double *)((uint8_t *)s_gr_px + px); s_gr_tmp = s_gr_y + GW;

    lv_obj_t *head = card(s_content);
    lv_obj_set_size(head, pt ? GW : 724, 60);
    lv_obj_set_pos(head, pt ? 0 : 180, pt ? 78 : 6);
    lv_obj_set_style_pad_all(head, 6, LV_PART_MAIN);
    lv_obj_set_style_pad_hor(head, 16, LV_PART_MAIN);
    lv_obj_remove_flag(head, LV_OBJ_FLAG_SCROLLABLE);
    char eq[sizeof(s_expr) + 24];
    bool trig = strstr(s_expr, "sin(") || strstr(s_expr, "cos(") || strstr(s_expr, "tan(");
    snprintf(eq, sizeof(eq), "y = %s%s", s_expr, trig ? (s_calc_deg ? "   (degrees)" : "   (radians)") : "");
    lv_obj_t *l = text(head, eq, theme()->text, NULL);
    lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
    lv_obj_set_size(l, pt ? GW - 34 : 690, 18); lv_obj_align(l, LV_ALIGN_TOP_LEFT, 0, -2);
    lv_obj_set_style_text_color(l, lv_color_hex(theme()->muted), LV_PART_MAIN);
    s_gr_read = text(head, "", theme()->text, &lv_font_montserrat_28);
    lv_obj_align(s_gr_read, LV_ALIGN_BOTTOM_LEFT, 0, 4);

    graph_button("-", 92, GW - 324, graph_zoom_cb, -1);
    graph_button("+", 92, GW - 220, graph_zoom_cb, 1);
    graph_button("Reset", 116, GW - 116, graph_zoom_cb, 0);

    s_gr_canvas = lv_canvas_create(s_content);
    lv_canvas_set_buffer(s_gr_canvas, s_gr_px, GW, GH, LV_COLOR_FORMAT_RGB565);
    lv_obj_set_pos(s_gr_canvas, 0, pt ? 148 : 76);
    lv_obj_add_flag(s_gr_canvas, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_PRESS_LOCK);
    lv_obj_add_event_cb(s_gr_canvas, graph_touch_cb, LV_EVENT_ALL, NULL);
    lv_obj_add_event_cb(s_gr_canvas, graph_delete_cb, LV_EVENT_DELETE, NULL);

    graph_reset(); s_gr_dirty = false; graph_render();
    s_gr_timer = lv_timer_create(graph_timer_cb, 16, NULL);
}

/* ----------------------------------------------------------------------------
 * Settings
 * -------------------------------------------------------------------------- */
static void theme_changed_cb(lv_event_t *e)
{
    lv_obj_t *dd = lv_event_get_target(e);
    g_theme = lv_dropdown_get_selected(dd);
    lv_obj_set_style_bg_color(s_root, lv_color_hex(theme()->bg), LV_PART_MAIN);
    lv_obj_set_style_bg_color(s_content, lv_color_hex(theme()->bg), LV_PART_MAIN);
    anastasia_host_save_settings(g_theme, g_analog, g_tz);
    show_settings();
}

static void analog_switch_cb(lv_event_t *e)
{
    g_analog = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED);
    anastasia_host_save_settings(g_theme, g_analog, g_tz);
}

static void tz_changed_cb(lv_event_t *e)
{
    g_tz = -8 + lv_dropdown_get_selected(lv_event_get_target(e));
    anastasia_host_save_settings(g_theme, g_analog, g_tz);
}

static void sound_switch_cb(lv_event_t *e)
{
    bool on = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED);
    anastasia_host_sound_set(on); show_sound_status();
    if (on) ui_sound_preview(CHIME_COUNT);
}
static void volume_cb(lv_event_t *e)                      /* live while dragging; saved and sampled on release */
{
    bool done = lv_event_get_code(e) == LV_EVENT_RELEASED;
    if (!done && lv_event_get_code(e) != LV_EVENT_VALUE_CHANGED) return;
    anastasia_host_volume_set((int)lv_slider_get_value(lv_event_get_target(e)), done);
    if (done) {
        show_sound_status();
        music_status_t m; music_status(&m);
        if (!m.playing) ui_sound_preview(CHIME_COUNT);      /* a playing song is its own sample */
    }
}
static void tone_cb(lv_event_t *e)
{
    int t = (int)lv_dropdown_get_selected(lv_event_get_target(e));
    anastasia_host_alarm_tone_set(t); ui_sound_preview(t);
}
lv_obj_t *ui_volume_slider(lv_obj_t *parent)
{
    lv_obj_t *v = lv_slider_create(parent);
    lv_slider_set_range(v, 0, 100);
    lv_slider_set_value(v, anastasia_host_volume_get(), LV_ANIM_OFF);
    lv_obj_set_style_bg_color(v, lv_color_hex(theme()->accent), LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(v, lv_color_hex(theme()->accent), LV_PART_KNOB);
    lv_obj_set_ext_click_area(v, 14);
    lv_obj_add_event_cb(v, volume_cb, LV_EVENT_ALL, NULL);
    return v;
}

static lv_obj_t *settings_row(lv_obj_t *parent, const char *label)
{
    lv_obj_t *row = card(parent);
    lv_obj_set_size(row, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_clear_flag(row, LV_OBJ_FLAG_SCROLLABLE);
    text(row, label, theme()->text, NULL);
    return row;
}

static void show_settings(void)
{
    clear_content();
    ui_on_rotate(show_settings, NULL);
    back_button(s_content);

    lv_obj_t *list = lv_obj_create(s_content);
    lv_obj_remove_style_all(list);
    int top = ui_portrait() ? 84 : 56;                  /* portrait: start below the Home button */
    lv_obj_set_size(list, 620, ui_h() + 20 - top);
    lv_obj_align(list, LV_ALIGN_TOP_MID, 0, top);
    lv_obj_set_flex_flow(list, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_gap(list, 14, LV_PART_MAIN);
    lv_obj_set_style_pad_right(list, 8, LV_PART_MAIN);
    lv_obj_set_scroll_dir(list, LV_DIR_VER);   /* scrolling settings list */

    lv_obj_t *r1 = settings_row(list, "Theme");
    lv_obj_t *dd = lv_dropdown_create(r1);
    lv_dropdown_set_options(dd, "Cobalt Blue\nTeal\nMagenta");
    lv_dropdown_set_selected(dd, g_theme);
    lv_obj_add_event_cb(dd, theme_changed_cb, LV_EVENT_VALUE_CHANGED, NULL);

    lv_obj_t *r2 = settings_row(list, "Analog clock");
    lv_obj_t *sw = lv_switch_create(r2);
    if (g_analog) lv_obj_add_state(sw, LV_STATE_CHECKED);
    lv_obj_set_style_bg_color(sw, lv_color_hex(theme()->accent), LV_PART_INDICATOR | LV_STATE_CHECKED);
    lv_obj_add_event_cb(sw, analog_switch_cb, LV_EVENT_VALUE_CHANGED, NULL);

    lv_obj_t *rs = settings_row(list, "Sound");
    lv_obj_t *ssw = lv_switch_create(rs);
    if (anastasia_host_sound_get()) lv_obj_add_state(ssw, LV_STATE_CHECKED);
    lv_obj_set_style_bg_color(ssw, lv_color_hex(theme()->accent), LV_PART_INDICATOR | LV_STATE_CHECKED);
    lv_obj_add_event_cb(ssw, sound_switch_cb, LV_EVENT_VALUE_CHANGED, NULL);

    lv_obj_t *rv = settings_row(list, "Volume");
    lv_obj_t *vol = ui_volume_slider(rv);
    lv_obj_set_width(vol, 340);
    lv_obj_set_style_margin_right(vol, 12, LV_PART_MAIN);

    lv_obj_t *rt = settings_row(list, "Alarm sound");
    lv_obj_t *tone = lv_dropdown_create(rt);
    lv_dropdown_set_options(tone, "Chime\nMarimba\nDigital");
    lv_dropdown_set_selected(tone, (uint32_t)anastasia_host_alarm_tone_get());
    lv_obj_add_event_cb(tone, tone_cb, LV_EVENT_VALUE_CHANGED, NULL);

    lv_obj_t *r3 = settings_row(list, "Timezone");
    lv_obj_t *tz = lv_dropdown_create(r3);
    lv_dropdown_set_options(tz,
        "UTC-8 Pacific\nUTC-7 Mountain\nUTC-6 Central\nUTC-5 Eastern\nUTC-4 Atlantic");
    lv_dropdown_set_selected(tz, g_tz + 8);
    lv_obj_set_width(tz, 190);
    lv_obj_add_event_cb(tz, tz_changed_cb, LV_EVENT_VALUE_CHANGED, NULL);

    lv_obj_t *r4 = settings_row(list, "Set time");
    lv_obj_t *setbtn = lv_button_create(r4);
    lv_obj_set_style_bg_color(setbtn, lv_color_hex(theme()->accent), LV_PART_MAIN);
    lv_obj_set_style_border_width(setbtn, 0, LV_PART_MAIN);
    lv_obj_set_ext_click_area(setbtn, 16);
    lv_obj_add_event_cb(setbtn, nav_set_time_cb, LV_EVENT_CLICKED, NULL);
    text(setbtn, "Set", 0x06231B, NULL);

    lv_obj_t *r5 = settings_row(list, "Wi-Fi (auto time)");
    lv_obj_t *wifibtn = lv_button_create(r5);
    lv_obj_set_style_bg_color(wifibtn, lv_color_hex(theme()->accent), LV_PART_MAIN);
    lv_obj_set_style_border_width(wifibtn, 0, LV_PART_MAIN);
    lv_obj_set_ext_click_area(wifibtn, 16);
    lv_obj_add_event_cb(wifibtn, nav_wifi_cb, LV_EVENT_CLICKED, NULL);
    text(wifibtn, "Setup", 0x06231B, NULL);

    lv_obj_t *r6 = settings_row(list, "Device info");
    lv_obj_t *infobtn = lv_button_create(r6);
    lv_obj_set_style_bg_color(infobtn, lv_color_hex(theme()->surface), LV_PART_MAIN);
    lv_obj_set_style_border_width(infobtn, 0, LV_PART_MAIN);
    lv_obj_set_ext_click_area(infobtn, 16);
    lv_obj_add_event_cb(infobtn, nav_dashboard_cb, LV_EVENT_CLICKED, NULL);
    text(infobtn, "View", theme()->text, NULL);
}

/* ----------------------------------------------------------------------------
 * Set time (writes the RTC via the host)
 * -------------------------------------------------------------------------- */
static lv_obj_t *make_roller(lv_obj_t *parent, int count, int selected)
{
    char opts[256];
    int pos = 0;
    for (int i = 0; i < count && pos < (int)sizeof(opts) - 4; i++)
        pos += snprintf(opts + pos, sizeof(opts) - pos, i ? "\n%02d" : "%02d", i);
    lv_obj_t *r = lv_roller_create(parent);
    lv_roller_set_options(r, opts, LV_ROLLER_MODE_NORMAL);
    lv_roller_set_visible_row_count(r, 3);
    lv_roller_set_selected(r, selected, LV_ANIM_OFF);
    lv_obj_set_width(r, 110);
    return r;
}

static void set_time_save_cb(lv_event_t *e)
{
    (void)e;
    anastasia_datetime_t dt; get_now(&dt);   /* keep today's date */
    dt.hour   = (int)lv_roller_get_selected(s_roll_h);
    dt.minute = (int)lv_roller_get_selected(s_roll_m);
    dt.second = 0;
    anastasia_host_set_time(&dt);
    show_settings();
}

static int s_set_h = -1, s_set_m;                       /* picked but not saved, kept across a turn */
static void set_time_keep(void)
{
    s_set_h = (int)lv_roller_get_selected(s_roll_h); s_set_m = (int)lv_roller_get_selected(s_roll_m);
}
static void show_set_time(void)
{
    clear_content();
    ui_on_rotate(show_set_time, set_time_keep);
    back_button(s_content);

    anastasia_datetime_t dt; get_now(&dt);
    if (s_set_h >= 0) { dt.hour = s_set_h; dt.minute = s_set_m; s_set_h = -1; }

    lv_obj_t *box = lv_obj_create(s_content);
    lv_obj_remove_style_all(box);
    lv_obj_set_size(box, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_center(box);
    lv_obj_set_flex_flow(box, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(box, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_gap(box, 18, LV_PART_MAIN);
    lv_obj_clear_flag(box, LV_OBJ_FLAG_SCROLLABLE);

    text(box, "Set time", theme()->text, &lv_font_montserrat_28);

    lv_obj_t *rollers = lv_obj_create(box);
    lv_obj_remove_style_all(rollers);
    lv_obj_set_size(rollers, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(rollers, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(rollers, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_gap(rollers, 10, LV_PART_MAIN);
    lv_obj_clear_flag(rollers, LV_OBJ_FLAG_SCROLLABLE);

    s_roll_h = make_roller(rollers, 24, dt.hour);
    text(rollers, ":", theme()->text, &lv_font_montserrat_28);
    s_roll_m = make_roller(rollers, 60, dt.minute);

    lv_obj_t *save = lv_button_create(box);
    lv_obj_set_style_bg_color(save, lv_color_hex(theme()->accent), LV_PART_MAIN);
    lv_obj_set_style_border_width(save, 0, LV_PART_MAIN);
    lv_obj_set_ext_click_area(save, 20);
    lv_obj_add_event_cb(save, set_time_save_cb, LV_EVENT_CLICKED, NULL);
    text(save, "Save", 0x06231B, NULL);
}

/* ----------------------------------------------------------------------------
 * Wi-Fi: scan -> pick a network -> enter password -> connect + SNTP sync
 * -------------------------------------------------------------------------- */
static void wifi_focus_cb(lv_event_t *e)
{
    lv_keyboard_set_textarea((lv_obj_t *)lv_event_get_user_data(e), lv_event_get_target(e));
}

static void wifi_connect_cb(lv_event_t *e)
{
    (void)e;
    anastasia_host_wifi_save(s_wifi_sel_ssid, lv_textarea_get_text(s_wifi_pass_ta));
    anastasia_host_wifi_connect();
}

static void wifi_pass_keep(void);
static void wifi_pass_rebuild(void);
static void wifi_rebuild(void);

/* Password entry for the chosen network. */
static void wifi_show_password(const char *ssid)
{
    /* Copy first: ssid usually points into the list that clear_content() frees. */
    strncpy(s_wifi_sel_ssid, ssid, sizeof(s_wifi_sel_ssid) - 1);
    s_wifi_sel_ssid[sizeof(s_wifi_sel_ssid) - 1] = 0;
    clear_content();
    ui_on_rotate(wifi_pass_rebuild, wifi_pass_keep);

    lv_obj_t *back = lv_button_create(s_content);
    lv_obj_set_style_bg_color(back, lv_color_hex(theme()->surface), LV_PART_MAIN);
    lv_obj_set_style_border_width(back, 0, LV_PART_MAIN);
    lv_obj_align(back, LV_ALIGN_TOP_LEFT, 0, 0);
    lv_obj_set_ext_click_area(back, 20);
    lv_obj_add_event_cb(back, nav_wifi_cb, LV_EVENT_CLICKED, NULL);   /* back to list */
    text(back, LV_SYMBOL_LEFT "  Networks", theme()->text, NULL);

    lv_obj_t *kb = lv_keyboard_create(s_content);
    lv_obj_set_size(kb, LV_PCT(100), 300);
    lv_obj_align(kb, LV_ALIGN_BOTTOM_MID, 0, 0);
    ui_dark_keyboard(kb);

    lv_obj_t *col = lv_obj_create(s_content);
    lv_obj_remove_style_all(col);
    lv_obj_set_size(col, 620, LV_SIZE_CONTENT);
    lv_obj_align(col, LV_ALIGN_TOP_MID, 0, 46);
    lv_obj_set_flex_flow(col, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_gap(col, 10, LV_PART_MAIN);
    lv_obj_clear_flag(col, LV_OBJ_FLAG_SCROLLABLE);

    text(col, s_wifi_sel_ssid, theme()->text, &lv_font_montserrat_28);

    s_wifi_pass_ta = lv_textarea_create(col);
    lv_textarea_set_one_line(s_wifi_pass_ta, true);
    lv_textarea_set_password_mode(s_wifi_pass_ta, true);
    lv_textarea_set_placeholder_text(s_wifi_pass_ta, "Password");
    lv_obj_set_width(s_wifi_pass_ta, LV_PCT(100));
    lv_obj_add_event_cb(s_wifi_pass_ta, wifi_focus_cb, LV_EVENT_FOCUSED, kb);
    lv_obj_add_event_cb(s_wifi_pass_ta, wifi_focus_cb, LV_EVENT_CLICKED, kb);

    lv_obj_t *row = lv_obj_create(col);
    lv_obj_remove_style_all(row);
    lv_obj_set_size(row, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_clear_flag(row, LV_OBJ_FLAG_SCROLLABLE);

    s_wifi_status_lbl = text(row, "", theme()->muted, NULL);

    lv_obj_t *conn = lv_button_create(row);
    lv_obj_set_style_bg_color(conn, lv_color_hex(theme()->accent), LV_PART_MAIN);
    lv_obj_set_style_border_width(conn, 0, LV_PART_MAIN);
    lv_obj_set_ext_click_area(conn, 16);
    lv_obj_add_event_cb(conn, wifi_connect_cb, LV_EVENT_CLICKED, NULL);
    text(conn, "Connect & sync", 0x06231B, NULL);

    s_wifi_detail_lbl = text(col, "", theme()->muted, NULL);

    lv_keyboard_set_textarea(kb, s_wifi_pass_ta);
}

static char s_wifi_typed[80];
static void wifi_pass_keep(void) { snprintf(s_wifi_typed, sizeof(s_wifi_typed), "%s", lv_textarea_get_text(s_wifi_pass_ta)); }
static void wifi_pass_rebuild(void)
{
    char ssid[sizeof(s_wifi_sel_ssid)]; strcpy(ssid, s_wifi_sel_ssid);
    wifi_show_password(ssid);
    lv_textarea_set_text(s_wifi_pass_ta, s_wifi_typed);
    memset(s_wifi_typed, 0, sizeof(s_wifi_typed));
}

static void wifi_pick_cb(lv_event_t *e)
{
    const char *ssid = lv_list_get_button_text(s_wifi_list, lv_event_get_target(e));
    if (ssid && ssid[0]) wifi_show_password(ssid);
}

/* Fill the list from a finished scan (called once from the tick). */
static void wifi_fill_list(void)
{
    if (!s_wifi_list) return;
    lv_obj_clean(s_wifi_list);
    int n = anastasia_host_wifi_scan_count();
    for (int i = 0; i < n; i++) {
        char s[33]; anastasia_host_wifi_scan_get(i, s, sizeof(s));
        lv_obj_t *b = lv_list_add_button(s_wifi_list, LV_SYMBOL_WIFI, s);
        lv_obj_add_event_cb(b, wifi_pick_cb, LV_EVENT_CLICKED, NULL);
    }
    if (n == 0)
        lv_list_add_text(s_wifi_list, "No networks found - the C6 Wi-Fi firmware may need restoring");
}

static void wifi_rescan_cb(lv_event_t *e)
{
    (void)e;
    s_wifi_filled = false;
    if (s_wifi_list) lv_obj_clean(s_wifi_list);
    anastasia_host_wifi_scan();
}

static void wifi_screen(void)
{
    clear_content();
    ui_on_rotate(wifi_rebuild, NULL);
    back_button(s_content);

    lv_obj_t *top = lv_obj_create(s_content);
    lv_obj_remove_style_all(top);
    const int w = ui_portrait() ? ui_w() : 760, y = ui_portrait() ? 84 : 46;
    lv_obj_set_size(top, w, LV_SIZE_CONTENT);
    lv_obj_align(top, LV_ALIGN_TOP_MID, 0, y);
    lv_obj_set_flex_flow(top, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(top, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_clear_flag(top, LV_OBJ_FLAG_SCROLLABLE);

    text(top, "Wi-Fi", theme()->text, &lv_font_montserrat_28);
    s_wifi_scan_lbl = text(top, "", theme()->muted, NULL);

    lv_obj_t *rescan = lv_button_create(top);
    lv_obj_set_style_bg_color(rescan, lv_color_hex(theme()->surface), LV_PART_MAIN);
    lv_obj_set_style_border_width(rescan, 0, LV_PART_MAIN);
    lv_obj_set_ext_click_area(rescan, 16);
    lv_obj_add_event_cb(rescan, wifi_rescan_cb, LV_EVENT_CLICKED, NULL);
    text(rescan, "Rescan", theme()->text, NULL);

    s_wifi_list = lv_list_create(s_content);
    lv_obj_set_size(s_wifi_list, w, ui_h() - y - 64);
    lv_obj_align(s_wifi_list, LV_ALIGN_TOP_MID, 0, y + 64);
    s_wifi_filled = false;                              /* the tick fills it once a scan is done */
}
static void wifi_rebuild(void) { wifi_screen(); }      /* turned: keep the networks already found */
static void show_wifi(void)
{
    wifi_screen();
    anastasia_host_wifi_scan();
}

/* ----------------------------------------------------------------------------
 * Device dashboard (live metrics from the host)
 * -------------------------------------------------------------------------- */
static lv_obj_t *stat_tile(lv_obj_t *grid, const char *label)
{
    lv_obj_t *c = card(grid);
    lv_obj_set_size(c, 300, 112);
    lv_obj_set_flex_flow(c, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(c, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    lv_obj_clear_flag(c, LV_OBJ_FLAG_SCROLLABLE);
    text(c, label, theme()->muted, NULL);
    return text(c, "-", theme()->text, &lv_font_montserrat_28);
}

static void dashboard_refresh(void)
{
    if (!s_dash_batt) return;
    anastasia_sysinfo_t si; anastasia_host_sysinfo(&si);
    char b[64];

    if (si.batt_pct >= 0)
        snprintf(b, sizeof(b), "%d%%  %.2fV%s", si.batt_pct, si.batt_volt,
                 si.charging ? "  " LV_SYMBOL_CHARGE : "");
    else
        snprintf(b, sizeof(b), "%.2fV%s", si.batt_volt, si.charging ? "  " LV_SYMBOL_CHARGE : "");
    lv_label_set_text(s_dash_batt, b);

    snprintf(b, sizeof(b), "%.1f C", si.temp_c);
    lv_label_set_text(s_dash_temp, b);

    snprintf(b, sizeof(b), "%d x %d MHz", si.cores, si.cpu_mhz);
    lv_label_set_text(s_dash_cpu, b);

    snprintf(b, sizeof(b), "%lu / %lu KB",
             (unsigned long)(si.heap_free / 1024), (unsigned long)(si.heap_total / 1024));
    lv_label_set_text(s_dash_ram, b);

    snprintf(b, sizeof(b), "%lu / %lu MB",
             (unsigned long)(si.psram_free / 1048576), (unsigned long)(si.psram_total / 1048576));
    lv_label_set_text(s_dash_psram, b);

    uint32_t up = si.uptime_s;
    snprintf(b, sizeof(b), "%luh %02lum", (unsigned long)(up / 3600), (unsigned long)((up / 60) % 60));
    lv_label_set_text(s_dash_up, b);
}

static void show_dashboard(void)
{
    clear_content();
    ui_on_rotate(show_dashboard, NULL);
    lv_obj_t *bk = back_button(s_content);

    anastasia_sysinfo_t si; anastasia_host_sysinfo(&si);
    char title[64];
    snprintf(title, sizeof(title), "%s     %lu MB flash",
             si.chip ? si.chip : "Device", (unsigned long)(si.flash_size / 1048576));
    lv_obj_t *t = text(s_content, title, theme()->muted, NULL);
    lv_obj_align(t, LV_ALIGN_TOP_MID, 0, 6);

    lv_obj_t *grid = lv_obj_create(s_content);
    lv_obj_remove_style_all(grid);
    lv_obj_set_size(grid, LV_PCT(100), LV_PCT(100));
    lv_obj_set_flex_flow(grid, LV_FLEX_FLOW_ROW_WRAP);
    lv_obj_set_flex_align(grid, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_gap(grid, 16, LV_PART_MAIN);
    lv_obj_set_style_pad_top(grid, 40, LV_PART_MAIN);
    lv_obj_clear_flag(grid, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_clear_flag(grid, LV_OBJ_FLAG_CLICKABLE);   /* don't swallow back taps */

    s_dash_batt  = stat_tile(grid, "Battery");
    s_dash_temp  = stat_tile(grid, "Temperature");
    s_dash_cpu   = stat_tile(grid, "Processor");
    s_dash_ram   = stat_tile(grid, "Internal RAM");
    s_dash_psram = stat_tile(grid, "PSRAM");
    s_dash_up    = stat_tile(grid, "Uptime");

    lv_obj_move_foreground(bk);   /* keep Back above the grid for the full hit area */
    dashboard_refresh();
}

/* ----------------------------------------------------------------------------
 * 1 Hz tick
 * -------------------------------------------------------------------------- */
static void tick_cb(lv_timer_t *t)
{
    (void)t;
    g_elapsed++;
    anastasia_datetime_t dt; get_now(&dt);
    show_sound_status();
    static int shown_day;
    if (dt.day != shown_day) {                  /* midnight: the Calendar icon shows the date */
        if (shown_day && s_pages) show_home();
        shown_day = dt.day;
    }
    ui_org_tick(&dt);
    if (s_digital) {
        char buf[16];
        snprintf(buf, sizeof(buf), "%d:%02d:%02d", hour12(dt.hour), dt.minute, dt.second);
        lv_label_set_text(s_digital, buf);
    }
    if (s_wifi_scan_lbl) {
        int ss = anastasia_host_wifi_scan_state();
        lv_label_set_text(s_wifi_scan_lbl,
                          ss == 1 ? "Scanning..." : ss == 2 ? "Tap your network" : "");
        if (ss == 2 && !s_wifi_filled) { wifi_fill_list(); s_wifi_filled = true; }
    }
    if (s_wifi_status_lbl) {
        static const char *ST[] = { "Not connected", "Connecting...",
                                    "Connected, syncing...", "Time synced",
                                    "Failed - check password / C6 Wi-Fi" };
        int st = anastasia_host_wifi_status();
        if (st < 0 || st > 4) st = 0;
        lv_label_set_text(s_wifi_status_lbl, ST[st]);
    }
    if (s_wifi_detail_lbl) {
        char d[96]; anastasia_host_wifi_detail(d, sizeof(d));
        lv_label_set_text(s_wifi_detail_lbl, d);
    }
    if (s_dash_batt) dashboard_refresh();
    analog_tick();
}

/* ----------------------------------------------------------------------------
 * Control Center  (swipe down from the top edge)
 * -------------------------------------------------------------------------- */
static void cc_close(void)
{
    ui_music_cc_closed();
    if (s_cc) { lv_obj_del(s_cc); s_cc = NULL; s_cc_wifi = s_cc_air = s_cc_rot = NULL; }
}
static void cc_backdrop_cb(lv_event_t *e) { (void)e; cc_close(); }
static int  s_cc_up_y0;
static bool s_cc_up_armed;
static void cc_panel_gesture_cb(lv_event_t *e)   /* drag the panel up to close */
{
    lv_event_code_t code = lv_event_get_code(e);
    lv_indev_t *indev = lv_indev_active();
    if (!indev) return;
    lv_point_t p;
    lv_indev_get_point(indev, &p);

    if (code == LV_EVENT_PRESSED) {
        s_cc_up_y0 = p.y;
        s_cc_up_armed = true;
    } else if (code == LV_EVENT_PRESSING) {
        if (s_cc_up_armed && (s_cc_up_y0 - p.y) > 24) {
            s_cc_up_armed = false;
            cc_close();
        }
    } else if (code == LV_EVENT_RELEASED || code == LV_EVENT_PRESS_LOST) {
        s_cc_up_armed = false;
    }
}
static void cc_style_toggle(lv_obj_t *btn, bool on)
{
    lv_obj_set_style_bg_color(btn, lv_color_hex(on ? theme()->accent : theme()->surface), LV_PART_MAIN);
}
static void cc_bright_cb(lv_event_t *e)
{
    anastasia_host_set_brightness((int)lv_slider_get_value(lv_event_get_target(e)));
}
static void cc_wifi_cb(lv_event_t *e)
{
    (void)e;
    bool on = !anastasia_host_wifi_is_on();
    anastasia_host_wifi_set_on(on);
    cc_style_toggle(s_cc_wifi, on);
    if (on && anastasia_host_airplane_get()) {        /* exit airplane */
        anastasia_host_airplane_set(false);
        if (s_cc_air) cc_style_toggle(s_cc_air, false);
    }
}
static void cc_air_cb(lv_event_t *e)
{
    (void)e;
    bool on = !anastasia_host_airplane_get();
    anastasia_host_airplane_set(on);
    cc_style_toggle(s_cc_air, on);
    if (on) {                                         /* airplane kills Wi-Fi */
        anastasia_host_wifi_set_on(false);
        if (s_cc_wifi) cc_style_toggle(s_cc_wifi, false);
    }
}
static void cc_rot_cb(lv_event_t *e)
{
    (void)e;
    bool on = !anastasia_host_rotlock_get();
    anastasia_host_rotlock_set(on);
    if (on) anastasia_host_rotation_save(s_rotation);      /* locked means locked, also after a restart */
    cc_style_toggle(s_cc_rot, on);
}
static void cc_sound_style(bool on)
{
    cc_style_toggle(s_cc_snd, on);
    lv_label_set_text(lv_obj_get_child(s_cc_snd, 0), on ? LV_SYMBOL_VOLUME_MAX : LV_SYMBOL_MUTE);
}
static void cc_sound_cb(lv_event_t *e)
{
    (void)e;
    bool on = !anastasia_host_sound_get();
    anastasia_host_sound_set(on);
    cc_sound_style(on); show_sound_status();
    if (on) ui_sound_preview(CHIME_COUNT);
}
static void cc_info_cb(lv_event_t *e) { (void)e; cc_close(); show_dashboard(); }

static lv_obj_t *cc_toggle(lv_obj_t *parent, const char *icon, const char *label,
                           bool on, bool enabled, lv_event_cb_t cb)
{
    lv_obj_t *cell = lv_obj_create(parent);
    lv_obj_remove_style_all(cell);
    lv_obj_set_size(cell, ui_portrait() ? 104 : 128, 118);
    lv_obj_set_flex_flow(cell, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(cell, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_clear_flag(cell, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_clear_flag(cell, LV_OBJ_FLAG_CLICKABLE);

    lv_obj_t *b = lv_button_create(cell);
    lv_obj_set_size(b, 76, 76);
    lv_obj_set_style_radius(b, LV_RADIUS_CIRCLE, LV_PART_MAIN);
    lv_obj_set_style_border_width(b, 0, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(b, 0, LV_PART_MAIN);
    cc_style_toggle(b, on);
    lv_obj_set_ext_click_area(b, 10);
    if (enabled && cb) lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, NULL);
    else lv_obj_set_style_opa(b, LV_OPA_40, LV_PART_MAIN);
    lv_obj_t *g = text(b, icon, 0xFFFFFF, &lv_font_montserrat_28);
    lv_obj_center(g);

    lv_obj_t *l = text(cell, label, theme()->muted, NULL);
    lv_obj_set_style_pad_top(l, 6, LV_PART_MAIN);
    return b;
}

static void open_control_center(void)
{
    if (s_cc) return;

    s_cc = lv_obj_create(lv_layer_top());
    lv_obj_remove_style_all(s_cc);
    lv_obj_set_size(s_cc, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_color(s_cc, lv_color_hex(0x000000), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_cc, LV_OPA_50, LV_PART_MAIN);
    lv_obj_add_flag(s_cc, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_clear_flag(s_cc, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_event_cb(s_cc, cc_backdrop_cb, LV_EVENT_CLICKED, NULL);

    lv_obj_t *panel = lv_obj_create(s_cc);
    lv_obj_set_size(panel, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_align(panel, LV_ALIGN_TOP_MID, 0, 0);
    lv_obj_set_style_bg_color(panel, lv_color_hex(theme()->bg), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(panel, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_border_width(panel, 0, LV_PART_MAIN);
    lv_obj_set_style_radius(panel, 28, LV_PART_MAIN);
    lv_obj_set_style_pad_all(panel, 30, LV_PART_MAIN);
    lv_obj_set_flex_flow(panel, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(panel, 18, LV_PART_MAIN);
    lv_obj_clear_flag(panel, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_event_cb(panel, cc_panel_gesture_cb, LV_EVENT_ALL, NULL);

    text(panel, "Control Center", theme()->text, &lv_font_montserrat_28);

    /* Brightness */
    text(panel, "Brightness", theme()->muted, NULL);
    lv_obj_t *sld = lv_slider_create(panel);
    lv_obj_set_width(sld, LV_PCT(100));
    lv_obj_set_style_bg_color(sld, lv_color_hex(theme()->surface), LV_PART_MAIN);
    lv_obj_set_style_bg_color(sld, lv_color_hex(theme()->accent), LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(sld, lv_color_hex(theme()->accent), LV_PART_KNOB);
    lv_slider_set_range(sld, 20, 255);
    lv_slider_set_value(sld, anastasia_host_get_brightness(), LV_ANIM_OFF);
    lv_obj_add_event_cb(sld, cc_bright_cb, LV_EVENT_VALUE_CHANGED, NULL);

    text(panel, "Volume", theme()->muted, NULL);
    lv_obj_t *vol = ui_volume_slider(panel);
    lv_obj_set_width(vol, LV_PCT(100));
    lv_obj_set_style_bg_color(vol, lv_color_hex(theme()->surface), LV_PART_MAIN);

    ui_music_cc(panel);

    /* Toggle row */
    lv_obj_t *trow = lv_obj_create(panel);
    lv_obj_remove_style_all(trow);
    lv_obj_set_size(trow, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(trow, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(trow, LV_FLEX_ALIGN_SPACE_EVENLY, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_top(trow, 6, LV_PART_MAIN);
    lv_obj_clear_flag(trow, LV_OBJ_FLAG_SCROLLABLE);

    s_cc_wifi = cc_toggle(trow, LV_SYMBOL_WIFI, "Wi-Fi",
                          anastasia_host_wifi_is_on(), true, cc_wifi_cb);
    s_cc_air  = cc_toggle(trow, LV_SYMBOL_GPS, "Airplane",
                          anastasia_host_airplane_get(), true, cc_air_cb);
    s_cc_snd  = cc_toggle(trow, LV_SYMBOL_VOLUME_MAX, "Sound", true, true, cc_sound_cb);
    cc_sound_style(anastasia_host_sound_get());
    s_cc_rot  = cc_toggle(trow, LV_SYMBOL_LOOP, "Rotate Lock",
                          anastasia_host_rotlock_get(), true, cc_rot_cb);
    cc_toggle(trow, LV_SYMBOL_BLUETOOTH, "BLE", false, false, NULL);
    cc_toggle(trow, LV_SYMBOL_LIST, "Device", false, true, cc_info_cb);
}

/* Top-edge catcher: press in the status bar + drag down a little opens CC.
 * Manual drag detection — far more reliable than LVGL's velocity-based
 * gesture, which needs a fast flick that touchscreens here rarely register. */
static void cc_trigger_cb(lv_event_t *e)
{
    lv_event_code_t code = lv_event_get_code(e);
    lv_indev_t *indev = lv_indev_active();
    if (!indev) return;
    lv_point_t p;
    lv_indev_get_point(indev, &p);

    if (code == LV_EVENT_PRESSED) {
        s_cc_drag_y0 = p.y;
        s_cc_drag_armed = true;
    } else if (code == LV_EVENT_PRESSING) {
        if (s_cc_drag_armed && (p.y - s_cc_drag_y0) > 24) {
            s_cc_drag_armed = false;
            open_control_center();
        }
    } else if (code == LV_EVENT_RELEASED || code == LV_EVENT_PRESS_LOST) {
        s_cc_drag_armed = false;
    }
}

/* ----------------------------------------------------------------------------
 * Rotation: follow how the device is held, unless Rotate Lock is on
 * -------------------------------------------------------------------------- */
static void rotate_to(int r)
{
    if (r == s_rotation) return;
    if (s_save) s_save();
    void (*rebuild)(void) = s_rebuild;
    bool cc = s_cc != NULL;
    cc_close();
    if (!anastasia_host_display_rotate(r)) { if (cc) open_control_center(); return; }
    bool reshaped = (r ^ s_rotation) & 1;
    s_rotation = r;
    if (reshaped) {                                   /* upside-down needs no new layout */
        lv_obj_set_height(s_content, ui_h() + 40);
        rebuild();
        ui_org_rotated();
    }
    if (cc) open_control_center();
}

static void crash_ok_cb(lv_event_t *e) { lv_obj_delete(lv_event_get_user_data(e)); }
static void show_crash_report(void)
{
    static char b[1200];
    if (!anastasia_host_crash_report(b, sizeof(b))) return;
    lv_obj_t *c = card(lv_layer_top());                     /* fits either way round */
    lv_obj_set_size(c, 680, LV_SIZE_CONTENT); lv_obj_set_style_pad_all(c, 24, 0); lv_obj_center(c);
    lv_obj_set_flex_flow(c, LV_FLEX_FLOW_COLUMN); lv_obj_set_style_pad_row(c, 16, 0);
    text(c, "Restarted after a problem", theme()->text, &lv_font_montserrat_28);
    lv_obj_t *l = text(c, b, theme()->muted, &lv_font_montserrat_20);
    lv_obj_set_width(l, 632); lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
    text(c, "A photo of this helps find the cause.", theme()->text, &lv_font_montserrat_20);
    ui_button(c, "OK", 0, 0, 632, 60, theme()->accent, 0xFFFFFF, crash_ok_cb, c);
}

static void music_timer_cb(lv_timer_t *t) { (void)t; ui_music_tick(); ui_files_tick(); ui_photos_tick(); }

static void tilt_timer_cb(lv_timer_t *t)
{
    (void)t;
    static int cand = -1, streak;
    lv_indev_t *in = lv_indev_get_next(NULL);
    /* Never turn under a finger; and hold still while flat or on a diagonal. */
    bool busy = in && lv_indev_get_state(in) == LV_INDEV_STATE_PRESSED;
    int r = busy || ui_recording() || anastasia_host_rotlock_get() ? -1 : anastasia_host_tilt();
    if (r < 0 || r == s_rotation) { cand = -1; streak = 0; return; }
    if (r != cand) { cand = r; streak = 0; }
    if (++streak >= 3) { cand = -1; streak = 0; rotate_to(r); }
}

/* ----------------------------------------------------------------------------
 * Entry point
 * -------------------------------------------------------------------------- */
void anastasia_build_ui(void)
{
    anastasia_host_load_settings(&g_theme, &g_analog, &g_tz);
    if (g_theme < 0 || g_theme > 2) g_theme = 0;

    s_root = lv_screen_active();
    lv_obj_set_style_bg_color(s_root, lv_color_hex(theme()->bg), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_root, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_clear_flag(s_root, LV_OBJ_FLAG_SCROLLABLE);

    build_statusbar();

    /* Content fills everything below the 44px status bar. NOTE: LV_PCT() is an
     * encoded value, so "LV_PCT(100) - 44" is invalid — compute the height from
     * the live display resolution instead. */
    lv_coord_t vh = lv_display_get_vertical_resolution(lv_display_get_default());
    s_content = lv_obj_create(s_root);
    lv_obj_set_size(s_content, LV_PCT(100), vh - 44);
    lv_obj_align(s_content, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_obj_set_style_bg_color(s_content, lv_color_hex(theme()->bg), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_content, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_border_width(s_content, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(s_content, 20, LV_PART_MAIN);
    lv_obj_clear_flag(s_content, LV_OBJ_FLAG_SCROLLABLE);

    ui_org_init();
    show_home();

    /* Transparent catcher over the status bar: swipe down here = Control Center.
     * Lives on s_root (survives screen changes) and sits above content. */
    lv_obj_t *trigger = s_trigger = lv_obj_create(s_root);
    lv_obj_remove_style_all(trigger);
    lv_obj_set_size(trigger, LV_PCT(100), 44);
    lv_obj_align(trigger, LV_ALIGN_TOP_MID, 0, 0);
    lv_obj_add_flag(trigger, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_clear_flag(trigger, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_event_cb(trigger, cc_trigger_cb, LV_EVENT_ALL, NULL);

    lv_timer_create(tick_cb, 1000, NULL);
    lv_timer_create(music_timer_cb, 250, NULL);

    /* Start the right way up. */
    int r = anastasia_host_rotlock_get() ? anastasia_host_rotation_load() : anastasia_host_tilt();
    if (r >= 0 && r <= 3) rotate_to(r);
    lv_timer_create(tilt_timer_cb, 200, NULL);
    show_crash_report();
}

void anastasia_sim_goto(int which)
{
    if (which == 1)      show_clock();
    else if (which == 2) show_settings();
    else if (which == 3) show_set_time();
    else if (which == 4) show_wifi();
    else if (which == 5) show_dashboard();
    else if (which == 6) { show_home(); open_control_center(); }
    else if (which == 7) show_calculator();
    else if (which == 8) show_calendar();
    else if (which == 9) show_notes();
    else if (which == 10) show_reminders();
    else                 show_home();
}
