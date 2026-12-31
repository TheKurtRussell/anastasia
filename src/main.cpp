/*
 * Anastasia — M5Stack Tab5 (ESP32-P4) launcher OS
 * Hardware foundation: M5GFX (display + touch + power) with LVGL on top.
 *
 * Why M5GFX: it is M5Stack's own driver for this exact board. lcd.init()
 * brings up the panel AND the board power rails with the charger ON, and
 * lcd.getTouch() initialises/wakes the GT911 and returns coordinates already
 * mapped for the active rotation. This is the proven-smooth path taken from a
 * working Tab5 project (BiscuitManagerTab5) — the piece the generic ESP-IDF
 * touch BSP got wrong.
 *
 * Rotation is owned entirely by M5GFX (setRotation). Because both the display
 * flush (pushImage) and the touch read (getTouch) run in that same rotated
 * space, LVGL lives purely in 1280x720 landscape with NO rotation and NO
 * coordinate transform of its own. That removes the entire class of touch
 * accuracy / responsiveness bugs we were fighting.
 *
 * The UI itself (anastasia_ui.c) is pure LVGL and is shared verbatim with the
 * desktop simulator.
 */
#include <Arduino.h>
#include <stdio.h>
#include <M5GFX.h>
#include <lgfx/v1/platforms/esp32p4/Panel_DSI.hpp>
#include <lvgl.h>
#include <esp_heap_caps.h>
#include "anastasia_ui.h"

/* Touch-mapping diagnostic: draws a crosshair with live coordinates exactly
 * where the firmware thinks each tap lands. Set to 0 to remove. */
#define ANASTASIA_TOUCH_DEBUG 1

/* ---------------------------------------------------------------------------
 * Orientation
 * Landscape with the battery in the RIGHT hand (the keyboard connects to the
 * plugs on the bottom edge in this orientation). M5GFX rotation 1 = 90 degrees.
 * If on first flash the battery ends up on the LEFT, change this to 3 — it is
 * the only knob that controls which hand the battery sits in.
 * ------------------------------------------------------------------------- */
static constexpr uint8_t ROTATION = 1;

/* Landscape logical resolution LVGL draws in. */
static constexpr int32_t SCR_W = 1280;
static constexpr int32_t SCR_H = 720;

/* Partial draw buffers: 1/6 of the screen each, double-buffered, in PSRAM
 * (plenty of it — 32 MB — and DMA-capable on the P4). RGB565 = 2 bytes/px. */
static constexpr int32_t BUF_LINES = SCR_H / 6;            /* 120 lines      */
static constexpr size_t  BUF_BYTES = (size_t)SCR_W * BUF_LINES * 2;

static M5GFX   lcd;
static uint8_t *buf1 = nullptr;
static uint8_t *buf2 = nullptr;

/* LVGL needs a millisecond tick source. */
static uint32_t tick_cb(void) { return millis(); }

/* Flush: setRotation is active, so push straight through — M5GFX maps the
 * landscape (x,y,w,h) block onto the physical panel. px_map is RGB565,
 * little-endian, which matches the DSI panel's native (non-swapped) order. */
static void flush_cb(lv_display_t *disp, const lv_area_t *area, uint8_t *px_map) {
    const int32_t w = area->x2 - area->x1 + 1;
    const int32_t h = area->y2 - area->y1 + 1;
    lcd.startWrite();
    /* LVGL's RGB565 bytes are the opposite order from what this DSI panel
     * expects, so hand M5GFX a swapped-565 pointer and it byte-swaps on push. */
    lcd.pushImage(area->x1, area->y1, w, h, reinterpret_cast<const lgfx::swap565_t *>(px_map));
    lcd.endWrite();
    lv_display_flush_ready(disp);
}

#if ANASTASIA_TOUCH_DEBUG
static lv_obj_t *s_dbg_dot = nullptr;
static lv_obj_t *s_dbg_txt = nullptr;

/* Overlay on the top layer (spans the whole display in absolute coords). */
static void dbg_overlay_init(void) {
    lv_obj_t *top = lv_layer_top();

    s_dbg_dot = lv_obj_create(top);
    lv_obj_remove_style_all(s_dbg_dot);
    lv_obj_set_size(s_dbg_dot, 28, 28);
    lv_obj_set_style_radius(s_dbg_dot, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_border_width(s_dbg_dot, 3, 0);
    lv_obj_set_style_border_color(s_dbg_dot, lv_color_hex(0xFF2D55), 0);
    lv_obj_set_style_bg_opa(s_dbg_dot, LV_OPA_TRANSP, 0);
    lv_obj_add_flag(s_dbg_dot, LV_OBJ_FLAG_IGNORE_LAYOUT);
    lv_obj_clear_flag(s_dbg_dot, LV_OBJ_FLAG_CLICKABLE);

    s_dbg_txt = lv_label_create(top);
    lv_obj_set_style_text_color(s_dbg_txt, lv_color_hex(0xFF2D55), 0);
    lv_label_set_text(s_dbg_txt, "touch: --");
    lv_obj_align(s_dbg_txt, LV_ALIGN_TOP_MID, 0, 24);
}
#endif

/* Touch: getTouch() returns landscape coordinates because setRotation is
 * active — the same call the proven Node manager uses. No transform. */
static void touch_cb(lv_indev_t *indev, lv_indev_data_t *data) {
    lgfx::touch_point_t p;
    if (lcd.getTouch(&p, 1) > 0) {
        data->point.x = p.x;
        data->point.y = p.y;
        data->state   = LV_INDEV_STATE_PRESSED;
#if ANASTASIA_TOUCH_DEBUG
        if (s_dbg_dot) lv_obj_set_pos(s_dbg_dot, p.x - 14, p.y - 14);
        if (s_dbg_txt) {
            char b[40];
            snprintf(b, sizeof(b), "touch: %d, %d", (int)p.x, (int)p.y);
            lv_label_set_text(s_dbg_txt, b);
        }
#endif
    } else {
        data->state   = LV_INDEV_STATE_RELEASED;
    }
}

void setup(void) {
    /* Display + touch + power, the M5 way. Charger stays on. */
    lcd.init();
    lcd.setRotation(ROTATION);
    lcd.setBrightness(160);

    /* LVGL */
    lv_init();
    lv_tick_set_cb(tick_cb);

    buf1 = static_cast<uint8_t *>(heap_caps_malloc(BUF_BYTES, MALLOC_CAP_SPIRAM));
    buf2 = static_cast<uint8_t *>(heap_caps_malloc(BUF_BYTES, MALLOC_CAP_SPIRAM));

    lv_display_t *disp = lv_display_create(SCR_W, SCR_H);
    lv_display_set_flush_cb(disp, flush_cb);
    lv_display_set_buffers(disp, buf1, buf2, BUF_BYTES, LV_DISPLAY_RENDER_MODE_PARTIAL);

    lv_indev_t *indev = lv_indev_create();
    lv_indev_set_type(indev, LV_INDEV_TYPE_POINTER);
    lv_indev_set_read_cb(indev, touch_cb);

    /* Build the launcher shell (pure LVGL, shared with the simulator). */
    anastasia_build_ui();

#if ANASTASIA_TOUCH_DEBUG
    dbg_overlay_init();
#endif
}

void loop(void) {
    lv_timer_handler();
    delay(5);
}
