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
    if (lv_obj_get_child_count(o) == 2 && lv_obj_get_width(o) == 1040) {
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
    else if (strcmp(which, "calc") == 0)      anastasia_sim_goto(7);
    pump(120);
    if (strcmp(which, "calc") == 0 && argc > 2) {      /* calc "<keys>" [answer] [out-name] */
        int bad = press_keys(d, argv[2], argc > 3 && argv[3][0] ? argv[3] : NULL);
        if (argc <= 4) return bad;
        which = argv[4];
    }
    lv_refr_now(d);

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
