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
#include <sys/time.h>
#include <Preferences.h>
#include <WiFi.h>
#include <LittleFS.h>
#include <SPI.h>
#include <SD.h>
#include <esp_sntp.h>
#include <M5Unified.h>
#include <lvgl.h>
#include <lgfx/v1/platforms/esp32p4/Panel_DSI.hpp>   /* DPI buffers + panel handle */
#include "esp_lcd_panel_ops.h"                        /* esp_lcd_panel_draw_bitmap */
#include "esp_cache.h"                                /* cache write-back to PSRAM */
#include "driver/ppa.h"                               /* hardware rotation engine */
#include "anastasia_ui.h"
#include "music.h"
#include "files.h"
#include "photos.h"
#include "crash.h"
#include "record.h"
#include "video_slot.h"

/* ---------------------------------------------------------------------------
 * Orientation — landscape, battery in the RIGHT hand. M5GFX rotation 3 = 270.
 * ------------------------------------------------------------------------- */
static constexpr uint8_t ROTATION = 3;       /* at boot; anastasia_host_display_rotate changes it */
static int  s_rot = ROTATION;
static lv_display_t *s_disp = nullptr;
static constexpr int32_t SCR_W = 1280;
static constexpr int32_t SCR_H = 720;

static M5Canvas    canvas(&M5.Display);
static Preferences prefs;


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

/* Turn one LVGL-space region of the canvas onto the panel (native portrait,
 * 720x1280) with the PPA hardware. The CPU-drawn canvas rows are flushed to
 * PSRAM first, because the PPA reads PSRAM directly. Each case must match
 * M5GFX's touch mapping for the same rotation (Panel_Device::convertRawXY). */
static void ppa_rot(int32_t rx1, int32_t ry1, int32_t rx2, int32_t ry2, void *out_fb) {
    const int32_t W = s_rot & 1 ? 1280 : 720, H = s_rot & 1 ? 720 : 1280;      /* the picture LVGL drew */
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
    c.out.pic_w         = PANEL_PW;     c.out.pic_h = PANEL_PH;
    int32_t ox, oy, ccw;
    switch (s_rot) {
        case 0:  ox = x0;         oy = y0;         ccw = 0;   break;   /* (x,y) -> (x, y)         */
        case 1:  ox = H - y0 - h; oy = x0;         ccw = 270; break;   /* (x,y) -> (H-1-y, x)     */
        case 2:  ox = W - x0 - w; oy = H - y0 - h; ccw = 180; break;   /* (x,y) -> (W-1-x, H-1-y) */
        default: ox = y0;         oy = W - x0 - w; ccw = 90;  break;   /* (x,y) -> (y, W-1-x)     */
    }
    c.out.block_offset_x = (uint32_t)ox;
    c.out.block_offset_y = (uint32_t)oy;
    c.out.srm_cm        = PPA_SRM_COLOR_MODE_RGB565;
    if (s_ppa_dir == 2 && (ccw & 90)) ccw = 360 - ccw;                 /* a PPA that turns clockwise */
    c.rotation_angle    = ccw == 0 ? PPA_SRM_ROTATION_ANGLE_0 : ccw == 90 ? PPA_SRM_ROTATION_ANGLE_90
                        : ccw == 180 ? PPA_SRM_ROTATION_ANGLE_180 : PPA_SRM_ROTATION_ANGLE_270;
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

static inline bool covers(const drect_t *a, const drect_t *b) {
    return a->x1 <= b->x1 && a->y1 <= b->y1 && a->x2 >= b->x2 && a->y2 >= b->y2;
}
/* Skip areas already covered: redrawing one region every frame (dragging a
 * graph) otherwise queued it twice per buffer and rotated it twice. */
static inline void pend_add(int b, const drect_t *r) {
    if (s_pend_full[b]) return;
    int n = 0;
    for (int i = 0; i < s_pend_n[b]; i++) {
        if (covers(&s_pend[b][i], r)) return;
        if (!covers(r, &s_pend[b][i])) s_pend[b][n++] = s_pend[b][i];
    }
    s_pend_n[b] = n;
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

        void *out = s_dsi->getBuffer(s_draw_idx);

        /* Hardware-rotate this buffer's accumulated dirty into the frame buffer. */
        if (s_pend_full[s_draw_idx]) {
            ppa_rot(0, 0, lv_display_get_horizontal_resolution(disp) - 1, lv_display_get_vertical_resolution(disp) - 1, out);
        } else {
            for (int i = 0; i < s_pend_n[s_draw_idx]; i++) {
                drect_t *r = &s_pend[s_draw_idx][i];
                ppa_rot(r->x1, r->y1, r->x2, r->y2, out);
            }
        }

        /* Queue the swap WITHOUT waiting for vsync (flip is ~free). */
        esp_lcd_panel_draw_bitmap(s_panel_h, 0, 0, PANEL_PW, PANEL_PH, out);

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


/* --- Touch read for LVGL ------------------------------------------------- */
static void touch_cb(lv_indev_t *indev, lv_indev_data_t *data) {
    (void)indev;
    int32_t rx, ry;
    if (read_raw(&rx, &ry)) {
        /* M5Unified returns rotated display coordinates directly; no affine
         * calibration needed (confirmed accurate on device). */
        const int32_t w = lv_display_get_horizontal_resolution(s_disp), h = lv_display_get_vertical_resolution(s_disp);
        if (rx < 0) rx = 0; else if (rx > w - 1) rx = w - 1;
        if (ry < 0) ry = 0; else if (ry > h - 1) ry = h - 1;
        data->point.x = rx;
        data->point.y = ry;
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

static bool g_daily_sync = false;
extern "C" bool anastasia_host_now(anastasia_datetime_t *out) {
    if (!M5.Rtc.isEnabled()) return false;
    auto dt = M5.Rtc.getDateTime();
    out->year   = dt.date.year;   out->month  = dt.date.month;   out->day    = dt.date.date;
    out->weekday = dt.date.weekDay;
    out->hour   = dt.time.hours;  out->minute = dt.time.minutes; out->second = dt.time.seconds;
    /* Once a day at 3:10 AM, re-sync: corrects drift and daylight-saving changes. */
    static int synced_day = 0;
    if (out->hour == 3 && out->minute == 10 && out->day != synced_day) { synced_day = out->day; g_daily_sync = true; }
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

/* --- Orientation ---------------------------------------------------------- */
extern "C" bool anastasia_host_display_rotate(int r) {
    if (!s_ppa_ok || !s_disp || r < 0 || r > 3) return false;   /* CPU fallback stays landscape */
    if (r == s_rot) return true;
    s_rot = r;
    M5.Display.setRotation(r);                                  /* touch coordinates follow */
    const int32_t w = r & 1 ? SCR_W : SCR_H, h = r & 1 ? SCR_H : SCR_W;
    lv_display_set_resolution(s_disp, w, h);
    /* Same canvas memory, new row length. */
    lv_display_set_buffers(s_disp, canvas.getBuffer(), NULL, (uint32_t)FB_BYTES, LV_DISPLAY_RENDER_MODE_DIRECT);
    lv_obj_invalidate(lv_display_get_screen_active(s_disp));
    s_cur_n = 0; s_cur_full = false;
    for (int b = 0; b < NBUF_MAX; b++) { s_pend_n[b] = 0; s_pend_full[b] = true; }
    return true;
}
/* BMI270 as mounted in the Tab5, measured at rest: +X reads 1 g with the dock
 * edge down, +Y with the USB-C edge down (hardparking/tab5-cyberdeck, hardware
 * calibration); cross-checked against the panel and touch geometry. */
extern "C" int anastasia_host_tilt(void) {
    static float fx = 0, fy = 0; static bool primed = false;
    float x = 0, y = 0, z = 0;
    if (!M5.Imu.isEnabled() || !M5.Imu.getAccel(&x, &y, &z)) return -1;
    if (fabsf(x) > 4 || fabsf(y) > 4) return -1;
    if (!primed) { fx = x; fy = y; primed = true; }
    fx += 0.5f * (x - fx); fy += 0.5f * (y - fy);              /* shrug off bumps */
    const float ax = fabsf(fx), ay = fabsf(fy);
    if (ax >= 0.5f && ax >= ay + 0.2f) return fx > 0 ? 3 : 1;
    if (ay >= 0.5f && ay >= ax + 0.2f) return fy > 0 ? 0 : 2;
    return -1;                                                  /* flat or diagonal: leave it */
}
extern "C" int anastasia_host_rotation_load(void) {
    prefs.begin("anastasia", true); int r = prefs.getInt("rot", ROTATION); prefs.end();
    return r;
}
extern "C" void anastasia_host_rotation_save(int r) {
    prefs.begin("anastasia", false); prefs.putInt("rot", r); prefs.end();
}

/* --- Sound ---------------------------------------------------------------- *
 * M5Unified's speaker driver: I2S on GPIO 26/27/29/30 plus one bit (SPK_EN) on
 * the first I/O expander. Charging and the C6's power sit on the second one and
 * are never written here. Everything runs on the loop thread, like all other
 * I2C. The amplifier is powered only while something plays. */
static bool     g_sound_on = true;
static int      g_volume   = 70;      /* 0..100 */
static int      g_tone     = 0;
static volatile bool g_amp_on = false;
static uint32_t g_amp_idle = 0;
enum { CH_ALERT = 0, CH_MUSIC = 1 };      /* speaker channels; they mix */
static volatile bool g_headphones = false, g_music_wants = false;
static bool     g_lent     = false;      /* microphones in use: no speaker */
static bool     g_spk_en   = true, g_alarm = false;
static SemaphoreHandle_t g_spk_lock = nullptr;

static void apply_volume(void) {
    /* The driver squares this, which already gives a natural-feeling taper. */
    M5.Speaker.setVolume(g_volume ? (uint8_t)(25 + g_volume * 230 / 100) : 0);
}
extern "C" void anastasia_host_sound_stop(void) {
    if (!g_amp_on) return;
    M5.Speaker.stop(CH_ALERT);
    /* stop() is a request: wait until the player has let go of the buffer. */
    for (int i = 0; i < 50 && M5.Speaker.isPlaying(CH_ALERT); i++) delay(1);
}
/* Headphones: silence the speaker, except for alarms. SPK_EN is bit 1 and the
 * jack's detect line bit 7 (high = plugged) of the first I/O expander. */
static void route_audio(bool now) {
    static uint32_t last = 0;
    if (!now && millis() - last < 300) return;
    last = millis();
    auto &io = M5.getIOExpander(0);
    g_headphones = io.digitalRead(7);
    const bool spk = !g_headphones || (g_alarm && M5.Speaker.isPlaying(CH_ALERT));
    if (spk != g_spk_en) { io.digitalWrite(1, spk); g_spk_en = spk; }
}
/* Loop thread only: switching the codec on and off uses the shared I2C bus. */
static bool amp_start(void) {
    if (g_amp_on) return true;
    if (g_lent) return false;
    if (!M5.Speaker.begin()) return false;
    g_spk_en = true; g_amp_idle = millis(); apply_volume();
    route_audio(true);                      /* headphones in: speaker off before the first note */
    g_amp_on = true;
    return true;
}
extern "C" void anastasia_host_sound_play(const int16_t *pcm, size_t n, bool loop, bool alarm) {
    if (!g_sound_on || !g_volume || !pcm || !n) return;
    if (g_lent && alarm) rec_yield_port();  /* an alarm ends a recording; other sounds wait */
    if (!amp_start()) return;
    g_amp_idle = millis();
    apply_volume();
    g_alarm = alarm;
    if (alarm && !g_spk_en) { M5.getIOExpander(0).digitalWrite(1, true); g_spk_en = true; }
    M5.Speaker.playRaw(pcm, n, 24000, false, loop ? 0 : 1, CH_ALERT, true);
}
/* Power the amplifier down shortly after the last sound. */
bool sound_lend_port(void) {
    if (g_lent || xSemaphoreTake(g_spk_lock, pdMS_TO_TICKS(400)) != pdTRUE) return false;      /* music waits for it meanwhile */
    if (g_amp_on) { g_amp_on = false; M5.Speaker.stop(); M5.Speaker.end(); }
    return g_lent = true;
}
void sound_return_port(void) { if (g_lent) { g_lent = false; xSemaphoreGive(g_spk_lock); } }
static void sound_idle(void) {
    if (g_music_wants) { g_music_wants = false; amp_start(); }
    if (!g_amp_on) return;
    route_audio(false);
    if (M5.Speaker.isPlaying()) { g_amp_idle = millis(); return; }
    /* Never while the music thread is handing over a buffer. */
    if (millis() - g_amp_idle > 1500 && xSemaphoreTake(g_spk_lock, 0) == pdTRUE) {
        g_amp_on = false;
        M5.Speaker.end();
        xSemaphoreGive(g_spk_lock);
    }
}

/* --- Music ---------------------------------------------------------------- *
 * One worker thread does all microSD reading and MP3 decoding, then queues the
 * sound on its own speaker channel. It never touches I2C.
 *
 * The card runs in SPI mode, M5's documented setup for the Tab5. That keeps it
 * off the SDMMC controller, which the C6 Wi-Fi link uses. 10 MHz is plenty
 * (MP3s need under 50 KB/s) and was the reliable speed in m5tab-macintosh. */
extern "C" const char *anastasia_host_card_mount(void) {
    /* Music and Files share the card from their own threads. */
    static SemaphoreHandle_t lock = xSemaphoreCreateMutex();
    static bool up = false; static uint8_t sector[512];
    struct Hold { Hold() { xSemaphoreTake(lock, portMAX_DELAY); } ~Hold() { xSemaphoreGive(lock); } } hold;
    /* Still there? A pulled card loses power, so it stops answering even if it
     * was pushed straight back in. Only then is it mounted again. */
    if (up && SD.readRAW(sector, 0)) return "/sd";
    if (up) SD.end();
    up = false;
    SPI.begin(43, 39, 44, 42);              /* SCK, MISO, MOSI, CS */
    for (int i = 0; i < 3 && !up; i++) {
        if (i) vTaskDelay(pdMS_TO_TICKS(150));
        up = SD.begin(42, SPI, 10000000, "/sd", 5, false);      /* false: never format */
    }
    return up ? "/sd" : NULL;
}
extern "C" bool anastasia_host_card_space(uint64_t *total, uint64_t *freeb) {
    *total = SD.totalBytes();
    const uint64_t used = SD.usedBytes();
    *freeb = *total > used ? *total - used : 0;
    return *total > 0;
}
static void photos_task(void *arg) {
    (void)arg;
    for (;;) if (!photos_step()) vTaskDelay(pdMS_TO_TICKS(20));
}
static void files_task(void *arg) {
    (void)arg;
    for (;;) if (!files_step()) vTaskDelay(pdMS_TO_TICKS(20));
}
extern "C" void anastasia_host_worker_yield(void) { vTaskDelay(1); }
extern "C" void anastasia_host_audio_flush(void) {
    if (!g_amp_on) return;
    M5.Speaker.stop(CH_MUSIC);
    for (int i = 0; i < 50 && M5.Speaker.isPlaying(CH_MUSIC); i++) vTaskDelay(pdMS_TO_TICKS(1));
}
extern "C" bool anastasia_host_image_fit(const uint8_t *data, size_t len, int w, int h, uint16_t *out) {
    M5Canvas c;
    c.setPsram(true);
    c.setColorDepth(lgfx::rgb565_nonswapped);
    if (!c.createSprite(w, h)) return false;
    c.fillScreen(0);
    /* Scale 0 = fit inside w x h. */
    const bool ok = data[0] == 0x89 ? c.drawPng(data, len, 0, 0, w, h, 0, 0, 0.0f, 0.0f, middle_center)
                                    : c.drawJpg(data, len, 0, 0, w, h, 0, 0, 0.0f, 0.0f, middle_center);
    if (ok) memcpy(out, c.getBuffer(), (size_t)w * h * 2);
    return ok;
}
static void music_task(void *arg) {
    (void)arg;
    /* The speaker queue holds two buffers while a third is being filled. */
    static constexpr int NB = 4;
    int16_t *pcm[NB];
    for (auto &p : pcm) if (!(p = (int16_t *)ps_malloc(MUSIC_PCM * sizeof(int16_t)))) { vTaskDelete(NULL); return; }
    for (int b = 0;;) {
        int rate = 44100, n = music_step(pcm[b], &rate);
        if (!n) { vTaskDelay(pdMS_TO_TICKS(15)); continue; }
        if (!g_headphones)                  /* one speaker: play both sides through it */
            for (int i = 0; i < n; i++) pcm[b][2 * i] = pcm[b][2 * i + 1] = (int16_t)((pcm[b][2 * i] + pcm[b][2 * i + 1]) / 2);
        for (;;) {
            xSemaphoreTake(g_spk_lock, portMAX_DELAY);
            if (g_amp_on) break;
            xSemaphoreGive(g_spk_lock);
            g_music_wants = true;           /* the loop thread switches the speaker on */
            vTaskDelay(pdMS_TO_TICKS(5));
        }
        M5.Speaker.playRaw(pcm[b], (size_t)n * 2, (uint32_t)rate, true, 1, CH_MUSIC, false);   /* waits while the queue is full */
        xSemaphoreGive(g_spk_lock);
        b = (b + 1) % NB;
    }
}
extern "C" bool anastasia_host_sound_get(void) { return g_sound_on; }
extern "C" void anastasia_host_sound_set(bool on) {
    g_sound_on = on;
    if (!on) anastasia_host_sound_stop();
    prefs.begin("anastasia", false); prefs.putBool("sound", on); prefs.end();
}
extern "C" int  anastasia_host_volume_get(void) { return g_volume; }
extern "C" void anastasia_host_volume_set(int v, bool save) {
    g_volume = v < 0 ? 0 : v > 100 ? 100 : v;
    apply_volume();
    if (save) { prefs.begin("anastasia", false); prefs.putInt("volume", g_volume); prefs.end(); }
}
extern "C" int  anastasia_host_alarm_tone_get(void) { return g_tone; }
extern "C" void anastasia_host_alarm_tone_set(int t) {
    g_tone = t;
    prefs.begin("anastasia", false); prefs.putInt("tone", t); prefs.end();
}

/* --- Saved files: LittleFS on the 8 MB "storage" partition, which the web
 * flasher never writes. Written to a temporary name and then renamed, so losing
 * power mid-save leaves the previous version intact. */
static bool g_fs = false;
extern "C" void *anastasia_host_store_read(const char *name, size_t *len) {
    *len = 0;
    if (!g_fs) return NULL;
    File f = LittleFS.open(String("/") + name, "r");
    if (!f) return NULL;
    size_t n = f.size();
    void *b = ps_malloc(n + 1);
    if (b) *len = f.read((uint8_t *)b, n);
    f.close();
    return b;
}
extern "C" bool anastasia_host_store_write(const char *name, const void *data, size_t len) {
    if (!g_fs) return false;
    String path = String("/") + name, tmp = path + ".new";
    File f = LittleFS.open(tmp, "w");
    if (!f) return false;
    bool ok = f.write((const uint8_t *)data, len) == len;
    f.close();
    return ok && LittleFS.rename(tmp, path);
}

extern "C" void *anastasia_host_alloc(size_t bytes) { return ps_malloc(bytes); }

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

/* Zone rules, not a fixed offset: alarms must stay right across daylight saving. */
static const char *tz_rule(int tz) {
    static const char *TZS[] = { "PST8PDT,M3.2.0,M11.1.0", "MST7MDT,M3.2.0,M11.1.0", "CST6CDT,M3.2.0,M11.1.0",
                                 "EST5EDT,M3.2.0,M11.1.0", "AST4ADT,M3.2.0,M11.1.0" };
    return TZS[tz < -8 || tz > -4 ? 3 : tz + 8];
}
/* Start the system clock from the RTC, so files saved before Wi-Fi comes up get the right date. */
static void system_clock_from_rtc(void) {
    prefs.begin("anastasia", true); const int tz = prefs.getInt("tz", -5); prefs.end();
    setenv("TZ", tz_rule(tz), 1); tzset();
    anastasia_datetime_t d;
    if (!anastasia_host_now(&d) || d.year < 2024 || d.year > 2099) return;
    struct tm t = {};
    t.tm_year = d.year - 1900; t.tm_mon = d.month - 1; t.tm_mday = d.day;
    t.tm_hour = d.hour; t.tm_min = d.minute; t.tm_sec = d.second; t.tm_isdst = -1;
    const timeval tv = { mktime(&t), 0 };
    settimeofday(&tv, NULL);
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

    sntp_set_sync_status(SNTP_SYNC_STATUS_RESET);
    configTzTime(tz_rule(tz), "pool.ntp.org", "time.nist.gov");
    /* Wait for a fresh answer; on a re-sync the system clock is already plausible. */
    bool synced = false; t0 = millis();
    while (!(synced = sntp_get_sync_status() == SNTP_SYNC_STATUS_COMPLETED) && millis() - t0 < 12000)
        vTaskDelay(pdMS_TO_TICKS(200));
    time_t now = time(nullptr);

    if (synced && now >= 1700000000) {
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
    crash_begin();
    video_slot_begin();         /* before storage, the card and Wi-Fi take theirs */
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
    g_sound_on = prefs.getBool("sound", true);
    g_volume   = prefs.getInt("volume", 70);
    g_tone     = prefs.getInt("tone", 0);
    prefs.end();
    seed_rtc_if_unset();
    system_clock_from_rtc();
    g_temp_c = temperatureRead();   /* install + seed the sensor on the main
                                       thread, then sample it off-thread */
    xTaskCreatePinnedToCore(temp_task, "temp", 4096, NULL, 1, NULL, 0);

    canvas.setPsram(true);
    canvas.setColorDepth(lgfx::rgb565_nonswapped);
    canvas.createSprite(SCR_W, SCR_H);

    /* Touch uses M5Unified's raw rotated coordinates directly (no affine
     * calibration — confirmed accurate on device). */

    /* Stereo at the rate nearly all music uses, so it needs no resampling. */
    {
        auto sc = M5.Speaker.config();
        sc.sample_rate = 44100; sc.stereo = true;
        M5.Speaker.config(sc);
    }
    g_spk_lock = xSemaphoreCreateMutex();
    xTaskCreatePinnedToCore(photos_task, "photos", 24 * 1024, NULL, 1, NULL, 0);
    xTaskCreatePinnedToCore(files_task, "files", 24 * 1024, NULL, 1, NULL, 0);   /* below music, so copies never make it skip */
    xTaskCreatePinnedToCore(music_task, "music", 40 * 1024, NULL, 3, NULL, 0);

    lv_init();
    lv_tick_set_cb(tick_cb);

    lv_display_t *disp = s_disp = lv_display_create(SCR_W, SCR_H);
    lv_display_set_flush_cb(disp, flush_cb);
    lv_display_set_buffers(disp, canvas.getBuffer(), NULL,
                           (uint32_t)SCR_W * SCR_H * 2, LV_DISPLAY_RENDER_MODE_DIRECT);

    lv_indev_t *indev = lv_indev_create();
    lv_indev_set_type(indev, LV_INDEV_TYPE_POINTER);
    lv_indev_set_read_cb(indev, touch_cb);
    lv_timer_set_period(lv_indev_get_read_timer(indev), 12);

    /* Formats the partition the first time only. */
    g_fs = LittleFS.begin(true, "/littlefs", 5, "storage");
    anastasia_build_ui();

    /* Auto-sync time on boot if Wi-Fi credentials are saved (unless airplane). */
    char ssid[64] = {0};
    anastasia_host_wifi_get_ssid(ssid, sizeof(ssid));
    if (!g_airplane && ssid[0]) anastasia_host_wifi_connect();
}

/* LVGL, graph drawing and the calculator's recursive parser share this stack;
 * the 8 KB default is tight for deeply nested expressions. */
SET_LOOP_TASK_STACK_SIZE(16 * 1024);

void loop(void) {
    /* Apply a time synced by the Wi-Fi task on this (single) RTC-owning thread. */
    if (g_rtc_pending) { g_rtc_pending = false; anastasia_host_set_time(&g_rtc_pending_dt); }
    if (g_daily_sync) {
        g_daily_sync = false;
        char ssid[64] = {0};
        anastasia_host_wifi_get_ssid(ssid, sizeof(ssid));
        if (!g_airplane && ssid[0]) anastasia_host_wifi_connect();
    }
    lv_timer_handler();
    sound_idle();
    rec_loop();
    delay(4);
}
