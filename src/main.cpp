/*
 * Anastasia — M5Stack Tab5 (ESP32-P4) launcher OS
 * Hardware foundation: M5GFX (display + touch + power) with LVGL on top.
 *
 * Rendering matches the proven-correct BiscuitManagerTab5 path exactly: LVGL
 * draws into a full-screen M5Canvas sprite (rgb565_nonswapped, PSRAM), which is
 * pushed to the panel with pushSprite(). pushSprite rotates identically to
 * getTouch(), so the displayed pixels and the touch coordinates share one frame
 * — no transform, and no color mangling (the earlier external-buffer pushImage
 * path rotated differently from touch and byte-swapped the colors).
 *
 * The UI (anastasia_ui.c) is pure LVGL and shared with the desktop simulator.
 */
#include <Arduino.h>
#include <stdio.h>
#include <M5GFX.h>
#include <lvgl.h>
#include "anastasia_ui.h"

/* Touch-mapping diagnostic: crosshair + live coordinates at the reported tap.
 * Set to 0 to remove. */
#define ANASTASIA_TOUCH_DEBUG 1

/* ---------------------------------------------------------------------------
 * Orientation — landscape, battery in the RIGHT hand (keyboard on the bottom
 * edge). M5GFX rotation 3 = 270 degrees. Rotation 1 put the battery on the
 * LEFT (the Honeycomb way); 3 is its 180-degree opposite.
 * ------------------------------------------------------------------------- */
static constexpr uint8_t ROTATION = 3;

static constexpr int32_t SCR_W = 1280;
static constexpr int32_t SCR_H = 720;

static M5GFX    lcd;
static M5Canvas canvas(&lcd);   /* full-screen framebuffer LVGL renders into */

static uint32_t tick_cb(void) { return millis(); }

/* Flush: LVGL has drawn into the canvas buffer (direct mode). Push the whole
 * frame once, on the last area of the frame. M5GFX handles rotation + color. */
static void flush_cb(lv_display_t *disp, const lv_area_t *area, uint8_t *px_map) {
    (void)area;
    (void)px_map;
    if (lv_display_flush_is_last(disp)) {
        lcd.startWrite();
        canvas.pushSprite(0, 0);
        lcd.endWrite();
    }
    lv_display_flush_ready(disp);
}

#if ANASTASIA_TOUCH_DEBUG
static lv_obj_t *s_dbg_dot = nullptr;
static lv_obj_t *s_dbg_txt = nullptr;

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

/* Touch: getTouch() returns coordinates in the same rotated frame as the
 * display — the exact call the proven Node manager uses. No transform. */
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

    /* Full-screen canvas LVGL renders into; same color format as the proven
     * Node manager so pushSprite outputs correct colors. */
    canvas.setPsram(true);
    canvas.setColorDepth(lgfx::rgb565_nonswapped);
    canvas.createSprite(SCR_W, SCR_H);

    lv_init();
    lv_tick_set_cb(tick_cb);

    lv_display_t *disp = lv_display_create(SCR_W, SCR_H);
    lv_display_set_flush_cb(disp, flush_cb);
    /* Direct mode: LVGL draws straight into the canvas buffer; we push it. */
    lv_display_set_buffers(disp, canvas.getBuffer(), NULL,
                           (uint32_t)SCR_W * SCR_H * 2, LV_DISPLAY_RENDER_MODE_DIRECT);

    lv_indev_t *indev = lv_indev_create();
    lv_indev_set_type(indev, LV_INDEV_TYPE_POINTER);
    lv_indev_set_read_cb(indev, touch_cb);

    anastasia_build_ui();

#if ANASTASIA_TOUCH_DEBUG
    dbg_overlay_init();
#endif
}

void loop(void) {
    lv_timer_handler();
    delay(5);
}
