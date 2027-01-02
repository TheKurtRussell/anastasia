/* The device table with ESP-IDF v5.5's rules, filled the way the Tab5 does, in every order. */
#include <stdio.h>
#include <string.h>
#include "esp_vfs.h"
#include "video_slot.h"
#define MAX 8
static struct { const char *p; const esp_vfs_t *v; void *c; } T[MAX]; static int cnt, peak, bad;
#define OK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); bad++; } } while (0)
esp_err_t __wrap_esp_vfs_register(const char *, const esp_vfs_t *, void *); esp_err_t __wrap_esp_vfs_unregister(const char *);
esp_err_t __real_esp_vfs_register(const char *b, const esp_vfs_t *v, void *c) {
    if (cnt >= MAX) return ESP_ERR_NO_MEM; int i = 0; while (i < MAX && T[i].p) i++; if (i == MAX) return ESP_ERR_NO_MEM;
    if (i == cnt) cnt++; if (cnt > peak) peak = cnt; T[i].p = b; T[i].v = v; T[i].c = c; return ESP_OK; }
esp_err_t __real_esp_vfs_unregister(const char *b) { for (int i = 0; i < cnt; i++) if (T[i].p && !strcmp(T[i].p, b)) { T[i].p = NULL; return ESP_OK; } return ESP_ERR_INVALID_STATE; }
static int lookup(const char *path) { int best = -1, bl = -1; for (int i = 0; i < cnt; i++) { if (!T[i].p) continue; int l = strlen(T[i].p); if (strncmp(path, T[i].p, l) || (path[l] && path[l] != '/')) continue; if (l > bl) { bl = l; best = i; } } return best; }
static int o(void *c, const char *p, int f, int m) { return ((int *)c)[0]; } static int cl(void *c, int fd) { OK(fd == ((int *)c)[0]); ((int *)c)[1]--; return 0; }
static int io(void *c, int fd, int cmd, va_list a) { OK(fd == ((int *)c)[0]); return cmd + fd; } static int vio(int i, int fd, int cmd, ...) { va_list a; va_start(a, cmd); int r = T[i].v->ioctl(fd, cmd, a); va_end(a); return r; }
static const esp_vfs_t VID = { .open_p = o, .close_p = cl, .ioctl_p = io }, X;
int main(void) {
    char names[4][8] = { "card", "net", "cam", "store" }; (void)names;
    for (int ord = 0; ord < 24 * 2; ord++) {                                   /* second half: the old way, to prove the test sees the fault */
        const int old = ord >= 24; static int fails; static int before; if (ord == 24) before = bad;
        memset(T, 0, sizeof(T)); cnt = peak = 0; int A[2] = { 20, 0 }, B[2] = { 0, 0 };
        esp_err_t (*reg)(const char *, const esp_vfs_t *, void *) = old ? __real_esp_vfs_register : __wrap_esp_vfs_register;
        reg("/dev/null", &X, 0); reg("/dev/uart", &X, 0); reg("/dev/secondary", &X, 0); reg("/dev/console", &X, 0);
        extern void video_slot_reset(void); if (!old) { video_slot_reset(); OK(video_slot_begin() == ESP_OK); }
        int p[4] = { 0, 1, 2, 3 }, k = ord % 24, e = 0; for (int i = 0; i < 4; i++) { int f = i == 0 ? 6 : i == 1 ? 2 : 1, j = i + k / f; k %= f; int t = p[j]; for (; j > i; j--) p[j] = p[j - 1]; p[i] = t; }
        for (int i = 0; i < 4; i++) switch (p[i]) { case 0: e |= reg("/sd", &X, 0); break; case 1: e |= reg("", &X, 0); break; case 3: e |= reg("/littlefs", &X, 0); break;
            case 2: e |= reg("/dev/video20", &VID, A); e |= reg("/dev/video0", &VID, B); break; }
        if (old) { fails += e != 0; if (ord == 47) { OK(fails == 24); printf("  without the fix: fails in %d of 24 start-up orders\n", fails); } continue; }
        OK(!e); OK(peak == 7);
        int i = lookup("/dev/video20"), j = lookup("/dev/video0"); OK(i >= 0 && i == j && !strcmp(T[i].p, "/dev")); OK(!strcmp(T[lookup("/dev/uart/0")].p, "/dev/uart"));
        int a = T[i].v->open("/video20", 0, 0), b = T[i].v->open("/video0", 0, 0), b2 = T[i].v->open("/video0", 0, 0); OK(a >= 0 && b >= 0 && a != b && b == b2); OK(T[i].v->open("/video9", 0, 0) == -1);
        OK(vio(i, a, 100) == 120 && vio(i, b, 100) == 100); T[i].v->close(a); T[i].v->close(b); OK(A[1] == -1 && B[1] == -1);
        for (int r = 0; r < 20; r++) { OK(__wrap_esp_vfs_unregister("/sd") == ESP_OK); OK(reg("/sd", &X, 0) == ESP_OK); }              /* card out and in again */
        for (int r = 0; r < 20; r++) { OK(__wrap_esp_vfs_unregister("/dev/video0") == ESP_OK); OK(reg("/dev/video0", &VID, B) == ESP_OK); }   /* Try again */
        OK(reg("/dev/video0", &VID, B) != ESP_OK);
    }
    puts(bad ? "video slot: FAILED" : "video slot: ALL PASS"); return bad != 0;
}
