/*
 * Anastasia — M5Stack Tab5 (ESP32-P4) launcher OS
 * Hardware foundation: M5GFX (display + touch + power) with LVGL on top.
 *
 * Rendering matches the proven BiscuitManagerTab5 path: LVGL draws into a
 * full-screen M5Canvas (rgb565_nonswapped, PSRAM) pushed with pushSprite().
 *
 * Touch: M5GFX's getTouch() does not map cleanly to the display frame at this
 * rotation (the error grows toward the edges — a linear scale/rotation/offset).
 * So we run a 3-point affine calibration at boot: tap three crosshairs, solve
 * the exact correction, apply it to every touch. Capacitive touch is linear, so
 * three points are exact; if touch were already perfect the solve returns ~identity.
 */
#include <Arduino.h>
#include <stdio.h>
#include <math.h>
#include <M5GFX.h>
#include <lvgl.h>
#include "anastasia_ui.h"

/* Crosshair + live coords at the (corrected) tap. Set 0 to remove. */
#define ANASTASIA_TOUCH_DEBUG 1

/* ---------------------------------------------------------------------------
 * Orientation — landscape, battery in the RIGHT hand. M5GFX rotation 3 = 270.
 * ------------------------------------------------------------------------- */
static constexpr uint8_t ROTATION = 3;
static constexpr int32_t SCR_W = 1280;
static constexpr int32_t SCR_H = 720;

static M5GFX    lcd;
static M5Canvas canvas(&lcd);

/* Affine touch correction: sx = ax*rx + bx*ry + cx ; sy = ay*rx + by*ry + cy. */
static float ax = 1, bx = 0, cx = 0;
static float ay = 0, by = 1, cy = 0;

static uint32_t tick_cb(void) { return millis(); }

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

/* ---------------------------------------------------------------------------
 * Touch calibration
 * ------------------------------------------------------------------------- */
static bool read_raw(int32_t *x, int32_t *y) {
    lgfx::touch_point_t p;
    if (lcd.getTouch(&p, 1) > 0) { *x = p.x; *y = p.y; return true; }
    return false;
}

/* Cramer's rule for 3x3 A·x = b. Returns false if singular. */
static bool solve3(const double A[9], const double b[3], double x[3]) {
    double det = A[0]*(A[4]*A[8]-A[5]*A[7]) - A[1]*(A[3]*A[8]-A[5]*A[6]) + A[2]*(A[3]*A[7]-A[4]*A[6]);
    if (fabs(det) < 1e-9) return false;
    double d0 = b[0]*(A[4]*A[8]-A[5]*A[7]) - A[1]*(b[1]*A[8]-A[5]*b[2]) + A[2]*(b[1]*A[7]-A[4]*b[2]);
    double d1 = A[0]*(b[1]*A[8]-A[5]*b[2]) - b[0]*(A[3]*A[8]-A[5]*A[6]) + A[2]*(A[3]*b[2]-b[1]*A[6]);
    double d2 = A[0]*(A[4]*b[2]-b[1]*A[7]) - A[1]*(A[3]*b[2]-b[1]*A[6]) + b[0]*(A[3]*A[7]-A[4]*A[6]);
    x[0] = d0/det; x[1] = d1/det; x[2] = d2/det;
    return true;
}

static void draw_cal_screen(int32_t px, int32_t py, int idx) {
    canvas.fillSprite(0x0000);
    canvas.setTextColor(0xFFFF);
    canvas.setTextSize(3);
    canvas.setCursor(60, 60);
    canvas.print("Touch calibration");
    canvas.setTextSize(2);
    canvas.setCursor(60, 110);
    char b[40];
    snprintf(b, sizeof(b), "Tap the cross  (%d of 3)", idx);
    canvas.print(b);
    /* big target */
    canvas.drawCircle(px, py, 22, 0xFFFF);
    canvas.drawCircle(px, py, 6, 0xF800);
    canvas.drawLine(px - 36, py, px + 36, py, 0xF800);
    canvas.drawLine(px, py - 36, px, py + 36, 0xF800);
    canvas.pushSprite(0, 0);
}

/* Wait for one clean tap; return the averaged raw coords held during it. */
static void wait_tap(int32_t *rx, int32_t *ry) {
    int32_t x, y;
    while (!read_raw(&x, &y)) delay(8);          /* wait for press            */
    long sx = 0, sy = 0; int n = 0;
    while (read_raw(&x, &y)) { sx += x; sy += y; n++; delay(8); }   /* hold    */
    *rx = (int32_t)(sx / n);
    *ry = (int32_t)(sy / n);
    delay(250);                                   /* debounce release          */
}

static void run_calibration(void) {
    const int32_t tx[3] = { 150, 1130,  640 };
    const int32_t ty[3] = { 110,  110,  610 };
    int32_t rx[3], ry[3];

    for (int i = 0; i < 3; i++) {
        draw_cal_screen(tx[i], ty[i], i + 1);
        wait_tap(&rx[i], &ry[i]);
    }

    /* A row per tap = [rawx, rawy, 1]; solve for x-coeffs then y-coeffs. */
    double A[9] = {
        (double)rx[0], (double)ry[0], 1.0,
        (double)rx[1], (double)ry[1], 1.0,
        (double)rx[2], (double)ry[2], 1.0,
    };
    double bX[3] = { (double)tx[0], (double)tx[1], (double)tx[2] };
    double bY[3] = { (double)ty[0], (double)ty[1], (double)ty[2] };
    double cX[3], cY[3];
    if (solve3(A, bX, cX) && solve3(A, bY, cY)) {
        ax = (float)cX[0]; bx = (float)cX[1]; cx = (float)cX[2];
        ay = (float)cY[0]; by = (float)cY[1]; cy = (float)cY[2];
    }
    /* If the solve failed (collinear/bad taps) the identity default stands. */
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

/* Touch read: raw getTouch -> affine correction -> LVGL. */
static void touch_cb(lv_indev_t *indev, lv_indev_data_t *data) {
    int32_t rx, ry;
    if (read_raw(&rx, &ry)) {
        int32_t sx = (int32_t)lroundf(ax * rx + bx * ry + cx);
        int32_t sy = (int32_t)lroundf(ay * rx + by * ry + cy);
        if (sx < 0) sx = 0; else if (sx > SCR_W - 1) sx = SCR_W - 1;
        if (sy < 0) sy = 0; else if (sy > SCR_H - 1) sy = SCR_H - 1;
        data->point.x = sx;
        data->point.y = sy;
        data->state   = LV_INDEV_STATE_PRESSED;
#if ANASTASIA_TOUCH_DEBUG
        if (s_dbg_dot) lv_obj_set_pos(s_dbg_dot, sx - 14, sy - 14);
        if (s_dbg_txt) {
            char b[40];
            snprintf(b, sizeof(b), "touch: %d, %d", (int)sx, (int)sy);
            lv_label_set_text(s_dbg_txt, b);
        }
#endif
    } else {
        data->state = LV_INDEV_STATE_RELEASED;
    }
}

void setup(void) {
    lcd.init();                 /* panel + power rails (charger on)           */
    lcd.setRotation(ROTATION);
    lcd.setBrightness(160);

    canvas.setPsram(true);
    canvas.setColorDepth(lgfx::rgb565_nonswapped);
    canvas.createSprite(SCR_W, SCR_H);

    /* Calibrate before LVGL takes over the screen. */
    run_calibration();

    lv_init();
    lv_tick_set_cb(tick_cb);

    lv_display_t *disp = lv_display_create(SCR_W, SCR_H);
    lv_display_set_flush_cb(disp, flush_cb);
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
