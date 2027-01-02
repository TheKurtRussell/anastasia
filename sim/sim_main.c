/*
 * Desktop LVGL simulator for Anastasia's UI.
 * Renders anastasia_build_ui() to a 1280x720 framebuffer and writes a PPM,
 * so the interface can be previewed without flashing the Tab5.
 *
 * Optional arg: screen to show — "home" (default), "clock", "settings".
 */
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include "lvgl.h"
#include "anastasia_ui.h"
#include "organizer.h"
#include "music.h"
#include "files.h"
#include "photos.h"

static int W = 1280, H = 720;          /* swapped by rotation */
static uint16_t fb[1280 * 720];
static lv_display_t *g_disp; static int sim_tilt = -1, sim_rot_now = 3, sim_rot_saved = 3;
bool anastasia_host_display_rotate(int r)
{
    sim_rot_now = r; W = r & 1 ? 1280 : 720; H = r & 1 ? 720 : 1280;
    lv_display_set_resolution(g_disp, W, H);
    lv_display_set_buffers(g_disp, fb, NULL, sizeof(fb), LV_DISPLAY_RENDER_MODE_DIRECT);
    lv_obj_invalidate(lv_screen_active());
    return true;
}
int anastasia_host_tilt(void) { return sim_tilt; }
int anastasia_host_rotation_load(void) { return sim_rot_saved; }
void anastasia_host_rotation_save(int r) { sim_rot_saved = r; }

/* Host hooks are firmware-only; the simulator stubs them (UI falls back to its
 * demo clock, and settings aren't persisted between runs). */
static long sim_t = -1;            /* "run" mode: settable clock, seconds since 1970 */
static uint32_t g_ms;
bool anastasia_host_now(anastasia_datetime_t *o)
{
    if (sim_t < 0) return false;
    long t = sim_t + g_ms / 1000; int y, m, d;
    org_civil((int)(t / 86400), &y, &m, &d);
    o->year = y; o->month = m; o->day = d; o->weekday = org_weekday((int)(t / 86400));
    o->hour = t % 86400 / 3600; o->minute = t / 60 % 60; o->second = t % 60;
    return true;
}
static bool sim_snd = true; static int sim_vol = 70, sim_tone, sim_playing;   /* 0 silent 1 once 2 looping */
void anastasia_host_sound_play(const int16_t *p, size_t n, bool loop, bool alarm) { (void)alarm; (void)p; (void)n; sim_playing = sim_snd && sim_vol ? 1 + loop : 0; }
void anastasia_host_sound_stop(void) { sim_playing = 0; }
bool anastasia_host_sound_get(void) { return sim_snd; }
void anastasia_host_sound_set(bool on) { sim_snd = on; if (!on) sim_playing = 0; }
int  anastasia_host_volume_get(void) { return sim_vol; }
void anastasia_host_volume_set(int v, bool save) { (void)save; sim_vol = v; }
int  anastasia_host_alarm_tone_get(void) { return sim_tone; }
void anastasia_host_alarm_tone_set(int t) { sim_tone = t; }
/* Saved files live in $SIM_STORE, so a second run acts like a reboot. */
static FILE *store(const char *n, const char *mode)
{
    const char *d = getenv("SIM_STORE"); char p[256]; if (!d) return NULL;
    snprintf(p, sizeof(p), "%s/%s", d, n); return fopen(p, mode);
}
void *anastasia_host_store_read(const char *n, size_t *len)
{
    FILE *f = store(n, "rb"); *len = 0; if (!f) return NULL;
    fseek(f, 0, SEEK_END); *len = (size_t)ftell(f); rewind(f);
    void *b = malloc(*len + 1); if (fread(b, 1, *len, f) != *len) *len = 0; fclose(f); return b;
}
bool anastasia_host_store_write(const char *n, const void *d, size_t len)
{
    FILE *f = store(n, "wb"); if (!f) return false; fwrite(d, 1, len, f); fclose(f); return true;
}
void anastasia_host_set_time(const anastasia_datetime_t *t) { (void)t; }
void anastasia_host_load_settings(int *a, int *b, int *c) { (void)a; (void)b; (void)c; }
void anastasia_host_save_settings(int a, int b, int c) { (void)a; (void)b; (void)c; }
void anastasia_host_wifi_save(const char *s, const char *p) { (void)s; (void)p; }
void anastasia_host_wifi_get_ssid(char *b, int n) { if (n > 0) b[0] = 0; }
void anastasia_host_wifi_connect(void) {}
int anastasia_host_wifi_status(void) { return 0; }
void anastasia_host_wifi_detail(char *b, int n) { if (n > 0) b[0] = 0; }
static int sim_scan = 0;
void anastasia_host_wifi_scan(void) { sim_scan = 2; }
int anastasia_host_wifi_scan_state(void) { return sim_scan; }
int anastasia_host_wifi_scan_count(void) { return sim_scan == 2 ? 3 : 0; }
void anastasia_host_wifi_scan_get(int i, char *b, int n) {
    const char *s[] = { "HomeNetwork", "Neighbor_2G", "CoffeeShop" };
    if (i >= 0 && i < 3 && n > 0) { strncpy(b, s[i], n - 1); b[n - 1] = 0; }
    else if (n > 0) b[0] = 0;
}
void anastasia_host_sysinfo(anastasia_sysinfo_t *o) {
    o->batt_pct = 72; o->batt_volt = 4.01f; o->batt_curr_ma = 120; o->charging = true;
    o->temp_c = 41.2f;
    o->heap_free = 430u * 1024; o->heap_total = 512u * 1024;
    o->psram_free = 30u * 1048576; o->psram_total = 32u * 1048576;
    o->flash_size = 16u * 1048576; o->chip = "ESP32-P4";
    o->cpu_mhz = 360; o->cores = 2; o->uptime_s = 183;
}
void *anastasia_host_alloc(size_t n) { return malloc(n); }
static int sim_bri = 160; static bool sim_wifi_on = false, sim_air = false, sim_rot = false;
void anastasia_host_set_brightness(int b) { sim_bri = b; }
int anastasia_host_get_brightness(void) { return sim_bri; }
bool anastasia_host_wifi_is_on(void) { return sim_wifi_on; }
void anastasia_host_wifi_set_on(bool on) { sim_wifi_on = on; }
bool anastasia_host_airplane_get(void) { return sim_air; }
void anastasia_host_airplane_set(bool on) { sim_air = on; }
bool anastasia_host_rotlock_get(void) { return sim_rot; }
void anastasia_host_rotlock_set(bool on) { sim_rot = on; }

static void flush_cb(lv_display_t *d, const lv_area_t *a, uint8_t *px)
{
    (void)a; (void)px;
    lv_display_flush_ready(d);
}

static uint32_t tick_get(void) { return g_ms; }

/* Inject a tap at a screen point so we can preview Clock/Settings too. */
static bool g_click = false;
static lv_point_t g_pt;
static void sim_indev_read(lv_indev_t *drv, lv_indev_data_t *data)
{
    (void)drv;
    data->point = g_pt;
    data->state = g_click ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
}

/* Music: $SIM_CARD is the microSD card. The worker runs here, as fast as the sound would be used up. */
const char *anastasia_host_card_mount(void) { const char *c = getenv("SIM_CARD"); return c && *c ? c : NULL; }
static double sim_heard, sim_queued; static int sim_frames;
void anastasia_host_audio_flush(void) { sim_queued = sim_heard; }
void anastasia_host_worker_yield(void) {}
bool anastasia_host_image_fit(const uint8_t *d, size_t n, int w, int h, uint16_t *o)
{
    FILE *f = fopen("/tmp/simart", "wb"); fwrite(d, 1, n, f); fclose(f);
    char c[200]; snprintf(c, sizeof(c), "convert /tmp/simart -resize %dx%d -background black -gravity center -extent %dx%d -depth 8 rgb:- 2>/dev/null", w, h, w, h);
    FILE *p = popen(c, "r"); uint8_t x[3]; int k = 0;
    while (k < w * h && fread(x, 1, 3, p) == 3) o[k++] = (uint16_t)((x[0] >> 3) << 11 | (x[1] >> 2) << 5 | x[2] >> 3);
    pclose(p); return k == w * h;
}
bool anastasia_host_card_space(uint64_t *t, uint64_t *f) { *t = 31900000000ull; *f = 28400000000ull; return true; }
/* Camera: a made-up picture, mirrored in the preview like the real one. SIM_NOCAM = broken. */
static int cam_on, cam_opens; static uint32_t cam_t0;
static uint16_t cam_px(int x, int y, int w, int h)
{
    int m = w < h ? w : h, dx = x - w / 2, dy = y - h / 2, lx = x - w / 4, ly = y - h / 4;
    if (lx * lx + ly * ly < m * m / 100) return 0xF800;                       /* red dot, top left of the photo */
    if (dx * dx + dy * dy < m * m / 9) return 0xFEA0;
    return (uint16_t)((8 + 12 * y / h) << 11 | (24 + 20 * x / w) << 5 | (14 + 10 * y / h));
}
void anastasia_host_camera_open(void) { cam_on = 1; cam_opens++; cam_t0 = g_ms; }
void anastasia_host_video_stop(void);
void anastasia_host_camera_close(void) { anastasia_host_video_stop(); cam_on = 0; }
int  anastasia_host_camera_state(void) { return !cam_on ? CAMERA_OFF : g_ms - cam_t0 < 500 ? CAMERA_STARTING : getenv("SIM_NOCAM") ? CAMERA_FAILED : CAMERA_LIVE; }
void anastasia_host_camera_turn(int r) { (void)r; }
void anastasia_host_camera_why(char *o, int n) { snprintf(o, n, "At: finding the sensor\nMemory: 92 KB free, largest 31 KB\nE (8123) camera: sensor read 3107 failed\nE (8130) sc202cs: Get sensor ID failed\n"); }
bool anastasia_host_crash_report(char *o, int n)
{
    if (!getenv("SIM_CRASH")) return false;
    int p = snprintf(o, n, "Cause: crash (4)\nStack protection fault in \"isp_task\", core 0, after 31 s\nPC 400fb0e8 SP 4ff3a210\n");
    for (int i = 0; i < 24; i++) p += snprintf(o + p, n - p, "400fb0e%x%s", i & 15, i % 6 == 5 ? "\n" : " ");
    snprintf(o + p, n - p, "Camera: live, first picture   Memory: 92 KB, largest 31 KB\nE (8123) camera: sensor write 3e01 failed and some much longer words follow here\nE (8130) ISP: failed to set exposure\nE (8131) ISP: failed again\n");
    return true;
}
const uint16_t *anastasia_host_camera_frame(uint32_t *seq)
{
    static uint16_t b[1280 * 720]; static int bw; *seq = g_ms / 33;
    if (bw != W) { bw = W; for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) b[y * W + x] = cam_px(W - 1 - x, y, W, H); }
    return b;
}
static int vid, vid_secs; static uint32_t vid_t0;
void anastasia_host_video_start(void) { if (!vid) { vid = VIDEO_STARTING; vid_t0 = g_ms; } }
void anastasia_host_video_stop(void) { if (vid == VIDEO_ON) { vid = VIDEO_SAVING; vid_secs = (g_ms - vid_t0 - 300) / 1000; vid_t0 = g_ms; } }
const char *anastasia_host_video_error(void) { return anastasia_host_card_mount() ? NULL : "No microSD card"; }
int anastasia_host_video_state(int *secs)
{
    if (vid == VIDEO_STARTING && g_ms - vid_t0 > 300) vid = anastasia_host_card_mount() ? VIDEO_ON : VIDEO_IDLE;
    if (vid == VIDEO_SAVING && g_ms - vid_t0 > 300) { char c[300]; vid = VIDEO_IDLE; snprintf(c, 300, "mkdir -p %s/DCIM; cp /tmp/o.mp4 %s/DCIM/VID_20270102_0%05d.mp4", getenv("SIM_CARD"), getenv("SIM_CARD"), g_ms % 99999); system(c); photos_load(); }
    if (secs) *secs = vid == VIDEO_ON ? (g_ms - vid_t0 - 300) / 1000 : vid_secs; return vid;
}
void anastasia_host_camera_shoot(void)
{
    FILE *f = fopen("/tmp/simcam.ppm", "wb"); fprintf(f, "P6\n%d %d\n255\n", W, H);
    for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) { uint16_t c = cam_px(x, y, W, H); fputc((c >> 11) << 3, f); fputc((c >> 5 & 63) << 2, f); fputc((c & 31) << 3, f); }
    fclose(f); system("convert /tmp/simcam.ppm /tmp/simcam.jpg; convert /tmp/simcam.ppm -resize 160x160 -strip /tmp/simcamt.jpg");
    static uint8_t t[60000]; uint8_t *j = malloc(1 << 21); f = fopen("/tmp/simcam.jpg", "rb"); size_t n = fread(j, 1, 1 << 21, f), tn; fclose(f);
    f = fopen("/tmp/simcamt.jpg", "rb"); tn = fread(t, 1, sizeof(t), f); fclose(f); photos_save(j, n, t, tn);
}
static void music_pump(void)
{
    static int16_t pcm[MUSIC_PCM]; int rate = 44100;
    sim_heard = g_ms / 1000.0; if (sim_queued < sim_heard) sim_queued = sim_heard;
    while (sim_queued < sim_heard + 0.2) { int n = music_step(pcm, &rate); if (!n) break; sim_frames += n; sim_queued += (double)n / rate; }
}
static void pump(int frames)
{
    for (int i = 0; i < frames; i++) { g_ms += 16; music_pump(); files_step(); photos_step(); lv_timer_handler(); }
}

static void tap(lv_display_t *d, int x, int y)
{
    g_pt.x = x; g_pt.y = y;
    g_click = true;  pump(4);
    g_click = false; pump(4);
    lv_refr_now(d);
}

/* Find the button whose label reads `name`. */
static lv_obj_t *find_btn(lv_obj_t *o, const char *name)
{
    if (lv_obj_check_type(o, &lv_label_class) && !strcmp(lv_label_get_text(o), name) &&
        lv_obj_check_type(lv_obj_get_parent(o), &lv_button_class)) return lv_obj_get_parent(o);
    for (uint32_t i = 0; i < lv_obj_get_child_count(o); i++) {
        lv_obj_t *r = find_btn(lv_obj_get_child(o, i), name);
        if (r) return r;
    }
    return NULL;
}

static lv_obj_t *g_lbl[2]; static int g_nlbl;
static void find_display(lv_obj_t *o)      /* the card holding exactly two labels */
{
    if (lv_obj_get_child_count(o) == 2 && (lv_obj_get_width(o) == 1040 || lv_obj_get_width(o) == 680) && lv_obj_get_height(o) == 136) {
        g_lbl[0] = lv_obj_get_child(o, 0); g_lbl[1] = lv_obj_get_child(o, 1); g_nlbl = 2; return;
    }
    for (uint32_t i = 0; i < lv_obj_get_child_count(o) && !g_nlbl; i++) find_display(lv_obj_get_child(o, i));
}

/* Tap space-separated keys, then report the display and check its two lines
 * neither overlap nor leave the card. Optional want = expected answer. */
static int press_keys(lv_display_t *d, const char *keys, const char *want)
{
    char buf[1024]; snprintf(buf, sizeof(buf), "%s", keys);
    for (char *k = strtok(buf, " "); k; k = strtok(NULL, " ")) {
        int x, y, x2, y2;
        if (sscanf(k, "@%d,%d:%d,%d", &x, &y, &x2, &y2) == 4) {          /* drag */
            g_click = true;
            for (int i = 0; i <= 10; i++) { g_pt.x = x + (x2 - x) * i / 10; g_pt.y = y + (y2 - y) * i / 10; pump(3); }
            g_click = false; pump(4); continue;
        }
        if (sscanf(k, "@%d,%d", &x, &y) == 2) { tap(d, x, y); pump(4); continue; }
        lv_obj_t *b = find_btn(lv_screen_active(), !strcmp(k, "BK") ? LV_SYMBOL_BACKSPACE : !strcmp(k, "Calculator") ? LV_SYMBOL_LEFT "  Calculator" : !strcmp(k, "Home") ? LV_SYMBOL_LEFT "  Home" : k);
        if (!b) { printf("FAIL no key '%s'\n", k); return 1; }
        lv_area_t a; lv_obj_get_coords(b, &a);
        tap(d, (a.x1 + a.x2) / 2, (a.y1 + a.y2) / 2);
    }
    pump(10);
    if (want && !strcmp(want, "GRAPH")) return 0;
    g_nlbl = 0; find_display(lv_screen_active());
    if (!g_nlbl) { printf("FAIL no display\n"); return 1; }
    lv_area_t e, r, c; lv_obj_get_coords(g_lbl[0], &e); lv_obj_get_coords(g_lbl[1], &r);
    lv_obj_get_content_coords(lv_obj_get_parent(g_lbl[0]), &c);
    bool fits = e.y2 < r.y1 && e.x1 >= c.x1 && e.y1 >= c.y1 && r.y2 <= c.y2 && r.x1 >= c.x1;
    const char *got = lv_label_get_text(g_lbl[1]);
    bool ok = fits && (!want || !strcmp(got, want));
    printf("%s  [%s] -> [%s]%s\n", ok ? "ok  " : "FAIL", lv_label_get_text(g_lbl[0]), got, fits ? "" : "  LAYOUT");
    return !ok;
}

/* Any visible label whose text contains s, topmost layer first. */
static lv_obj_t *find_text(lv_obj_t *o, const char *s)
{
    if (lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN)) return NULL;
    if (lv_obj_check_type(o, &lv_label_class) && strstr(lv_label_get_text(o), s)) return o;
    for (int i = (int)lv_obj_get_child_count(o) - 1; i >= 0; i--) { lv_obj_t *r = find_text(lv_obj_get_child(o, i), s); if (r) return r; }
    return NULL;
}
static lv_obj_t *on_screen(const char *s) { lv_obj_t *r = find_text(lv_layer_top(), s); return r ? r : find_text(lv_screen_active(), s); }
static lv_obj_t *find_type(lv_obj_t *o, const lv_obj_class_t *c)
{
    if (lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN)) return NULL;
    if (lv_obj_check_type(o, c)) return o;
    for (uint32_t i = 0; i < lv_obj_get_child_count(o); i++) { lv_obj_t *r = find_type(lv_obj_get_child(o, i), c); if (r) return r; }
    return NULL;
}
/* Every visible button, label and card must lie inside the screen (scrolling lists excepted),
 * and no two buttons in the same parent may overlap. */
static bool fits_screen(lv_obj_t *o)
{
    if (lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN)) return true;
    bool ok = true; uint32_t n = lv_obj_get_child_count(o);
    for (uint32_t i = 0; i < n; i++) {
        lv_obj_t *c = lv_obj_get_child(o, i); lv_area_t a, b;
        if (lv_obj_has_flag(c, LV_OBJ_FLAG_HIDDEN)) continue;
        lv_obj_get_coords(c, &a);
        if (a.x1 < 0 || a.y1 < 0 || a.x2 >= W || a.y2 >= H) { printf("OFF SCREEN %s %d,%d..%d,%d\n", lv_obj_check_type(c, &lv_label_class) ? lv_label_get_text(c) : "object", (int)a.x1, (int)a.y1, (int)a.x2, (int)a.y2); ok = false; }
        bool scr = lv_obj_has_flag(c, LV_OBJ_FLAG_SCROLLABLE) && (lv_obj_get_scroll_bottom(c) > 0 || lv_obj_get_scroll_top(c) > 0);
        if (!scr && !lv_obj_check_type(c, &lv_roller_class) && !lv_obj_check_type(c, &lv_textarea_class) && !lv_obj_check_type(c, &lv_slider_class)) ok &= fits_screen(c);
        bool kb = lv_obj_check_type(c, &lv_keyboard_class);
        for (uint32_t k = i + 1; k < n && !kb; k++) {
            lv_obj_t *d = lv_obj_get_child(o, k);
            if (lv_obj_has_flag(d, LV_OBJ_FLAG_HIDDEN) || lv_obj_check_type(d, &lv_keyboard_class)) continue;
            bool cb = lv_obj_check_type(c, &lv_button_class), db = lv_obj_check_type(d, &lv_button_class), cl = lv_obj_check_type(c, &lv_label_class), dl = lv_obj_check_type(d, &lv_label_class);
            if (!(cb || cl) || !(db || dl)) continue;
            lv_obj_get_coords(d, &b);
            if (a.x1 <= b.x2 && b.x1 <= a.x2 && a.y1 <= b.y2 && b.y1 <= a.y2) { printf("OVERLAP '%s' '%s'\n", cl ? lv_label_get_text(c) : lv_label_get_text(lv_obj_get_child(c, 0)), dl ? lv_label_get_text(d) : lv_label_get_text(lv_obj_get_child(d, 0))); ok = false; }
        }
    }
    return ok;
}
static void shot(const char *name);
/* run "cmd;cmd;...":  tap TEXT | open APP | at X,Y[:X2,Y2] | type TEXT | wait SECONDS | clock Y-M-D H:M
 *                     see TEXT | not TEXT | sound 0|1|2 | shot NAME */
static int run_script(lv_display_t *d, char *script)
{
    int bad = 0;
    for (char *c = strtok(script, ";"); c; c = strtok(NULL, ";")) {
        while (*c == ' ') c++;
        char *arg = strchr(c, ' '); arg = arg ? arg + 1 : c; bool ok = true; int x, y, x2, y2, h, mi;
        if (!strncmp(c, "tap ", 4) || !strncmp(c, "open ", 5)) {
            lv_obj_t *l = on_screen(arg); lv_area_t a;
            if ((ok = l != NULL)) { lv_obj_get_coords(l, &a); tap(d, (a.x1 + a.x2) / 2, (a.y1 + a.y2) / 2 - (c[0] == 'o' ? 70 : 0)); pump(25); }
        } else if (sscanf(c, "at %d,%d:%d,%d", &x, &y, &x2, &y2) == 4) {
            g_click = true;
            for (int i = 0; i <= 10; i++) { g_pt.x = x + (x2 - x) * i / 10; g_pt.y = y + (y2 - y) * i / 10; pump(3); }
            pump(10); g_click = false; pump(40);
        } else if (sscanf(c, "at %d,%d", &x, &y) == 2) { tap(d, x, y); pump(25); }
        else if (sscanf(c, "dbl %d,%d", &x, &y) == 2) { tap(d, x, y); tap(d, x, y); pump(25); }
        else if (!strncmp(c, "hold ", 5)) {
            lv_obj_t *l = on_screen(arg); lv_area_t a;
            if ((ok = l != NULL)) { lv_obj_get_coords(l, &a); g_pt.x = (a.x1 + a.x2) / 2; g_pt.y = (a.y1 + a.y2) / 2; g_click = true; pump(50); g_click = false; pump(25); }
        } else if (!strncmp(c, "key ", 4)) {
            lv_obj_t *kb = find_type(lv_screen_active(), &lv_keyboard_class);
            if ((ok = kb != NULL)) lv_textarea_set_text(lv_keyboard_get_textarea(kb), arg);
            pump(5);
        }
        else if (!strncmp(c, "type ", 5)) {
            lv_obj_t *kb = find_type(lv_screen_active(), &lv_keyboard_class), *ta = kb ? lv_keyboard_get_textarea(kb) : NULL;
            if ((ok = ta != NULL)) { for (char *p = arg; *p; p++) lv_textarea_add_char(ta, *p == '|' ? '\n' : (uint32_t)*p); pump(5); }
        } else if (!strncmp(c, "wait ", 5)) { for (int i = atoi(arg); i > 0; i--) { g_ms += 840; pump(10); } }
        else if (sscanf(c, "clock %d-%d-%d %d:%d", &x, &y, &x2, &h, &mi) == 5) { sim_t = org_day(x, y, x2) * 86400L + h * 3600 + mi * 60 - g_ms / 1000; pump(200); }
        else if (!strncmp(c, "tilt ", 5)) { sim_tilt = atoi(arg); pump(70); }
        else if (!strncmp(c, "rot ", 4)) ok = sim_rot_now == atoi(arg);
        else if (!strncmp(c, "fits", 4)) ok = fits_screen(lv_screen_active()) && fits_screen(lv_layer_top());
        else if (!strncmp(c, "see ", 4)) ok = on_screen(arg) != NULL;
        else if (!strncmp(c, "not ", 4)) ok = on_screen(arg) == NULL;
        else if (!strncmp(c, "listen ", 7)) pump(atoi(arg) * 1000 / 16);       /* real time, unlike wait */
        else if (!strncmp(c, "music ", 6)) { sim_frames = 0; pump(60); ok = (sim_frames > 0) == (atoi(arg) > 0); }
        else if (!strncmp(c, "camera ", 7)) { ok = cam_on == atoi(arg); }
        else if (!strncmp(c, "opened ", 7)) { ok = cam_opens == atoi(arg); }
        else if (!strncmp(c, "sound ", 6)) ok = sim_playing == atoi(arg);
        else if (!strncmp(c, "shot ", 5)) { lv_refr_now(d); shot(arg); }
        else ok = false;
        if (!ok) { printf("FAIL  %s\n", c); bad++; shot("fail"); }
    }
    return bad;
}

int main(int argc, char **argv)
{
    const char *which = argc > 1 ? argv[1] : "home";

    lv_init();
    lv_tick_set_cb(tick_get);

    lv_display_t *d = g_disp = lv_display_create(W, H);
    lv_display_set_flush_cb(d, flush_cb);
    lv_display_set_buffers(d, fb, NULL, sizeof(fb), LV_DISPLAY_RENDER_MODE_DIRECT);

    lv_indev_t *indev = lv_indev_create();
    lv_indev_set_type(indev, LV_INDEV_TYPE_POINTER);
    lv_indev_set_read_cb(indev, sim_indev_read);
    lv_indev_set_display(indev, d);

    if (getenv("SIM_TILT")) sim_tilt = atoi(getenv("SIM_TILT"));
    if (strcmp(which, "run") == 0) sim_t = org_day(2027, 1, 1) * 86400L + 20 * 3600;
    anastasia_build_ui();
    if (strcmp(which, "clock") == 0)         anastasia_sim_goto(1);
    else if (strcmp(which, "settings") == 0) anastasia_sim_goto(2);
    else if (strcmp(which, "settime") == 0)  anastasia_sim_goto(3);
    else if (strcmp(which, "wifi") == 0)     anastasia_sim_goto(4);
    else if (strcmp(which, "dashboard") == 0) anastasia_sim_goto(5);
    else if (strcmp(which, "cc") == 0)        anastasia_sim_goto(6);
    else if (strcmp(which, "calc") == 0)      anastasia_sim_goto(7);
    else if (strcmp(which, "calendar") == 0)  anastasia_sim_goto(8);
    else if (strcmp(which, "notes") == 0)     anastasia_sim_goto(9);
    else if (strcmp(which, "reminders") == 0) anastasia_sim_goto(10);
    pump(120);
    if (strcmp(which, "run") == 0) { int bad = run_script(d, argv[2]); if (!bad) puts("ok"); return bad != 0; }
    if (strcmp(which, "calc") == 0 && argc > 2) {      /* calc "<keys>" [answer] [out-name] */
        int bad = press_keys(d, argv[2], argc > 3 && argv[3][0] ? argv[3] : NULL);
        if (argc <= 4) return bad;
        which = argv[4];
    }
    lv_refr_now(d);

    shot(which);
    return 0;
}

static void shot(const char *which)
{
    char name[64];
    snprintf(name, sizeof(name), "out_%s.ppm", which);
    FILE *f = fopen(name, "wb");
    fprintf(f, "P6\n%d %d\n255\n", W, H);
    for (int i = 0; i < W * H; i++) {
        uint16_t c = fb[i];
        fputc(((c >> 11) & 0x1F) * 255 / 31, f);
        fputc(((c >> 5)  & 0x3F) * 255 / 63, f);
        fputc((c & 0x1F) * 255 / 31, f);
    }
    fclose(f);
    printf("wrote %s\n", name);
}
