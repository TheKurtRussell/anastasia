/*
 * Crash notes. If the system stops, what it was doing goes into the small
 * memory that survives a restart, and the next start shows it on screen, so a
 * problem can be reported without a cable. Library error messages are kept too.
 */
#include <Arduino.h>
#include <stdarg.h>
#include <string.h>
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "anastasia_ui.h"
#include "crash.h"

static constexpr uint32_t MAGIC = 0xA7A5C0DE;
struct Notes {
    uint32_t magic, pc, sp, up_ms, free_int, big_int;
    uint32_t n_ra, ra[24];
    int32_t  core;
    bool     panicked;
    char     reason[64], task[20], step[48], log[3][120];
    uint32_t n_log;
};
RTC_NOINIT_ATTR static Notes s_now;            /* this run */
static Notes s_last; static esp_reset_reason_t s_why; static bool s_have;
static vprintf_like_t s_print;

/* Ends the text with a zero whatever was in this memory before. */
static void put(char *d, size_t n, const char *s) { size_t i = 0; for (; s && s[i] && i + 1 < n; i++) d[i] = s[i]; d[i] = 0; }

static void on_panic(arduino_panic_info_t *p, void *) {
    s_now.panicked = true; s_now.pc = (uint32_t)p->pc; s_now.core = p->core; s_now.up_ms = (uint32_t)(esp_timer_get_time() / 1000);
    put(s_now.reason, sizeof(s_now.reason), p->reason);
    TaskHandle_t t = xTaskGetCurrentTaskHandleForCore(p->core & 1);
    put(s_now.task, sizeof(s_now.task), t ? pcTaskGetName(t) : "-");
    s_now.sp = p->backtrace_len ? p->backtrace[0] : 0; s_now.n_ra = 0;
    for (unsigned i = 1; i < p->backtrace_len && s_now.n_ra < 24; i++) s_now.ra[s_now.n_ra++] = p->backtrace[i];
}
static int on_log(const char *f, va_list a) {
    va_list b; va_copy(b, a);
    char *d = s_now.log[s_now.n_log++ % 3];
    vsnprintf(d, sizeof(s_now.log[0]), f, b); va_end(b);
    for (char *c = d; *c; c++) if (*c == '\n' || *c == '\r' || *c == 27) *c = ' ';
    /* The serial port is slow and the writer waits for it: a library repeating
     * itself on every camera frame once kept a core busy until the watchdog
     * stepped in. Everything is noted above; print at most 8 lines a second. */
    static volatile uint32_t t0 = 0, n = 0; const uint32_t now = (uint32_t)(esp_timer_get_time() / 1000000);
    if (now != t0) { t0 = now; n = 0; }
    return s_print && ++n <= 8 ? s_print(f, a) : 0;
}
void crash_begin(void) {
    s_why = esp_reset_reason();
    const bool bad = s_why == ESP_RST_PANIC || s_why == ESP_RST_INT_WDT || s_why == ESP_RST_TASK_WDT || s_why == ESP_RST_WDT
                  || s_why == ESP_RST_BROWNOUT || s_why == ESP_RST_CPU_LOCKUP || s_why == ESP_RST_PWR_GLITCH;
    s_have = bad; s_last.magic = 0;
    if (bad && s_now.magic == MAGIC) {
        s_last = s_now;
        s_last.reason[sizeof(s_last.reason) - 1] = s_last.task[sizeof(s_last.task) - 1] = s_last.step[sizeof(s_last.step) - 1] = 0;
        for (auto &l : s_last.log) l[sizeof(l) - 1] = 0;
    }
    memset(&s_now, 0, sizeof(s_now)); s_now.magic = MAGIC;
    set_arduino_panic_handler(on_panic, NULL);
    s_print = esp_log_set_vprintf(on_log);
}
void crash_step(const char *s) {
    put(s_now.step, sizeof(s_now.step), s);
    s_now.free_int = heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    s_now.big_int = heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
}
static int logs(const Notes *n, char *o, size_t len) {                 /* oldest first */
    int p = 0; o[0] = 0; const uint32_t c = n->n_log < 3 ? n->n_log : 3;
    for (uint32_t i = n->n_log - c; i != n->n_log && p < (int)len; i++) if (n->log[i % 3][0]) p += snprintf(o + p, len - p, "%s\n", n->log[i % 3]);
    return p < (int)len ? p : (int)len - 1;
}
void crash_describe_now(char *o, size_t len) {
    const int p = snprintf(o, len, "At: %s\nMemory: %u KB free, largest %u KB\n", s_now.step, (unsigned)(s_now.free_int / 1024), (unsigned)(s_now.big_int / 1024));
    if (p < (int)len) logs(&s_now, o + p, len - p);
}
extern "C" bool anastasia_host_crash_report(char *o, int len) {
    if (!s_have) return false;
    static const char *N[] = { "unknown", "power on", "external", "software", "crash", "interrupt watchdog", "task watchdog", "watchdog", "deep sleep",
                               "power dipped too low", "sdio", "usb", "jtag", "efuse", "power glitch", "cpu lockup" };
    int p = snprintf(o, len, "Cause: %s (%d)\n", (unsigned)s_why < 16 ? N[s_why] : "?", (int)s_why);
    const Notes &n = s_last;
    if (n.magic != MAGIC) { snprintf(o + p, len - p, "No details were kept."); return true; }
    if (n.panicked) {
        p += snprintf(o + p, len - p, "%s in \"%s\", core %d, after %u s\nPC %08x SP %08x\n", n.reason, n.task, (int)n.core, (unsigned)(n.up_ms / 1000), (unsigned)n.pc, (unsigned)n.sp);
        for (uint32_t i = 0; i < n.n_ra && i < 24 && p < len; i++) p += snprintf(o + p, len - p, "%08x%s", (unsigned)n.ra[i], i % 6 == 5 || i + 1 == n.n_ra ? "\n" : " ");
    }
    if (p < len && n.step[0]) p += snprintf(o + p, len - p, "Camera: %s   Memory: %u KB, largest %u KB\n", n.step, (unsigned)(n.free_int / 1024), (unsigned)(n.big_int / 1024));
    if (p < len) logs(&n, o + p, len - p);
    return true;
}

/* The camera library's exposure task gets 4 KB of stack, fixed when the library
 * was built: enough on a good day, not while it prints an error. Give it 12. */
extern "C" BaseType_t __real_xTaskCreatePinnedToCore(TaskFunction_t f, const char *const name, const uint32_t stack, void *const arg, UBaseType_t prio, TaskHandle_t *const h, const BaseType_t core);
extern "C" BaseType_t __wrap_xTaskCreatePinnedToCore(TaskFunction_t f, const char *const name, const uint32_t stack, void *const arg, UBaseType_t prio, TaskHandle_t *const h, const BaseType_t core) {
    return __real_xTaskCreatePinnedToCore(f, name, name && !strcmp(name, "isp_task") && stack < 12288 ? 12288 : stack, arg, prio, h, core);
}
