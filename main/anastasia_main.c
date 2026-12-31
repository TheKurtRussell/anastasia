/*
 * Project Anastasia - Tab5 Launcher OS
 * Phase 0: shell spine + Clock app + Settings, on the M5Stack Tab5 (ESP32-P4).
 *
 * Leans on the official espressif/m5stack_tab5 BSP for display/touch/LVGL init,
 * so this file owns only the UI: a status bar, a home launcher, a Clock app
 * (digital + analog), and a Settings screen (theme, clock mode, timezone).
 *
 * Display: portrait-native 720x1280 panel, rotated to 1280x720 landscape with
 * LV_DISPLAY_ROTATION_90 so the battery sits in the right hand and the keyboard
 * plugs into the bottom edge. Touch is the BSP's stock GT911 input (LVGL maps
 * the coordinates through the same rotation) -- this matches the proven, snappy
 * configuration from the Honeycomb project on the same hardware.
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
#include "bsp/esp-bsp.h"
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

static inline const theme_t *theme(void) { return &THEMES[g_theme]; }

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
    if (s_content) lv_obj_clean(s_content);
}

static void nav_home_cb(lv_event_t *e)     { (void)e; show_home(); }
static void nav_clock_cb(lv_event_t *e)    { (void)e; show_clock(); }
static void nav_settings_cb(lv_event_t *e) { (void)e; show_settings(); }

/* A reusable "tile" button for the home grid */
static void home_tile(lv_obj_t *grid, const char *label, const char *sym,
                      bool accent, lv_event_cb_t cb)
{
    lv_obj_t *t = lv_button_create(grid);
    lv_obj_set_size(t, 170, 130);
    lv_obj_set_style_radius(t, 18, LV_PART_MAIN);
    lv_obj_set_style_border_width(t, 0, LV_PART_MAIN);
    lv_obj_set_style_bg_color(t, lv_color_hex(accent ? theme()->accent : theme()->surface), LV_PART_MAIN);
    lv_obj_add_event_cb(t, cb, LV_EVENT_CLICKED, NULL);

    lv_obj_t *col = lv_obj_create(t);
    lv_obj_remove_style_all(col);
    lv_obj_set_size(col, LV_PCT(100), LV_PCT(100));
    lv_obj_set_flex_flow(col, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(col, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_clear_flag(col, LV_OBJ_FLAG_SCROLLABLE);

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
    lv_obj_set_style_pad_gap(grid, 24, LV_PART_MAIN);
    /* Non-scrollable so a quick tap isn't swallowed as a scroll gesture. */
    lv_obj_clear_flag(grid, LV_OBJ_FLAG_SCROLLABLE);

    home_tile(grid, "Clock",    LV_SYMBOL_BELL,     true,  nav_clock_cb);
    home_tile(grid, "Settings", LV_SYMBOL_SETTINGS, false, nav_settings_cb);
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
    lv_obj_clear_flag(row, LV_OBJ_FLAG_SCROLLABLE);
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
    lv_obj_set_size(list, 560, LV_SIZE_CONTENT);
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

    /* The BSP brings up the MIPI-DSI panel, GT911 touch, the display rail and
     * LVGL. We start it with a custom config for ONE reason: the Tab5 wires the
     * GT911 with no interrupt pin, so LVGL must POLL the touch. The default
     * task_max_sleep_ms is 500ms, which on a static screen lets the LVGL task
     * sleep ~0.5s between polls -> touch feels delayed with a "cooldown". A
     * small sleep makes it poll continuously (like M5Unified's loop) -> snappy. */
    bsp_display_cfg_t cfg = {
        .lvgl_port_cfg = ESP_LVGL_PORT_INIT_CONFIG(),
        .buffer_size   = BSP_LCD_H_RES * CONFIG_BSP_LCD_DRAW_BUF_HEIGHT,
        .double_buffer = true,
        .flags = {
            .buff_dma    = true,
            .buff_spiram = false,
            .sw_rotate   = true,
        },
    };
    cfg.lvgl_port_cfg.task_max_sleep_ms = 10;   /* wake often even when idle */
    lv_display_t *disp = bsp_display_start_with_config(&cfg);
    bsp_display_backlight_on();

    /* Landscape, battery in the right hand (keyboard plugs into the bottom
     * edge). The panel is portrait-native 720x1280; LVGL rotation 90 gives
     * 1280x720 and maps the stock BSP touch through the same rotation. */
    if (bsp_display_lock(1000)) {
        /* DIAGNOSTIC: 270 = Honeycomb's proven-good rotation (battery left).
         * Testing whether touch is accurate/responsive here vs at 90. */
        lv_display_set_rotation(disp, LV_DISPLAY_ROTATION_270);

        /* Force the touch input to POLLED mode and poll it fast (~80Hz). The
         * Tab5 touch controller may be registered in interrupt (EVENT) mode; if
         * its INT line isn't delivering, LVGL reads touch only rarely -> the
         * multi-second delay + "cooldown". Polling makes it responsive no matter
         * what the interrupt does, which is what we actually want for a UI. */
        lv_indev_t *tp = bsp_display_get_input_dev();
        if (tp) {
            lv_indev_set_mode(tp, LV_INDEV_MODE_TIMER);
            lv_timer_t *rt = lv_indev_get_read_timer(tp);
            if (rt) lv_timer_set_period(rt, 12);
            ESP_LOGI(TAG, "touch indev forced to polled mode @ ~80Hz");
        } else {
            ESP_LOGW(TAG, "no touch indev from BSP");
        }

        build_ui();
        bsp_display_unlock();
    }

    ota_mark_valid();
    ESP_LOGI(TAG, "Anastasia Phase 0 up.");
}
