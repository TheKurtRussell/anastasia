/*
 * Anastasia — M5Stack Tab5 (ESP32-P4) launcher OS
 * Hardware foundation: M5Unified (display + touch + power + RTC/IMU) with LVGL.
 *
 * M5Unified is M5's full BSP. M5.begin() brings up the panel, touch, power
 * rails (charger stays on) and the on-board RTC/IMU. Display + touch go through
 * M5.Display (an M5GFX instance), so the proven-smooth render/touch path is
 * unchanged from the M5GFX build: LVGL draws into a full-screen M5Canvas
 * (rgb565_nonswapped, PSRAM), only the changed region is pushed each refresh,
 * and touch comes from M5.Display.getTouch() with a saved 3-point affine fix.
 */
#include <Arduino.h>
#include <stdio.h>
#include <string.h>
#include <math.h>
#include <time.h>
#include <Preferences.h>
#include <WiFi.h>
#include <M5Unified.h>
#include <lvgl.h>
#include <lgfx/v1/platforms/esp32p4/Panel_DSI.hpp>   /* DPI buffers + panel handle */
#include "esp_lcd_panel_ops.h"                        /* esp_lcd_panel_draw_bitmap */
#include "esp_cache.h"                                /* cache write-back to PSRAM */
#include "driver/ppa.h"                               /* hardware rotation engine */
#include "anastasia_ui.h"

/* ---------------------------------------------------------------------------
 * Orientation — landscape, battery in the RIGHT hand. M5GFX rotation 3 = 270.
 * ------------------------------------------------------------------------- */
static constexpr uint8_t ROTATION = 3;
static constexpr int32_t SCR_W = 1280;
static constexpr int32_t SCR_H = 720;

static M5Canvas    canvas(&M5.Display);
static Preferences prefs;

/* Affine touch correction: sx = ax*rx + bx*ry + cx ; sy = ay*rx + by*ry + cy. */
static float ax = 1, bx = 0, cx = 0;
static float ay = 0, by = 1, cy = 0;

static uint32_t tick_cb(void) { return millis(); }

/* --- Display flush: tear-free, non-blocking page-flip (triple-buffered) ---- *
 * The Tab5 panel is MIPI-DSI video mode: it scans one frame buffer out
 * continuously, so writing a full frame into the live buffer shows a wipe.
 * We allocate three DPI buffers (M5GFX 0.3.2) and page-flip: draw each refresh
 * into a buffer that isn't being scanned, then hand it to the panel.
 *
 * Why THREE buffers and no vsync wait: a two-buffer flip has to wait for the
 * panel's frame boundary before reusing the other buffer, and that wait runs on
 * the same thread that polls touch -- so every repaint briefly stalls input.
 * With three buffers the buffer we draw into next is always two flips behind the
 * one on screen, so we never wait: esp_lcd_panel_draw_bitmap just queues the
 * swap and returns, leaving the UI thread free to service touch.
 *
 * Cache: the DPI DMA reads PSRAM directly, bypassing the CPU cache, so drawn
 * pixels must be flushed with esp_cache_msync(C2M) before the swap, or the
 * buffer scans stale memory (blank screen).
 *
 * Keeping all buffers current with small copies: each buffer carries a pending
 * set of dirty rects (everything changed since it was last presented). A cycle's
 * dirty is added to every buffer's set; when a buffer is presented we replay its
 * set from the always-complete canvas and clear it. First paint of each buffer
 * is a full-screen push. Falls back to the single-buffer push if <2 buffers. */
static lgfx::Panel_DSI       *s_dsi     = nullptr;   /* set iff page-flip active */
static esp_lcd_panel_handle_t s_panel_h = nullptr;
static ppa_client_handle_t    s_ppa     = nullptr;  /* hardware rotate client */
static int s_ppa_dir  = 0;                 /* 1 = PPA 90 is CCW, 2 = CW */
static bool s_ppa_ok  = false;             /* PPA page-flip path is usable */
static int s_nbuf     = 0;
static int s_draw_idx = 1;                 /* back buffer (0 is visible at boot) */
static const size_t  FB_BYTES  = (size_t)SCR_W * SCR_H * 2;
static constexpr int PANEL_PW = 720, PANEL_PH = 1280;   /* native panel geometry */

/* TEMP diagnostic: peak present / flip time (us) over the last read window. */
static volatile uint32_t g_present_us_max = 0, g_flip_us_max = 0;

/* Rotate one LVGL-space region of the landscape canvas into the portrait DSI
 * frame buffer with the PPA (hardware), placing it at the rotated offset. The
 * CPU-drawn canvas rows are flushed to PSRAM first (PPA reads PSRAM directly).
 * Mirrors DECK//OS's ppa_rotate_region; offsets even-aligned for the PPA. */
static void ppa_rot(int32_t rx1, int32_t ry1, int32_t rx2, int32_t ry2, void *out_fb) {
    const int32_t W = SCR_W, H = SCR_H;          /* input (landscape) picture */
    int32_t x0 = rx1 < 0 ? 0 : (rx1 & ~1);
    int32_t y0 = ry1 < 0 ? 0 : (ry1 & ~1);
    int32_t x1 = (rx2 | 1) > W - 1 ? W - 1 : (rx2 | 1);
    int32_t y1 = (ry2 | 1) > H - 1 ? H - 1 : (ry2 | 1);
    int32_t w = x1 - x0 + 1, h = y1 - y0 + 1;

    uint8_t *in = (uint8_t *)canvas.getBuffer();
    esp_cache_msync(in + (size_t)y0 * W * 2, (size_t)h * W * 2,
                    ESP_CACHE_MSYNC_FLAG_DIR_C2M | ESP_CACHE_MSYNC_FLAG_UNALIGNED);

    ppa_srm_oper_config_t c = {};
    c.in.buffer         = in;
    c.in.pic_w          = (uint32_t)W;  c.in.pic_h = (uint32_t)H;
    c.in.block_w        = (uint32_t)w;  c.in.block_h = (uint32_t)h;
    c.in.block_offset_x = (uint32_t)x0; c.in.block_offset_y = (uint32_t)y0;
    c.in.srm_cm         = PPA_SRM_COLOR_MODE_RGB565;
    c.out.buffer        = out_fb;       c.out.buffer_size = FB_BYTES;
    c.out.pic_w         = (uint32_t)H;  c.out.pic_h = (uint32_t)W;   /* 720x1280 */
    /* CCW: (x,y)->(y, W-1-x) ; CW: (x,y)->(H-1-y, x) */
    c.out.block_offset_x = (uint32_t)(s_ppa_dir == 1 ? y0 : H - y0 - h);
    c.out.block_offset_y = (uint32_t)(s_ppa_dir == 1 ? W - x0 - w : x0);
    c.out.srm_cm        = PPA_SRM_COLOR_MODE_RGB565;
    c.rotation_angle    = PPA_SRM_ROTATION_ANGLE_90;
    c.scale_x = c.scale_y = 1.0f;
    c.mode              = PPA_TRANS_MODE_BLOCKING;
    ppa_do_scale_rotate_mirror(s_ppa, &c);
}

/* Probe which way the PPA turns a 90-degree rotation so ppa_rot places blocks
 * correctly (1 = counterclockwise, 2 = clockwise). Mirrors DECK//OS. */
static int ppa_probe_direction(void) {
    const size_t sz = 128;
    uint16_t *in  = (uint16_t *)heap_caps_aligned_calloc(128, 1, sz, MALLOC_CAP_SPIRAM);
    uint16_t *out = (uint16_t *)heap_caps_aligned_calloc(128, 1, sz, MALLOC_CAP_SPIRAM);
    int dir = 0;
    if (in && out) {
        for (int i = 0; i < 8; i++) in[i] = (uint16_t)(1 + i);   /* (x,y) = 1+x+4y */
        esp_cache_msync(in, sz, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
        ppa_srm_oper_config_t c = {};
        c.in.buffer = in;  c.in.pic_w = 4; c.in.pic_h = 2; c.in.block_w = 4; c.in.block_h = 2;
        c.in.srm_cm = PPA_SRM_COLOR_MODE_RGB565;
        c.out.buffer = out; c.out.buffer_size = sz; c.out.pic_w = 2; c.out.pic_h = 4;
        c.out.srm_cm = PPA_SRM_COLOR_MODE_RGB565;
        c.rotation_angle = PPA_SRM_ROTATION_ANGLE_90;
        c.scale_x = c.scale_y = 1.0f;
        c.mode = PPA_TRANS_MODE_BLOCKING;
        if (ppa_do_scale_rotate_mirror(s_ppa, &c) == ESP_OK) {
            esp_cache_msync(out, sz, ESP_CACHE_MSYNC_FLAG_DIR_M2C);
            /* CCW: out(0,0)=in(3,0)=4 ; CW: out(0,0)=in(0,1)=5 */
            dir = out[0] == 4 ? 1 : out[0] == 5 ? 2 : 0;
        }
    }
    heap_caps_free(in); heap_caps_free(out);
    return dir;
}

#define NBUF_MAX  3
#define MAX_DIRTY 12
typedef struct { int16_t x1, y1, x2, y2; } drect_t;
static drect_t s_cur[MAX_DIRTY]; static int s_cur_n = 0; static bool s_cur_full = false;
static drect_t s_pend[NBUF_MAX][MAX_DIRTY];
static int     s_pend_n[NBUF_MAX]    = { 0, 0, 0 };
static bool    s_pend_full[NBUF_MAX] = { true, true, true };   /* first paint = full */

static inline void pend_add(int b, const drect_t *r) {
    if (s_pend_full[b]) return;
    if (s_pend_n[b] < MAX_DIRTY) s_pend[b][s_pend_n[b]++] = *r;
    else s_pend_full[b] = true;
}

static void flush_cb(lv_display_t *disp, const lv_area_t *area, uint8_t *px_map) {
    (void)px_map;

    if (!s_ppa_ok) {                   /* single-buffer fallback (original path) */
        M5.Display.startWrite();
        M5.Display.setClipRect(area->x1, area->y1,
                               area->x2 - area->x1 + 1, area->y2 - area->y1 + 1);
        canvas.pushSprite(0, 0);
        M5.Display.clearClipRect();
        M5.Display.endWrite();
        lv_display_flush_ready(disp);
        return;
    }

    if (s_cur_n < MAX_DIRTY) {
        s_cur[s_cur_n].x1 = area->x1; s_cur[s_cur_n].y1 = area->y1;
        s_cur[s_cur_n].x2 = area->x2; s_cur[s_cur_n].y2 = area->y2;
        s_cur_n++;
    } else {
        s_cur_full = true;
    }

    if (lv_display_flush_is_last(disp)) {
        /* This cycle's dirty belongs to every buffer's catch-up set. */
        for (int b = 0; b < s_nbuf; b++) {
            if (s_cur_full) s_pend_full[b] = true;
            else for (int i = 0; i < s_cur_n; i++) pend_add(b, &s_cur[i]);
        }

        const uint32_t _t0 = micros();
        void *out = s_dsi->getBuffer(s_draw_idx);

        /* Hardware-rotate this buffer's accumulated dirty into the frame buffer. */
        if (s_pend_full[s_draw_idx]) {
            ppa_rot(0, 0, SCR_W - 1, SCR_H - 1, out);
        } else {
            for (int i = 0; i < s_pend_n[s_draw_idx]; i++) {
                drect_t *r = &s_pend[s_draw_idx][i];
                ppa_rot(r->x1, r->y1, r->x2, r->y2, out);
            }
        }

        /* Queue the swap WITHOUT waiting for vsync. */
        const uint32_t _t1 = micros();
        esp_lcd_panel_draw_bitmap(s_panel_h, 0, 0, PANEL_PW, PANEL_PH, out);
        const uint32_t _t2 = micros();
        if (_t2 - _t0 > g_present_us_max) g_present_us_max = _t2 - _t0;
        if (_t2 - _t1 > g_flip_us_max)    g_flip_us_max    = _t2 - _t1;

        s_pend_n[s_draw_idx] = 0; s_pend_full[s_draw_idx] = false;
        s_draw_idx = (s_draw_idx + 1) % s_nbuf;
        s_cur_n = 0; s_cur_full = false;
    }

    lv_display_flush_ready(disp);
}

/* --- Raw touch ----------------------------------------------------------- */
static bool read_raw(int32_t *x, int32_t *y) {
    lgfx::touch_point_t p;
    if (M5.Display.getTouch(&p, 1) > 0) { *x = p.x; *y = p.y; return true; }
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

static void setup_calibration(void) {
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

/* --- Host hooks for the UI: real time (RX8130CE RTC) + settings (NVS) ----- */
static int month_from_abbr(const char *s) {
    static const char *M = "JanFebMarAprMayJunJulAugSepOctNovDec";
    for (int i = 0; i < 12; i++) if (strncmp(s, M + i * 3, 3) == 0) return i + 1;
    return 1;
}
static int weekday_of(int y, int m, int d) {   /* Sakamoto's algorithm, 0=Sunday */
    static const int t[] = { 0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4 };
    if (m < 3) y -= 1;
    return (y + y/4 - y/100 + y/400 + t[m - 1] + d) % 7;
}

extern "C" bool anastasia_host_now(anastasia_datetime_t *out) {
    if (!M5.Rtc.isEnabled()) return false;
    auto dt = M5.Rtc.getDateTime();
    out->year   = dt.date.year;   out->month  = dt.date.month;   out->day    = dt.date.date;
    out->weekday = dt.date.weekDay;
    out->hour   = dt.time.hours;  out->minute = dt.time.minutes; out->second = dt.time.seconds;
    return true;
}
extern "C" void anastasia_host_set_time(const anastasia_datetime_t *t) {
    m5::rtc_datetime_t dt;
    dt.date.year    = t->year;
    dt.date.month   = t->month;
    dt.date.date    = t->day;
    dt.date.weekDay = weekday_of(t->year, t->month, t->day);
    dt.time.hours   = t->hour;
    dt.time.minutes = t->minute;
    dt.time.seconds = t->second;
    M5.Rtc.setDateTime(dt);
}
extern "C" void anastasia_host_load_settings(int *theme, int *analog, int *tz) {
    prefs.begin("anastasia", true);
    if (prefs.isKey("theme"))  *theme  = prefs.getInt("theme", *theme);
    if (prefs.isKey("analog")) *analog = prefs.getInt("analog", *analog);
    if (prefs.isKey("tz"))     *tz     = prefs.getInt("tz", *tz);
    prefs.end();
}
extern "C" void anastasia_host_save_settings(int theme, int analog, int tz) {
    prefs.begin("anastasia", false);
    prefs.putInt("theme", theme);
    prefs.putInt("analog", analog);
    prefs.putInt("tz", tz);
    prefs.end();
}

/* --- Device metrics for the dashboard app --------------------------------- */
/* The internal SoC temperature sensor read is the one slow call in sysinfo
 * (it was stalling the dashboard's 1 Hz refresh and the back-tap). It isn't on
 * the I2C bus, so we sample it in a tiny background task with no risk of bus
 * contention with touch/RTC, and the UI just reads the cached value. */
static volatile float g_temp_c = 0.0f;
static void temp_task(void *arg) {
    (void)arg;
    for (;;) {
        g_temp_c = temperatureRead();
        vTaskDelay(pdMS_TO_TICKS(2000));
    }
}

extern "C" void anastasia_host_sysinfo(anastasia_sysinfo_t *o) {
    if (!o) return;
    o->batt_pct     = M5.Power.getBatteryLevel();
    o->batt_volt    = M5.Power.getBatteryVoltage() / 1000.0f;
    o->batt_curr_ma = M5.Power.getBatteryCurrent();
    o->charging     = M5.Power.isCharging();
    o->temp_c       = g_temp_c;          /* sampled off-thread; never blocks UI */
    o->heap_free    = ESP.getFreeHeap();
    o->heap_total   = ESP.getHeapSize();
    o->psram_free   = ESP.getFreePsram();
    o->psram_total  = ESP.getPsramSize();
    o->flash_size   = ESP.getFlashChipSize();
    o->chip         = ESP.getChipModel();
    o->cpu_mhz      = getCpuFrequencyMhz();
    o->cores        = ESP.getChipCores();
    o->uptime_s     = (uint32_t)(millis() / 1000);
}

/* --- Wi-Fi / NTP --------------------------------------------------------- *
 * The connect + SNTP sync runs in a background task so it never blocks the UI.
 * The task touches only the network (SDIO/C6), never the RTC/I2C directly: it
 * hands the synced time to loop() via a flag, so all RTC access stays on one
 * thread. WiFi.begin() only *uses* the C6 link — it never reflashes it — so a
 * failure is a harmless timeout that falls back to the manual clock. */
static volatile int  g_wifi_status  = 0;   /* 0 idle 1 connecting 2 connected 3 synced 4 failed */
static volatile bool g_rtc_pending  = false;
static anastasia_datetime_t g_rtc_pending_dt;
static char g_wifi_detail[96] = "";

/* Scan results, filled by scan_task, read by the UI. */
static volatile int g_scan_state = 0;      /* 0 idle 1 scanning 2 done */
static volatile int g_scan_count = 0;
static char         g_scan_ssids[24][33];
static volatile bool g_wifi_busy = false;  /* only one radio op at a time */

/* Control Center state (persisted). */
static bool g_wifi_on  = false;   /* keep Wi-Fi connected (vs on-demand sync) */
static bool g_airplane = false;
static bool g_rotlock  = false;

/* Bring the C6 link up once; set the Tab5 SDIO2 pins defensively. */
static void wifi_radio_up(void) {
    WiFi.setPins(12, 13, 11, 10, 9, 8, 15);   /* clk,cmd,d0,d1,d2,d3,rst */
    WiFi.mode(WIFI_STA);
    vTaskDelay(pdMS_TO_TICKS(150));
}

static void scan_task(void *arg) {
    (void)arg;
    g_scan_state = 1; g_scan_count = 0;
    wifi_radio_up();
    String mac = WiFi.macAddress();
    int n = WiFi.scanNetworks();
    int c = 0;
    for (int i = 0; i < n && c < 24; i++) {
        String s = WiFi.SSID(i);
        if (s.length() == 0) continue;
        strncpy(g_scan_ssids[c], s.c_str(), 32); g_scan_ssids[c][32] = 0; c++;
    }
    g_scan_count = c;
    snprintf(g_wifi_detail, sizeof(g_wifi_detail), "MAC %s  found %d", mac.c_str(), n < 0 ? 0 : n);
    g_scan_state = 2;
    g_wifi_busy = false;
    vTaskDelete(NULL);
}

static void wifi_task(void *arg) {
    (void)arg;
    g_wifi_status = 1;

    if (g_airplane) { g_wifi_status = 0; g_wifi_busy = false; vTaskDelete(NULL); return; }

    char ssid[64] = {0}, pass[80] = {0};
    int  tz = -5;
    prefs.begin("anastasia", true);
    prefs.getString("wifi_ssid", ssid, sizeof(ssid));
    prefs.getString("wifi_pass", pass, sizeof(pass));
    tz = prefs.getInt("tz", -5);
    prefs.end();

    if (ssid[0] == 0) {
        snprintf(g_wifi_detail, sizeof(g_wifi_detail), "no network selected");
        g_wifi_status = 4; g_wifi_busy = false; vTaskDelete(NULL); return;
    }

    wifi_radio_up();
    String mac = WiFi.macAddress();

    WiFi.begin(ssid, pass);
    uint32_t t0 = millis();
    while (WiFi.status() != WL_CONNECTED && millis() - t0 < 15000) vTaskDelay(pdMS_TO_TICKS(200));

    if (WiFi.status() != WL_CONNECTED) {
        snprintf(g_wifi_detail, sizeof(g_wifi_detail), "MAC %s  assoc failed", mac.c_str());
        g_wifi_status = 4;
        WiFi.disconnect(true); WiFi.mode(WIFI_OFF);
        g_wifi_busy = false; vTaskDelete(NULL); return;
    }
    snprintf(g_wifi_detail, sizeof(g_wifi_detail), "IP %s", WiFi.localIP().toString().c_str());
    g_wifi_status = 2;

    configTime((long)tz * 3600, 0, "pool.ntp.org", "time.nist.gov");
    time_t now = 0; t0 = millis();
    while ((now = time(nullptr)) < 1700000000 && millis() - t0 < 12000) vTaskDelay(pdMS_TO_TICKS(200));

    if (now >= 1700000000) {
        struct tm lt; localtime_r(&now, &lt);
        g_rtc_pending_dt.year    = lt.tm_year + 1900;
        g_rtc_pending_dt.month   = lt.tm_mon + 1;
        g_rtc_pending_dt.day     = lt.tm_mday;
        g_rtc_pending_dt.weekday = lt.tm_wday;
        g_rtc_pending_dt.hour    = lt.tm_hour;
        g_rtc_pending_dt.minute  = lt.tm_min;
        g_rtc_pending_dt.second  = lt.tm_sec;
        g_rtc_pending = true;
        g_wifi_status = 3;
    }
    /* Keep the link up only if Wi-Fi is toggled on; otherwise it was an
     * on-demand time sync, so drop the radio to idle the C6. */
    if (!g_wifi_on) { WiFi.disconnect(true); WiFi.mode(WIFI_OFF); }
    g_wifi_busy = false;
    vTaskDelete(NULL);
}

extern "C" void anastasia_host_wifi_save(const char *ssid, const char *pass) {
    prefs.begin("anastasia", false);
    prefs.putString("wifi_ssid", ssid ? ssid : "");
    prefs.putString("wifi_pass", pass ? pass : "");
    prefs.end();
}
extern "C" void anastasia_host_wifi_get_ssid(char *buf, int buflen) {
    if (!buf || buflen <= 0) return;
    prefs.begin("anastasia", true);
    prefs.getString("wifi_ssid", buf, buflen);
    prefs.end();
}
extern "C" void anastasia_host_wifi_connect(void) {
    if (g_wifi_busy) return;
    g_wifi_busy = true;
    xTaskCreatePinnedToCore(wifi_task, "wifi", 12288, NULL, 1, NULL, 0);
}
extern "C" int anastasia_host_wifi_status(void) { return g_wifi_status; }
extern "C" void anastasia_host_wifi_scan(void) {
    if (g_wifi_busy) return;
    g_wifi_busy = true;
    xTaskCreatePinnedToCore(scan_task, "wscan", 8192, NULL, 1, NULL, 0);
}
extern "C" int anastasia_host_wifi_scan_state(void) { return g_scan_state; }
extern "C" int anastasia_host_wifi_scan_count(void) { return g_scan_count; }
extern "C" void anastasia_host_wifi_scan_get(int i, char *buf, int len) {
    if (len <= 0) return;
    if (i < 0 || i >= g_scan_count) { buf[0] = 0; return; }
    strncpy(buf, g_scan_ssids[i], len - 1); buf[len - 1] = 0;
}

/* --- Control Center: brightness + radio/flag toggles ---------------------- */
extern "C" void anastasia_host_set_brightness(int b) {
    if (b < 20) b = 20; if (b > 255) b = 255;
    M5.Display.setBrightness((uint8_t)b);
    prefs.begin("anastasia", false); prefs.putInt("bri", b); prefs.end();
}
extern "C" int anastasia_host_get_brightness(void) {
    prefs.begin("anastasia", true); int b = prefs.getInt("bri", 160); prefs.end();
    return b;
}
extern "C" bool anastasia_host_wifi_is_on(void) { return g_wifi_on; }
extern "C" void anastasia_host_wifi_set_on(bool on) {
    g_wifi_on = on;
    prefs.begin("anastasia", false); prefs.putBool("wifi_on", on); prefs.end();
    if (on && !g_airplane) {
        anastasia_host_wifi_connect();
    } else {
        WiFi.disconnect(true); WiFi.mode(WIFI_OFF); g_wifi_status = 0;
    }
}
extern "C" bool anastasia_host_airplane_get(void) { return g_airplane; }
extern "C" void anastasia_host_airplane_set(bool on) {
    g_airplane = on;
    prefs.begin("anastasia", false); prefs.putBool("airplane", on); prefs.end();
    if (on) {
        WiFi.disconnect(true); WiFi.mode(WIFI_OFF); g_wifi_status = 0;
    } else if (g_wifi_on) {
        anastasia_host_wifi_connect();
    }
}
extern "C" bool anastasia_host_rotlock_get(void) { return g_rotlock; }
extern "C" void anastasia_host_rotlock_set(bool on) {
    g_rotlock = on;
    prefs.begin("anastasia", false); prefs.putBool("rotlock", on); prefs.end();
}
extern "C" void anastasia_host_frame_stats(uint32_t *present_us, uint32_t *flip_us) {
    if (present_us) *present_us = g_present_us_max;
    if (flip_us)    *flip_us    = g_flip_us_max;
    g_present_us_max = 0; g_flip_us_max = 0;   /* peak over the last read window */
}
extern "C" void anastasia_host_wifi_detail(char *buf, int len) {
    if (!buf || len <= 0) return;
    strncpy(buf, g_wifi_detail, len - 1);
    buf[len - 1] = 0;
}

/* Seed the RTC from the build time if it's never been set, so the clock ticks
 * from something plausible until the user sets it (Settings -> Set time). */
static void seed_rtc_if_unset(void) {
    if (!M5.Rtc.isEnabled()) return;
    auto now = M5.Rtc.getDateTime();
    if (now.date.year >= 2024 && now.date.year <= 2099) return;
    char mon[4] = {0}; int d = 1, y = 2026, h = 0, mi = 0, s = 0;
    sscanf(__DATE__, "%3s %d %d", mon, &d, &y);
    sscanf(__TIME__, "%d:%d:%d", &h, &mi, &s);
    anastasia_datetime_t b;
    b.year = y; b.month = month_from_abbr(mon); b.day = d;
    b.weekday = 0; b.hour = h; b.minute = mi; b.second = s;
    anastasia_host_set_time(&b);
}

void setup(void) {
    auto cfg = M5.config();
    /* Ask the DSI panel for three frame buffers BEFORE init so we can page-flip
     * without waiting for vsync (tear-free + responsive). Only changes buffer
     * allocation -- M5.begin still brings up power/charger, the C6 link, touch
     * and RTC exactly as before. */
    M5.Display.setBufferCount(2);
    M5.begin(cfg);              /* panel + touch + power (charger on) + RTC/IMU */
    M5.Display.setRotation(ROTATION);

    /* Enable page-flip only if the panel gave us >=2 buffers. The driver zeroes
     * them and the first present of each pushes the whole screen, so no manual
     * clear is needed. If fewer, flush_cb uses the single-buffer fallback. */
    {
        auto *p = (lgfx::Panel_DSI *)M5.Display.getPanel();
        if (p && p->getBufferCount() >= 2) {
            s_dsi     = p;
            s_panel_h = p->getPanelHandle();
            s_nbuf    = (int)p->getBufferCount();
            if (s_nbuf > NBUF_MAX) s_nbuf = NBUF_MAX;

            /* Register the PPA (hardware rotate) client and learn its direction.
             * The whole page-flip path is enabled only if every piece is ready;
             * otherwise flush_cb uses the single-buffer CPU fallback. */
            ppa_client_config_t pc = {};
            pc.oper_type = PPA_OPERATION_SRM;
            if (s_panel_h && ppa_register_client(&pc, &s_ppa) == ESP_OK) {
                s_ppa_dir = ppa_probe_direction();
                s_ppa_ok  = (s_ppa_dir != 0);
            }
        }
    }
    prefs.begin("anastasia", true);
    M5.Display.setBrightness((uint8_t)prefs.getInt("bri", 160));
    g_wifi_on  = prefs.getBool("wifi_on", false);
    g_airplane = prefs.getBool("airplane", false);
    g_rotlock  = prefs.getBool("rotlock", false);
    prefs.end();
    seed_rtc_if_unset();
    g_temp_c = temperatureRead();   /* install + seed the sensor on the main
                                       thread, then sample it off-thread */
    xTaskCreatePinnedToCore(temp_task, "temp", 4096, NULL, 1, NULL, 0);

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
    lv_timer_set_period(lv_indev_get_read_timer(indev), 12);

    anastasia_build_ui();

    /* Auto-sync time on boot if Wi-Fi credentials are saved (unless airplane). */
    char ssid[64] = {0};
    anastasia_host_wifi_get_ssid(ssid, sizeof(ssid));
    if (!g_airplane && ssid[0]) anastasia_host_wifi_connect();
}

void loop(void) {
    /* Apply a time synced by the Wi-Fi task on this (single) RTC-owning thread. */
    if (g_rtc_pending) { g_rtc_pending = false; anastasia_host_set_time(&g_rtc_pending_dt); }
    lv_timer_handler();
    delay(4);
}
