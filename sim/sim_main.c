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

#define W 1280
#define H 720
static uint16_t fb[W * H];

/* Host hooks are firmware-only; the simulator stubs them (UI falls back to its
 * demo clock, and settings aren't persisted between runs). */
bool anastasia_host_now(anastasia_datetime_t *out) { (void)out; return false; }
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
static int sim_bri = 160; static bool sim_wifi_on = false, sim_air = false, sim_rot = false;
void anastasia_host_set_brightness(int b) { sim_bri = b; }
int anastasia_host_get_brightness(void) { return sim_bri; }
bool anastasia_host_wifi_is_on(void) { return sim_wifi_on; }
void anastasia_host_wifi_set_on(bool on) { sim_wifi_on = on; }
bool anastasia_host_airplane_get(void) { return sim_air; }
void anastasia_host_airplane_set(bool on) { sim_air = on; }
bool anastasia_host_rotlock_get(void) { return sim_rot; }
void anastasia_host_rotlock_set(bool on) { sim_rot = on; }
void anastasia_host_frame_stats(uint32_t *p, uint32_t *f) { if (p) *p = 0; if (f) *f = 0; }

static void flush_cb(lv_display_t *d, const lv_area_t *a, uint8_t *px)
{
    (void)a; (void)px;
    lv_display_flush_ready(d);
}

static uint32_t g_ms = 0;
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

static void pump(int frames)
{
    for (int i = 0; i < frames; i++) { g_ms += 16; lv_timer_handler(); }
}

static void tap(lv_display_t *d, int x, int y)
{
    g_pt.x = x; g_pt.y = y;
    g_click = true;  pump(4);
    g_click = false; pump(4);
    lv_refr_now(d);
}

int main(int argc, char **argv)
{
    const char *which = argc > 1 ? argv[1] : "home";

    lv_init();
    lv_tick_set_cb(tick_get);

    lv_display_t *d = lv_display_create(W, H);
    lv_display_set_flush_cb(d, flush_cb);
    lv_display_set_buffers(d, fb, NULL, sizeof(fb), LV_DISPLAY_RENDER_MODE_DIRECT);

    lv_indev_t *indev = lv_indev_create();
    lv_indev_set_type(indev, LV_INDEV_TYPE_POINTER);
    lv_indev_set_read_cb(indev, sim_indev_read);
    lv_indev_set_display(indev, d);

    anastasia_build_ui();
    if (strcmp(which, "clock") == 0)         anastasia_sim_goto(1);
    else if (strcmp(which, "settings") == 0) anastasia_sim_goto(2);
    else if (strcmp(which, "settime") == 0)  anastasia_sim_goto(3);
    else if (strcmp(which, "wifi") == 0)     anastasia_sim_goto(4);
    else if (strcmp(which, "dashboard") == 0) anastasia_sim_goto(5);
    else if (strcmp(which, "cc") == 0)        anastasia_sim_goto(6);
    pump(120);
    lv_refr_now(d);
    (void)tap;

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
    return 0;
}
