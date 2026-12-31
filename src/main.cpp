/*
 * Anastasia — M5Stack Tab5 (ESP32-P4) launcher OS
 * Hardware foundation: M5GFX (display + touch + power) with LVGL on top.
 *
 * Rendering matches the proven BiscuitManagerTab5 path: LVGL draws into a
 * full-screen M5Canvas (rgb565_nonswapped, PSRAM). Each refresh only the
 * changed region is pushed (clip-rect + pushSprite), so updates are cheap and
 * the loop stays free to poll touch fast.
 *
 * Touch: M5GFX's getTouch() doesn't map cleanly to the display frame at this
 * rotation, so a 3-point affine calibration (tap three crosshairs) is solved
 * once and saved to NVS. Hold the screen during boot to recalibrate.
 */
#include <Arduino.h>
#include <stdio.h>
#include <math.h>
#include <Preferences.h>
#include <M5GFX.h>
#include <lvgl.h>
#include "anastasia_ui.h"

/* ---------------------------------------------------------------------------
 * Orientation — landscape, battery in the RIGHT hand. M5GFX rotation 3 = 270.
 * ------------------------------------------------------------------------- */
static constexpr uint8_t ROTATION = 3;
static constexpr int32_t SCR_W = 1280;
static constexpr int32_t SCR_H = 720;

static M5GFX      lcd;
static M5Canvas   canvas(&lcd);
static Preferences prefs;

/* Affine touch correction: sx = ax*rx + bx*ry + cx ; sy = ay*rx + by*ry + cy. */
static float ax = 1, bx = 0, cx = 0;
static float ay = 0, by = 1, cy = 0;

static uint32_t tick_cb(void) { return millis(); }

/* --- Display flush: push only the changed region ------------------------- */
static int32_t du_x1, du_y1, du_x2, du_y2;
static bool    du_dirty = false;

static void flush_cb(lv_display_t *disp, const lv_area_t *area, uint8_t *px_map) {
    (void)px_map;
    if (!du_dirty) {
        du_x1 = area->x1; du_y1 = area->y1; du_x2 = area->x2; du_y2 = area->y2;
        du_dirty = true;
    } else {
        if (area->x1 < du_x1) du_x1 = area->x1;
        if (area->y1 < du_y1) du_y1 = area->y1;
        if (area->x2 > du_x2) du_x2 = area->x2;
        if (area->y2 > du_y2) du_y2 = area->y2;
    }
    if (lv_display_flush_is_last(disp)) {
        lcd.startWrite();
        lcd.setClipRect(du_x1, du_y1, du_x2 - du_x1 + 1, du_y2 - du_y1 + 1);
        canvas.pushSprite(0, 0);
        lcd.clearClipRect();
        lcd.endWrite();
        du_dirty = false;
    }
    lv_display_flush_ready(disp);
}

/* --- Raw touch ----------------------------------------------------------- */
static bool read_raw(int32_t *x, int32_t *y) {
    lgfx::touch_point_t p;
    if (lcd.getTouch(&p, 1) > 0) { *x = p.x; *y = p.y; return true; }
    return false;
}

/* --- Calibration --------------------------------------------------------- */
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
    canvas.drawCircle(px, py, 22, 0xFFFF);
    canvas.drawCircle(px, py, 6, 0xF800);
    canvas.drawLine(px - 36, py, px + 36, py, 0xF800);
    canvas.drawLine(px, py - 36, px, py + 36, 0xF800);
    canvas.pushSprite(0, 0);
}

static void wait_tap(int32_t *rx, int32_t *ry) {
    int32_t x, y;
    while (!read_raw(&x, &y)) delay(8);
    long sx = 0, sy = 0; int n = 0;
    while (read_raw(&x, &y)) { sx += x; sy += y; n++; delay(8); }
    *rx = (int32_t)(sx / n);
    *ry = (int32_t)(sy / n);
    delay(250);
}

static void save_cal(void) {
    prefs.begin("anastasia", false);
    prefs.putFloat("ax", ax); prefs.putFloat("bx", bx); prefs.putFloat("cx", cx);
    prefs.putFloat("ay", ay); prefs.putFloat("by", by); prefs.putFloat("cy", cy);
    prefs.putBool("cal", true);
    prefs.end();
}

static bool load_cal(void) {
    prefs.begin("anastasia", true);
    bool have = prefs.getBool("cal", false);
    if (have) {
        ax = prefs.getFloat("ax", 1); bx = prefs.getFloat("bx", 0); cx = prefs.getFloat("cx", 0);
        ay = prefs.getFloat("ay", 0); by = prefs.getFloat("by", 1); cy = prefs.getFloat("cy", 0);
    }
    prefs.end();
    return have;
}

static void run_calibration(void) {
    const int32_t tx[3] = { 150, 1130,  640 };
    const int32_t ty[3] = { 110,  110,  610 };
    int32_t rx[3], ry[3];
    for (int i = 0; i < 3; i++) {
        draw_cal_screen(tx[i], ty[i], i + 1);
        wait_tap(&rx[i], &ry[i]);
    }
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
}

/* Load saved calibration; recalibrate if none, or if the screen is held at boot. */
static void setup_calibration(void) {
    /* ~1s window: touch held now = recalibrate. */
    canvas.fillSprite(0x0000);
    canvas.setTextColor(0x8410);
    canvas.setTextSize(2);
    canvas.setCursor(60, 60);
    canvas.print("Anastasia");
    canvas.setCursor(60, 100);
    canvas.print("hold screen to recalibrate touch");
    canvas.pushSprite(0, 0);

    bool force = false;
    uint32_t t0 = millis();
    while (millis() - t0 < 1000) {
        int32_t x, y;
        if (read_raw(&x, &y)) { force = true; break; }
        delay(20);
    }
    if (force || !load_cal()) {
        run_calibration();
        save_cal();
    }
}

/* --- Touch read for LVGL ------------------------------------------------- */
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
    } else {
        data->state = LV_INDEV_STATE_RELEASED;
    }
}

void setup(void) {
    lcd.init();                 /* panel + power rails (charger on) */
    lcd.setRotation(ROTATION);
    lcd.setBrightness(160);

    canvas.setPsram(true);
    canvas.setColorDepth(lgfx::rgb565_nonswapped);
    canvas.createSprite(SCR_W, SCR_H);

    setup_calibration();

    lv_init();
    lv_tick_set_cb(tick_cb);

    lv_display_t *disp = lv_display_create(SCR_W, SCR_H);
    lv_display_set_flush_cb(disp, flush_cb);
    lv_display_set_buffers(disp, canvas.getBuffer(), NULL,
                           (uint32_t)SCR_W * SCR_H * 2, LV_DISPLAY_RENDER_MODE_DIRECT);

    lv_indev_t *indev = lv_indev_create();
    lv_indev_set_type(indev, LV_INDEV_TYPE_POINTER);
    lv_indev_set_read_cb(indev, touch_cb);
    /* Poll touch fast so taps aren't missed and press/release stay close. */
    lv_timer_set_period(lv_indev_get_read_timer(indev), 12);

    anastasia_build_ui();
}

void loop(void) {
    lv_timer_handler();
    delay(4);
}
