/*
 * Project Anastasia - Tab5 Launcher OS
 * Phase 0: shell spine + Clock app + Settings, on the M5Stack Tab5 (ESP32-P4).
 *
 * Leans on the official espressif/m5stack_tab5 BSP for display/touch/LVGL init,
 * so this file owns only the UI: a status bar, a home launcher, a Clock app
 * (digital + analog), and a Settings screen (theme, clock mode, timezone).
 *
 * MIT licensed. Placeholder project name.
 */
#include <math.h>
#include <stdio.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "nvs_flash.h"
#include "nvs.h"
#include "bsp/esp-bsp.h"
#include "esp_lcd_touch.h"
#include "lvgl.h"

static const char *TAG = "anastasia";

/* ----------------------------------------------------------------------------
 * Themes (design tokens). Cobalt Blue is the default; Teal and Magenta ship too.
 * -------------------------------------------------------------------------- */
typedef struct {
    const char *name;
    uint32_t bg;       /* screen background            */
    uint32_t surface;  /* tiles / cards                */
    uint32_t text;     /* primary text                 */
    uint32_t muted;    /* secondary text               */
    uint32_t accent;   /* accent                       */
} theme_t;

static const theme_t THEMES[] = {
    { "Cobalt Blue", 0x0B0F14, 0x151C24, 0xE7ECF0, 0x8E9AA6, 0x3B82F6 },
    { "Teal",        0x0E1214, 0x151C20, 0xE7ECEE, 0x99A3A7, 0x1D9E75 },
    { "Magenta",     0x120C12, 0x1E161E, 0xF0E7EE, 0xA6939F, 0xD4537E },
};
#define THEME_COUNT ((int)(sizeof(THEMES) / sizeof(THEMES[0])))

/* ----------------------------------------------------------------------------
 * App state
 * -------------------------------------------------------------------------- */
static int   g_theme  = 0;      /* Cobalt default                     */
static bool  g_analog = false;  /* clock mode: digital by default     */
static int   g_tz     = -5;     /* timezone offset in hours (EST)     */
static long  g_base   = 7 * 3600 + 4 * 60; /* demo clock base (07:04:00) */
static long  g_elapsed = 0;     /* seconds since boot                 */

/* Widgets we update over time */
static lv_obj_t *s_root;
static lv_obj_t *s_status_time;
static lv_obj_t *s_content;      /* swappable screen area */
static lv_obj_t *s_digital;      /* digital clock label   */
static lv_obj_t *s_analog_face;  /* analog clock container */
static lv_obj_t *s_hand_h, *s_hand_m, *s_hand_s;
static lv_point_precise_t s_pts_h[2], s_pts_m[2], s_pts_s[2];

static void show_home(void);
static void show_clock(void);
static void show_settings(void);
static void show_touchcal(void);
static void show_touchdiag(void);
static void show_touchcapture(void);

/* Touch calibration (orientation). Raw panel coords are accurate; what can be
 * wrong is how they map onto the rotated display, i.e. swap_xy / mirror_x /
 * mirror_y on the touch controller. Found interactively, persisted to NVS. */
static esp_lcd_touch_handle_t s_touch = NULL;
static lv_indev_t *s_my_indev = NULL;
/* Per-axis touch transform: panel_x = AX*rawx + BX, panel_y = AY*rawy + BY.
 * LVGL's 90-degree rotation then maps panel coords onto the landscape screen.
 * Defaults measured from the Tab5 panel with the capture tool (raw spans
 * x~56..664, y~56..1209 instead of the configured 0..720 / 0..1280). */
static float s_mAX = 1.2162f, s_mBX = -82.7f;
static float s_mAY = 1.1155f, s_mBY = -68.0f;
static lv_obj_t *s_cal_dot = NULL;      /* live touch indicator (on s_root)   */
static lv_obj_t *s_cal_readout = NULL;  /* live x/y + result label             */
static lv_obj_t *s_cal_cross = NULL;    /* tap-target marker (on s_root)       */
static lv_obj_t *s_cal_prompt = NULL;   /* "tap marker N of 4" (on s_root)     */
static lv_obj_t *s_cal_catch = NULL;    /* full-screen press catcher (on s_root)*/
static lv_timer_t *s_diag_timer = NULL; /* diagnostic poll timer               */
static lv_obj_t *s_diag_lbl = NULL;     /* diagnostic raw/range/map readout     */
static int s_rxmin, s_rxmax, s_rymin, s_rymax;  /* raw range seen while dragging */
static lv_timer_t *s_cap_timer = NULL;  /* guided capture timer                 */
static lv_obj_t *s_cap_prompt = NULL;   /* capture step prompt                  */
static lv_obj_t *s_cap_sub = NULL;      /* capture countdown / instructions     */

static inline const theme_t *theme(void) { return &THEMES[g_theme]; }

/* Pull the esp_lcd_touch handle out of the BSP's LVGL input device so we can
 * read raw coordinates ourselves. The handle is the first member of the port's
 * touch context (esp_lvgl_port >= 2.9). */
static void touch_handle_init(void)
{
    lv_indev_t *indev = bsp_display_get_input_dev();
    if (indev) {
        void *dd = lv_indev_get_driver_data(indev);
        if (dd) s_touch = *(esp_lcd_touch_handle_t *)dd;
    }
}

/* Read the raw controller point and read it with esp_lcd_touch. Returns false
 * when nothing is touched. Raw = native panel coords (no swap/mirror set). */
static bool touch_read_raw(int *rx, int *ry)
{
    if (!s_touch) return false;
    uint16_t xs[1]={0}, ys[1]={0}, ss[1]={0}; uint8_t cnt=0;
    esp_lcd_touch_read_data(s_touch);
    if (esp_lcd_touch_get_coordinates(s_touch, xs, ys, ss, &cnt, 1) && cnt>0) {
        *rx = xs[0]; *ry = ys[0];
        return true;
    }
    return false;
}

/* Our own LVGL input device: rescale raw -> full panel range, then LVGL's
 * display rotation maps panel coords to the landscape screen. */
static void my_touch_read(lv_indev_t *drv, lv_indev_data_t *data)
{
    (void)drv;
    int rx, ry;
    if (touch_read_raw(&rx, &ry)) {
        float px = s_mAX * rx + s_mBX;
        float py = s_mAY * ry + s_mBY;
        if (px < 0) px = 0;
        if (px > BSP_LCD_H_RES) px = BSP_LCD_H_RES;
        if (py < 0) py = 0;
        if (py > BSP_LCD_V_RES) py = BSP_LCD_V_RES;
        data->point.x = (int)px;
        data->point.y = (int)py;
        data->state = LV_INDEV_STATE_PRESSED;
    } else {
        data->state = LV_INDEV_STATE_RELEASED;
    }
}

/* Replace the BSP touch indev with ours (so our rescale is in effect). */
static void touch_install(lv_display_t *disp)
{
    lv_indev_t *bsp_iv = bsp_display_get_input_dev();
    if (bsp_iv) lv_indev_enable(bsp_iv, false);
    s_my_indev = lv_indev_create();
    lv_indev_set_type(s_my_indev, LV_INDEV_TYPE_POINTER);
    lv_indev_set_read_cb(s_my_indev, my_touch_read);
    lv_indev_set_display(s_my_indev, disp);
}

static void cal_load(void)
{
    nvs_handle_t h;
    if (nvs_open("anastasia", NVS_READONLY, &h) == ESP_OK) {
        float m[4]; size_t sz = sizeof(m);
        if (nvs_get_blob(h, "touchM", m, &sz) == ESP_OK && sz == sizeof(m)) {
            s_mAX = m[0]; s_mBX = m[1]; s_mAY = m[2]; s_mBY = m[3];
        }
        nvs_close(h);
    }
}

static void cal_save(void)
{
    nvs_handle_t h;
    if (nvs_open("anastasia", NVS_READWRITE, &h) == ESP_OK) {
        float m[4] = { s_mAX, s_mBX, s_mAY, s_mBY };
        nvs_set_blob(h, "touchM", m, sizeof(m));
        nvs_commit(h);
        nvs_close(h);
    }
}

static void now_hms(int *h, int *m, int *s)
{
    long t = (g_base + g_elapsed) % 86400;
    if (t < 0) t += 86400;
    *h = (int)(t / 3600);
    *m = (int)((t / 60) % 60);
    *s = (int)(t % 60);
}

/* ----------------------------------------------------------------------------
 * Small helpers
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
 * Status bar (persistent, top of screen)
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

/* ----------------------------------------------------------------------------
 * Navigation: clear and rebuild the content area
 * -------------------------------------------------------------------------- */
static void clear_content(void)
{
    s_digital = s_analog_face = NULL;
    s_hand_h = s_hand_m = s_hand_s = NULL;
    /* Tear down calibration overlays (they live on s_root, not s_content). */
    if (s_cal_dot)    { lv_obj_delete(s_cal_dot);    s_cal_dot = NULL; }
    if (s_cal_cross)  { lv_obj_delete(s_cal_cross);  s_cal_cross = NULL; }
    if (s_cal_prompt) { lv_obj_delete(s_cal_prompt); s_cal_prompt = NULL; }
    if (s_cal_catch)  { lv_obj_delete(s_cal_catch);  s_cal_catch = NULL; }
    if (s_diag_timer) { lv_timer_delete(s_diag_timer); s_diag_timer = NULL; }
    if (s_cap_timer)  { lv_timer_delete(s_cap_timer);  s_cap_timer = NULL; }
    s_diag_lbl = NULL;
    s_cap_prompt = NULL;
    s_cap_sub = NULL;
    s_cal_readout = NULL;
    if (s_content) lv_obj_clean(s_content);
}

static void nav_home_cb(lv_event_t *e)     { (void)e; show_home(); }
static void nav_clock_cb(lv_event_t *e)    { (void)e; show_clock(); }
static void nav_settings_cb(lv_event_t *e) { (void)e; show_settings(); }
static void nav_touchcal_cb(lv_event_t *e) { (void)e; show_touchcapture(); }

/* A reusable "tile" button for the home grid */
static void home_tile(lv_obj_t *grid, const char *label, const char *sym,
                      bool accent, lv_event_cb_t cb)
{
    lv_obj_t *t = lv_button_create(grid);
    lv_obj_set_size(t, 150, 110);
    lv_obj_set_style_radius(t, 18, LV_PART_MAIN);
    lv_obj_set_style_border_width(t, 0, LV_PART_MAIN);
    lv_obj_set_style_bg_color(t, lv_color_hex(accent ? theme()->accent : theme()->surface), LV_PART_MAIN);
    lv_obj_add_event_cb(t, cb, LV_EVENT_CLICKED, NULL);

    lv_obj_t *col = lv_obj_create(t);
    lv_obj_remove_style_all(col);
    lv_obj_set_size(col, LV_PCT(100), LV_PCT(100));
    lv_obj_set_flex_flow(col, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(col, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    uint32_t fg = accent ? 0x06231B : theme()->text;
    lv_obj_t *icon = text(col, sym, fg, &lv_font_montserrat_28);
    (void)icon;
    lv_obj_t *lbl = text(col, label, fg, NULL);
    lv_obj_set_style_pad_top(lbl, 6, LV_PART_MAIN);
}

/* ----------------------------------------------------------------------------
 * Home launcher
 * -------------------------------------------------------------------------- */
static void show_home(void)
{
    clear_content();

    lv_obj_t *grid = lv_obj_create(s_content);
    lv_obj_remove_style_all(grid);
    lv_obj_set_size(grid, LV_PCT(100), LV_PCT(100));
    lv_obj_set_flex_flow(grid, LV_FLEX_FLOW_ROW_WRAP);
    lv_obj_set_flex_align(grid, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_gap(grid, 22, LV_PART_MAIN);
    /* Non-scrollable so a quick tap isn't swallowed as a scroll gesture. */
    lv_obj_clear_flag(grid, LV_OBJ_FLAG_SCROLLABLE);

    home_tile(grid, "Clock",    LV_SYMBOL_BELL,     true,  nav_clock_cb);
    home_tile(grid, "Settings", LV_SYMBOL_SETTINGS, false, nav_settings_cb);
    home_tile(grid, "Touch",    LV_SYMBOL_EDIT,     false, nav_touchcal_cb);
}

/* ----------------------------------------------------------------------------
 * Clock app
 * -------------------------------------------------------------------------- */
static lv_obj_t *back_button(lv_obj_t *parent)
{
    lv_obj_t *b = lv_button_create(parent);
    lv_obj_set_style_bg_color(b, lv_color_hex(theme()->surface), LV_PART_MAIN);
    lv_obj_set_style_border_width(b, 0, LV_PART_MAIN);
    lv_obj_align(b, LV_ALIGN_TOP_LEFT, 0, 0);
    lv_obj_add_event_cb(b, nav_home_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *l = text(b, LV_SYMBOL_LEFT "  Home", theme()->text, NULL);
    (void)l;
    return b;
}

static void analog_tick(void)
{
    if (!s_analog_face || !s_hand_h) return;
    int h, m, s; now_hms(&h, &m, &s);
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
    back_button(s_content);

    if (!g_analog) {
        int h, m, s; now_hms(&h, &m, &s);
        char buf[16];
        snprintf(buf, sizeof(buf), "%d:%02d:%02d", h ? (h > 12 ? h - 12 : h) : 12, m, s);
        s_digital = text(s_content, buf, theme()->text, &lv_font_montserrat_48);
        lv_obj_align(s_digital, LV_ALIGN_CENTER, 0, -10);

        lv_obj_t *d = text(s_content, "Tuesday, December 30", theme()->muted, NULL);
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
 * Settings
 * -------------------------------------------------------------------------- */
static void theme_changed_cb(lv_event_t *e)
{
    lv_obj_t *dd = lv_event_get_target(e);
    g_theme = lv_dropdown_get_selected(dd);
    lv_obj_set_style_bg_color(s_root, lv_color_hex(theme()->bg), LV_PART_MAIN);
    lv_obj_set_style_bg_color(s_content, lv_color_hex(theme()->bg), LV_PART_MAIN);
    show_settings();
}

static void analog_switch_cb(lv_event_t *e)
{
    lv_obj_t *sw = lv_event_get_target(e);
    g_analog = lv_obj_has_state(sw, LV_STATE_CHECKED);
}

static void tz_changed_cb(lv_event_t *e)
{
    lv_obj_t *dd = lv_event_get_target(e);
    int sel = lv_dropdown_get_selected(dd);   /* 0 -> UTC-8 ... */
    int new_tz = -8 + sel;
    g_base += (long)(new_tz - g_tz) * 3600;
    g_tz = new_tz;
}

static lv_obj_t *settings_row(lv_obj_t *parent, const char *label)
{
    lv_obj_t *row = card(parent);
    lv_obj_set_size(row, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_t *l = text(row, label, theme()->text, NULL);
    (void)l;
    return row;
}

static void show_settings(void)
{
    clear_content();
    back_button(s_content);

    lv_obj_t *list = lv_obj_create(s_content);
    lv_obj_remove_style_all(list);
    lv_obj_set_size(list, 520, LV_SIZE_CONTENT);
    lv_obj_align(list, LV_ALIGN_TOP_MID, 0, 56);
    lv_obj_set_flex_flow(list, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_gap(list, 14, LV_PART_MAIN);
    lv_obj_clear_flag(list, LV_OBJ_FLAG_SCROLLABLE);

    /* Theme */
    lv_obj_t *r1 = settings_row(list, "Theme");
    lv_obj_t *dd = lv_dropdown_create(r1);
    lv_dropdown_set_options(dd, "Cobalt Blue\nTeal\nMagenta");
    lv_dropdown_set_selected(dd, g_theme);
    lv_obj_add_event_cb(dd, theme_changed_cb, LV_EVENT_VALUE_CHANGED, NULL);

    /* Clock mode */
    lv_obj_t *r2 = settings_row(list, "Analog clock");
    lv_obj_t *sw = lv_switch_create(r2);
    if (g_analog) lv_obj_add_state(sw, LV_STATE_CHECKED);
    lv_obj_set_style_bg_color(sw, lv_color_hex(theme()->accent), LV_PART_INDICATOR | LV_STATE_CHECKED);
    lv_obj_add_event_cb(sw, analog_switch_cb, LV_EVENT_VALUE_CHANGED, NULL);

    /* Timezone */
    lv_obj_t *r3 = settings_row(list, "Timezone");
    lv_obj_t *tz = lv_dropdown_create(r3);
    lv_dropdown_set_options(tz,
        "UTC-8 Pacific\nUTC-7 Mountain\nUTC-6 Central\nUTC-5 Eastern\nUTC-4 Atlantic");
    lv_dropdown_set_selected(tz, g_tz + 8);
    lv_obj_add_event_cb(tz, tz_changed_cb, LV_EVENT_VALUE_CHANGED, NULL);
}

/* ----------------------------------------------------------------------------
 * Touch calibration screen
 * -------------------------------------------------------------------------- */
/* Panel-native touch extents (raw coords before any swap/mirror). */
#define CAL_PANEL_W  BSP_LCD_H_RES   /* 720  */
#define CAL_PANEL_H  BSP_LCD_V_RES   /* 1280 */
#define CAL_N 4                      /* number of calibration targets */
#define CAL_INSET 60

static int   s_cal_step = 0;
static float s_cal_raw[CAL_N][2];    /* raw panel coords read at each target  */
static float s_cal_rep[CAL_N][2];    /* LVGL-reported point (= L(raw)) each    */
static int   s_cal_tgt[CAL_N][2];    /* on-screen target positions (display)  */
static double s_cal_resid = 0;

static void show_touchcal(void);     /* fwd: Redo restarts calibration        */
static void show_home(void);

/* Least-squares fit of  out = a*x + b*y + c  over n points (n>=3). */
/* Compute the per-axis rescale from the four captured corners. rawx varies
 * from top to bottom of the screen (-> panel X -> LVGL maps to screen Y);
 * rawy varies left to right (-> panel Y -> screen X). We stretch each raw
 * axis to the full panel range so LVGL's rotation lands taps correctly. */
static void cal_compute(void)
{
    float TLx=s_cal_raw[0][0], TLy=s_cal_raw[0][1];
    float TRx=s_cal_raw[1][0], TRy=s_cal_raw[1][1];
    float BRx=s_cal_raw[2][0], BRy=s_cal_raw[2][1];
    float BLx=s_cal_raw[3][0], BLy=s_cal_raw[3][1];

    float rawx_top  = (TLx + TRx) * 0.5f;
    float rawx_bot  = (BLx + BRx) * 0.5f;
    float rawy_left = (TLy + BLy) * 0.5f;
    float rawy_right= (TRy + BRy) * 0.5f;
    if (fabsf(rawx_bot - rawx_top)   < 1.0f) rawx_bot  = rawx_top  + 1.0f;
    if (fabsf(rawy_left - rawy_right) < 1.0f) rawy_left = rawy_right + 1.0f;

    s_mAX = (float)BSP_LCD_H_RES / (rawx_bot - rawx_top);
    s_mBX = -s_mAX * rawx_top;
    s_mAY = (float)BSP_LCD_V_RES / (rawy_left - rawy_right);
    s_mBY = -s_mAY * rawy_right;

    /* Residual: push each corner's raw through the full pipeline and compare. */
    int HRES = lv_display_get_horizontal_resolution(lv_display_get_default());
    double err = 0;
    for (int i=0;i<CAL_N;i++){
        float px = s_mAX*s_cal_raw[i][0] + s_mBX;
        float py = s_mAY*s_cal_raw[i][1] + s_mBY;
        double sx = HRES - py, sy = px;
        double dx = sx - s_cal_tgt[i][0], dy = sy - s_cal_tgt[i][1];
        err += dx*dx + dy*dy;
    }
    s_cal_resid = sqrt(err / CAL_N);
    cal_save();
}

/* Verify/diagnostic live dot: follows the (corrected) touch via a timer, so it
 * works everywhere (not blocked by widgets under an event handler). */
static void live_dot_timer_cb(lv_timer_t *t)
{
    (void)t;
    if (!s_cal_dot || !s_my_indev) return;
    if (lv_indev_get_state(s_my_indev) == LV_INDEV_STATE_PRESSED) {
        lv_point_t p; lv_indev_get_point(s_my_indev, &p);
        lv_obj_set_pos(s_cal_dot, p.x - 14, p.y - 14);
        lv_obj_clear_flag(s_cal_dot, LV_OBJ_FLAG_HIDDEN);
    }
}

static void cal_redo_cb(lv_event_t *e)  { (void)e; show_touchcal(); }
static void cal_done_cb(lv_event_t *e)  { (void)e; show_home(); }

static void show_verify(void)
{
    clear_content();
    back_button(s_content);

    lv_obj_t *list = lv_obj_create(s_content);
    lv_obj_remove_style_all(list);
    lv_obj_set_size(list, 620, LV_SIZE_CONTENT);
    lv_obj_align(list, LV_ALIGN_TOP_MID, 0, 56);
    lv_obj_set_flex_flow(list, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(list, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_gap(list, 16, LV_PART_MAIN);
    lv_obj_clear_flag(list, LV_OBJ_FLAG_SCROLLABLE);

    char msg[96];
    if (s_cal_resid < 40.0)
        snprintf(msg, sizeof(msg), "Calibrated  (residual %d px)", (int)s_cal_resid);
    else
        snprintf(msg, sizeof(msg), "Rough fit (%d px) - Recalibrate, aim carefully", (int)s_cal_resid);
    s_cal_readout = text(list, msg, theme()->text, NULL);
    text(list, "Touch around to check the dot tracks your finger.", theme()->muted, NULL);

    lv_obj_t *redo = lv_button_create(list);
    lv_obj_set_style_bg_color(redo, lv_color_hex(theme()->surface), LV_PART_MAIN);
    lv_obj_set_style_border_width(redo, 0, LV_PART_MAIN);
    lv_obj_add_event_cb(redo, cal_redo_cb, LV_EVENT_CLICKED, NULL);
    text(redo, "Recalibrate", theme()->text, NULL);

    lv_obj_t *done = lv_button_create(list);
    lv_obj_set_style_bg_color(done, lv_color_hex(theme()->accent), LV_PART_MAIN);
    lv_obj_set_style_border_width(done, 0, LV_PART_MAIN);
    lv_obj_add_event_cb(done, cal_done_cb, LV_EVENT_CLICKED, NULL);
    text(done, "Done", 0x06231B, NULL);

    /* Live dot overlay. */
    s_cal_dot = lv_obj_create(s_root);
    lv_obj_remove_style_all(s_cal_dot);
    lv_obj_set_size(s_cal_dot, 28, 28);
    lv_obj_set_style_radius(s_cal_dot, LV_RADIUS_CIRCLE, LV_PART_MAIN);
    lv_obj_set_style_bg_color(s_cal_dot, lv_color_hex(theme()->accent), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_cal_dot, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_border_width(s_cal_dot, 2, LV_PART_MAIN);
    lv_obj_set_style_border_color(s_cal_dot, lv_color_hex(0xFFFFFF), LV_PART_MAIN);
    lv_obj_add_flag(s_cal_dot, LV_OBJ_FLAG_IGNORE_LAYOUT);
    lv_obj_add_flag(s_cal_dot, LV_OBJ_FLAG_HIDDEN);
    lv_obj_clear_flag(s_cal_dot, LV_OBJ_FLAG_SCROLLABLE);
    s_diag_timer = lv_timer_create(live_dot_timer_cb, 40, NULL);
}

static void cal_place_crosshair(void)
{
    int tx = s_cal_tgt[s_cal_step][0], ty = s_cal_tgt[s_cal_step][1];
    lv_obj_set_pos(s_cal_cross, tx - 25, ty - 25);
    if (s_cal_prompt) {
        char b[64]; snprintf(b, sizeof(b), "Tap the circle   (%d / %d)", s_cal_step+1, CAL_N);
        lv_label_set_text(s_cal_prompt, b);
    }
}

/* A press anywhere records the raw coords for the current target, pairs them
 * with its known screen position, then advances. Reads raw straight from the
 * controller so a wrong current mapping cannot affect calibration. */
static void cal_capture_cb(lv_event_t *e)
{
    (void)e;
    if (!s_touch || s_cal_step >= CAL_N) return;
    uint16_t xs[1]={0}, ys[1]={0}, str[1]={0}; uint8_t cnt=0;
    esp_lcd_touch_read_data(s_touch);
    if (!esp_lcd_touch_get_coordinates(s_touch, xs, ys, str, &cnt, 1) || cnt==0) return;

    lv_indev_t *indev = lv_indev_active();
    lv_point_t p = {0,0};
    if (indev) lv_indev_get_point(indev, &p);

    int i = s_cal_step;
    s_cal_raw[i][0]=xs[0]; s_cal_raw[i][1]=ys[0];
    s_cal_rep[i][0]=p.x;   s_cal_rep[i][1]=p.y;
    s_cal_step++;

    if (s_cal_step >= CAL_N) { cal_compute(); show_verify(); }
    else cal_place_crosshair();
}

static void show_touchcal(void)
{
    clear_content();

    /* Capture with identity orientation so raw + reported readings are clean. */
    s_cal_step = 0;

    int W = lv_display_get_horizontal_resolution(lv_display_get_default());
    int H = lv_display_get_vertical_resolution(lv_display_get_default());
    s_cal_tgt[0][0]=CAL_INSET;   s_cal_tgt[0][1]=CAL_INSET;
    s_cal_tgt[1][0]=W-CAL_INSET; s_cal_tgt[1][1]=CAL_INSET;
    s_cal_tgt[2][0]=W-CAL_INSET; s_cal_tgt[2][1]=H-CAL_INSET;
    s_cal_tgt[3][0]=CAL_INSET;   s_cal_tgt[3][1]=H-CAL_INSET;

    /* Full-screen press catcher (so a tap anywhere is recorded). */
    s_cal_catch = lv_button_create(s_root);
    lv_obj_remove_style_all(s_cal_catch);
    lv_obj_set_size(s_cal_catch, LV_PCT(100), LV_PCT(100));
    lv_obj_set_pos(s_cal_catch, 0, 0);
    lv_obj_set_style_bg_color(s_cal_catch, lv_color_hex(theme()->bg), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_cal_catch, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_add_event_cb(s_cal_catch, cal_capture_cb, LV_EVENT_PRESSED, NULL);

    /* Target ring (drawn above the catcher; non-clickable so presses fall through). */
    s_cal_cross = lv_obj_create(s_root);
    lv_obj_remove_style_all(s_cal_cross);
    lv_obj_set_size(s_cal_cross, 50, 50);
    lv_obj_set_style_radius(s_cal_cross, LV_RADIUS_CIRCLE, LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_cal_cross, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(s_cal_cross, 4, LV_PART_MAIN);
    lv_obj_set_style_border_color(s_cal_cross, lv_color_hex(theme()->accent), LV_PART_MAIN);
    lv_obj_add_flag(s_cal_cross, LV_OBJ_FLAG_IGNORE_LAYOUT);

    s_cal_prompt = lv_label_create(s_root);
    lv_obj_set_style_text_color(s_cal_prompt, lv_color_hex(theme()->text), LV_PART_MAIN);
    lv_obj_align(s_cal_prompt, LV_ALIGN_CENTER, 0, 0);

    cal_place_crosshair();
}

/* ----------------------------------------------------------------------------
 * Touch diagnostic: show raw controller coords, the range seen while dragging,
 * and where LVGL maps them. This is how we see what the panel actually reports.
 * -------------------------------------------------------------------------- */
static void cal_cal_cb(lv_event_t *e) { (void)e; show_touchcal(); }

static void diag_timer_cb(lv_timer_t *t)
{
    (void)t;
    if (!s_touch || !s_diag_lbl) return;
    uint16_t xs[1]={0}, ys[1]={0}, st[1]={0}; uint8_t cnt=0;
    esp_lcd_touch_read_data(s_touch);
    bool down = esp_lcd_touch_get_coordinates(s_touch, xs, ys, st, &cnt, 1) && cnt>0;

    lv_point_t p = {0,0};
    lv_indev_t *iv = s_my_indev;
    if (iv) lv_indev_get_point(iv, &p);

    if (down) {
        if ((int)xs[0] < s_rxmin) s_rxmin = xs[0];
        if ((int)xs[0] > s_rxmax) s_rxmax = xs[0];
        if ((int)ys[0] < s_rymin) s_rymin = ys[0];
        if ((int)ys[0] > s_rymax) s_rymax = ys[0];
        if (s_cal_dot) {
            lv_obj_set_pos(s_cal_dot, p.x - 14, p.y - 14);
            lv_obj_clear_flag(s_cal_dot, LV_OBJ_FLAG_HIDDEN);
        }
    }

    char b[240];
    snprintf(b, sizeof(b),
        "RAW   x %4d   y %4d   (%s)\n"
        "range x %d..%d   y %d..%d\n"
        "MAP   x %4d   y %4d\n"
        "screen %d x %d    panel max %d / %d",
        xs[0], ys[0], down ? "down" : "up",
        (s_rxmin>s_rxmax?0:s_rxmin), (s_rxmax<s_rxmin?0:s_rxmax),
        (s_rymin>s_rymax?0:s_rymin), (s_rymax<s_rymin?0:s_rymax),
        (int)p.x, (int)p.y,
        (int)lv_display_get_horizontal_resolution(lv_display_get_default()),
        (int)lv_display_get_vertical_resolution(lv_display_get_default()),
        CAL_PANEL_W, CAL_PANEL_H);
    lv_label_set_text(s_diag_lbl, b);
}

static void show_touchdiag(void)
{
    clear_content();

    /* Identity orientation so RAW shows the panel's native report. */
    s_rxmin=99999; s_rxmax=-99999; s_rymin=99999; s_rymax=-99999;

    s_diag_lbl = lv_label_create(s_content);
    lv_obj_set_style_text_color(s_diag_lbl, lv_color_hex(theme()->text), LV_PART_MAIN);
    lv_obj_set_style_text_font(s_diag_lbl, &lv_font_montserrat_28, LV_PART_MAIN);
    lv_obj_align(s_diag_lbl, LV_ALIGN_TOP_MID, 0, 8);
    lv_label_set_text(s_diag_lbl, "Drag a finger over the whole screen...");

    /* Buttons along the bottom (the live half), so they stay reachable. */
    lv_obj_t *home = lv_button_create(s_content);
    lv_obj_set_style_bg_color(home, lv_color_hex(theme()->accent), LV_PART_MAIN);
    lv_obj_set_style_border_width(home, 0, LV_PART_MAIN);
    lv_obj_align(home, LV_ALIGN_BOTTOM_MID, -90, -8);
    lv_obj_add_event_cb(home, cal_done_cb, LV_EVENT_CLICKED, NULL);
    text(home, "Home", 0x06231B, NULL);

    lv_obj_t *cal = lv_button_create(s_content);
    lv_obj_set_style_bg_color(cal, lv_color_hex(theme()->surface), LV_PART_MAIN);
    lv_obj_set_style_border_width(cal, 0, LV_PART_MAIN);
    lv_obj_align(cal, LV_ALIGN_BOTTOM_MID, 90, -8);
    lv_obj_add_event_cb(cal, cal_cal_cb, LV_EVENT_CLICKED, NULL);
    text(cal, "4-pt cal", theme()->text, NULL);

    s_cal_dot = lv_obj_create(s_root);
    lv_obj_remove_style_all(s_cal_dot);
    lv_obj_set_size(s_cal_dot, 28, 28);
    lv_obj_set_style_radius(s_cal_dot, LV_RADIUS_CIRCLE, LV_PART_MAIN);
    lv_obj_set_style_bg_color(s_cal_dot, lv_color_hex(theme()->accent), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_cal_dot, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_border_width(s_cal_dot, 2, LV_PART_MAIN);
    lv_obj_set_style_border_color(s_cal_dot, lv_color_hex(0xFFFFFF), LV_PART_MAIN);
    lv_obj_add_flag(s_cal_dot, LV_OBJ_FLAG_IGNORE_LAYOUT);
    lv_obj_add_flag(s_cal_dot, LV_OBJ_FLAG_HIDDEN);
    lv_obj_clear_flag(s_cal_dot, LV_OBJ_FLAG_SCROLLABLE);

    s_diag_timer = lv_timer_create(diag_timer_cb, 40, NULL);
}

/* ----------------------------------------------------------------------------
 * Guided capture: walks through holding each corner/center, printing the raw
 * controller coordinates to the USB serial console for upload. Robust to dead
 * zones: an unreachable point simply logs no samples in its window.
 * -------------------------------------------------------------------------- */
#define CAP_STEPS 5
#define CAP_STEP_TICKS 50   /* 5 s per point at 100 ms/tick */
static const char *CAP_LBL[CAP_STEPS]  = { "TL", "TR", "BR", "BL", "CENTER" };
static const char *CAP_NAME[CAP_STEPS] = { "TOP-LEFT", "TOP-RIGHT", "BOTTOM-RIGHT", "BOTTOM-LEFT", "CENTER" };
static int s_cap_step = 0, s_cap_tick = 0;

static void capture_timer_cb(lv_timer_t *t)
{
    if (!s_touch || !s_cap_prompt) return;
    uint16_t xs[1]={0}, ys[1]={0}, ss[1]={0}; uint8_t cnt=0;
    esp_lcd_touch_read_data(s_touch);
    bool down = esp_lcd_touch_get_coordinates(s_touch, xs, ys, ss, &cnt, 1) && cnt>0;
    lv_point_t p = {0,0};
    lv_indev_t *iv = s_my_indev;
    if (iv) lv_indev_get_point(iv, &p);

    if (s_cap_step < CAP_STEPS && down) {
        printf("%s %u %u %d %d\n", CAP_LBL[s_cap_step], xs[0], ys[0], (int)p.x, (int)p.y);
        if (s_cal_dot) {
            lv_obj_set_pos(s_cal_dot, p.x - 14, p.y - 14);
            lv_obj_clear_flag(s_cal_dot, LV_OBJ_FLAG_HIDDEN);
        }
    }

    s_cap_tick++;
    if (s_cap_step < CAP_STEPS) {
        int left = (CAP_STEP_TICKS - s_cap_tick) / 10 + 1;
        char b[80]; snprintf(b, sizeof(b), "Touch & HOLD:  %s", CAP_NAME[s_cap_step]);
        lv_label_set_text(s_cap_prompt, b);
        char s[16]; snprintf(s, sizeof(s), "%d", left < 1 ? 1 : left);
        lv_label_set_text(s_cap_sub, s);
        if (s_cap_tick >= CAP_STEP_TICKS) {
            s_cap_step++; s_cap_tick = 0;
            if (s_cap_step >= CAP_STEPS) {
                printf("DONE\n");
                lv_label_set_text(s_cap_prompt, "Capture complete");
                lv_label_set_text(s_cap_sub, "Stop the serial console, save the text, and upload it.");
            }
        }
    }
}

static void cap_live_cb(lv_event_t *e) { (void)e; show_touchdiag(); }

static void show_touchcapture(void)
{
    clear_content();
    s_cap_step = 0; s_cap_tick = 0;

    printf("\n=== ANASTASIA TOUCH CAPTURE ===\n");
    printf("screen %dx%d  panel_max %d/%d\n",
           (int)lv_display_get_horizontal_resolution(lv_display_get_default()),
           (int)lv_display_get_vertical_resolution(lv_display_get_default()),
           CAL_PANEL_W, CAL_PANEL_H);
    printf("fmt: LABEL rawx rawy mapx mapy\n");

    s_cap_prompt = lv_label_create(s_content);
    lv_obj_set_style_text_color(s_cap_prompt, lv_color_hex(theme()->text), LV_PART_MAIN);
    lv_obj_set_style_text_font(s_cap_prompt, &lv_font_montserrat_28, LV_PART_MAIN);
    lv_obj_align(s_cap_prompt, LV_ALIGN_TOP_MID, 0, 20);
    lv_label_set_text(s_cap_prompt, "Get ready...");

    s_cap_sub = lv_label_create(s_content);
    lv_obj_set_style_text_color(s_cap_sub, lv_color_hex(theme()->muted), LV_PART_MAIN);
    lv_obj_set_style_text_font(s_cap_sub, &lv_font_montserrat_48, LV_PART_MAIN);
    lv_obj_align(s_cap_sub, LV_ALIGN_CENTER, 0, 0);
    lv_label_set_text(s_cap_sub, "");

    lv_obj_t *home = lv_button_create(s_content);
    lv_obj_set_style_bg_color(home, lv_color_hex(theme()->accent), LV_PART_MAIN);
    lv_obj_set_style_border_width(home, 0, LV_PART_MAIN);
    lv_obj_align(home, LV_ALIGN_BOTTOM_MID, -90, -8);
    lv_obj_add_event_cb(home, cal_done_cb, LV_EVENT_CLICKED, NULL);
    text(home, "Home", 0x06231B, NULL);

    lv_obj_t *live = lv_button_create(s_content);
    lv_obj_set_style_bg_color(live, lv_color_hex(theme()->surface), LV_PART_MAIN);
    lv_obj_set_style_border_width(live, 0, LV_PART_MAIN);
    lv_obj_align(live, LV_ALIGN_BOTTOM_MID, 90, -8);
    lv_obj_add_event_cb(live, cap_live_cb, LV_EVENT_CLICKED, NULL);
    text(live, "Live view", theme()->text, NULL);

    s_cal_dot = lv_obj_create(s_root);
    lv_obj_remove_style_all(s_cal_dot);
    lv_obj_set_size(s_cal_dot, 28, 28);
    lv_obj_set_style_radius(s_cal_dot, LV_RADIUS_CIRCLE, LV_PART_MAIN);
    lv_obj_set_style_bg_color(s_cal_dot, lv_color_hex(theme()->accent), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_cal_dot, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_border_width(s_cal_dot, 2, LV_PART_MAIN);
    lv_obj_set_style_border_color(s_cal_dot, lv_color_hex(0xFFFFFF), LV_PART_MAIN);
    lv_obj_add_flag(s_cal_dot, LV_OBJ_FLAG_IGNORE_LAYOUT);
    lv_obj_add_flag(s_cal_dot, LV_OBJ_FLAG_HIDDEN);
    lv_obj_clear_flag(s_cal_dot, LV_OBJ_FLAG_SCROLLABLE);

    s_cap_timer = lv_timer_create(capture_timer_cb, 100, NULL);
}

/* ----------------------------------------------------------------------------
 * 1 Hz tick: advance the clock, refresh status bar + visible clock
 * -------------------------------------------------------------------------- */
static void tick_cb(lv_timer_t *t)
{
    (void)t;
    g_elapsed++;
    int h, m, s; now_hms(&h, &m, &s);

    if (s_status_time) {
        char buf[16];
        snprintf(buf, sizeof(buf), "%d:%02d %s",
                 h ? (h > 12 ? h - 12 : h) : 12, m, h < 12 ? "AM" : "PM");
        lv_label_set_text(s_status_time, buf);
    }
    if (s_digital) {
        char buf[16];
        snprintf(buf, sizeof(buf), "%d:%02d:%02d", h ? (h > 12 ? h - 12 : h) : 12, m, s);
        lv_label_set_text(s_digital, buf);
    }
    analog_tick();
}

/* ----------------------------------------------------------------------------
 * Build the whole UI
 * -------------------------------------------------------------------------- */
static void build_ui(void)
{
    s_root = lv_screen_active();
    lv_obj_set_style_bg_color(s_root, lv_color_hex(theme()->bg), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_root, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_clear_flag(s_root, LV_OBJ_FLAG_SCROLLABLE);

    build_statusbar();

    s_content = lv_obj_create(s_root);
    lv_obj_set_size(s_content, LV_PCT(100), LV_PCT(100) - 44);
    lv_obj_align(s_content, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_obj_set_style_bg_color(s_content, lv_color_hex(theme()->bg), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_content, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_border_width(s_content, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(s_content, 20, LV_PART_MAIN);
    lv_obj_clear_flag(s_content, LV_OBJ_FLAG_SCROLLABLE);

    show_home();
    lv_timer_create(tick_cb, 1000, NULL);
}

/* ----------------------------------------------------------------------------
 * OTA: mark this image valid so the dual-slot bootloader keeps it.
 * -------------------------------------------------------------------------- */
static void ota_mark_valid(void)
{
    const esp_partition_t *running = esp_ota_get_running_partition();
    esp_ota_img_states_t st;
    if (esp_ota_get_state_partition(running, &st) == ESP_OK) {
        if (st == ESP_OTA_IMG_PENDING_VERIFY) {
            ESP_LOGI(TAG, "New image booted OK; marking valid (rollback cancelled).");
            esp_ota_mark_app_valid_cancel_rollback();
        }
    }
}

void app_main(void)
{
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        nvs_flash_erase();
        nvs_flash_init();
    }

    /* The Tab5 panel is natively 720x1280 portrait. The BSP's default start
     * enables software rotation, so LV_DISPLAY_ROTATION_90 gives 1280x720
     * landscape with LVGL transforming touch to match. (CPU rotation, not PPA:
     * PPA rotates the image the opposite way from LVGL's touch transform, which
     * throws the touch mapping off.) Residual orientation is fixed in Touch setup. */
    lv_display_t *disp = bsp_display_start();
    bsp_display_rotate(disp, LV_DISPLAY_ROTATION_90);
    bsp_display_backlight_on();

    /* Touch: grab the controller handle, load the saved rescale calibration,
     * and install our own input device that corrects the panel's coordinate
     * range. Tunable via Home -> Touch. */
    bsp_display_lock(0);
    touch_handle_init();
    cal_load();
    touch_install(disp);
    build_ui();
    bsp_display_unlock();

    ota_mark_valid();
    ESP_LOGI(TAG, "Anastasia Phase 0 up.");
}
