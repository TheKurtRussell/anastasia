/*
 * ESP-IDF's table of file devices has 8 places, fixed when the Arduino core's
 * libraries were built, and each camera device (sensor, image processor) wants
 * one. Consoles take 4, saved files 1, the SD card 1 and the network 1, so with
 * the camera that is 9: the camera didn't start, or, if it came first, the
 * network code aborted when its turn came.
 *
 * So both camera devices share the place of /dev/null, which nothing uses.
 * Their registrations are caught at link time (--wrap) and kept here. Taken at
 * start-up: the table also refuses newcomers once all 8 were ever in use.
 */
#if defined(ESP_PLATFORM) || defined(VIDEO_SLOT_TEST)
#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <stdarg.h>
#include <stdbool.h>
#include <sys/stat.h>
#include "esp_vfs.h"
#include "video_slot.h"

esp_err_t __real_esp_vfs_register(const char *base, const esp_vfs_t *vfs, void *ctx);
esp_err_t __real_esp_vfs_unregister(const char *base);

enum { DEVS = 4 };
static struct { char name[16]; const esp_vfs_t *vfs; void *ctx; int fd; } s_dev[DEVS];      /* fd: the device's own number */
static bool s_taken;

static int find(const char *name) { for (int i = 0; i < DEVS; i++) if (s_dev[i].vfs && !strcmp(s_dev[i].name, name)) return i; return -1; }
static bool gone(int i) { if (i >= 0 && i < DEVS && s_dev[i].vfs) return false; errno = EBADF; return true; }

static int slot_open(const char *path, int flags, int mode)             /* path: "/video0" */
{
    const int i = find(path);
    if (i < 0) { errno = ENOENT; return -1; }
    const int fd = s_dev[i].vfs->open_p(s_dev[i].ctx, "/", flags, mode);
    if (fd < 0) return -1;
    s_dev[i].fd = fd;                                                    /* the same every time for one device */
    return i;
}
static int slot_close(int i) { return gone(i) ? -1 : s_dev[i].vfs->close_p(s_dev[i].ctx, s_dev[i].fd); }
static int slot_ioctl(int i, int cmd, va_list a) { return gone(i) ? -1 : s_dev[i].vfs->ioctl_p(s_dev[i].ctx, s_dev[i].fd, cmd, a); }
static int slot_fcntl(int i, int cmd, int arg) { return gone(i) ? -1 : s_dev[i].vfs->fcntl_p(s_dev[i].ctx, s_dev[i].fd, cmd, arg); }
static int slot_fstat(int i, struct stat *st) { return gone(i) ? -1 : s_dev[i].vfs->fstat_p(s_dev[i].ctx, s_dev[i].fd, st); }

esp_err_t video_slot_begin(void)
{
    static const esp_vfs_t V = { .flags = ESP_VFS_FLAG_DEFAULT, .open = slot_open, .close = slot_close, .ioctl = slot_ioctl, .fcntl = slot_fcntl, .fstat = slot_fstat };
    if (s_taken) return ESP_OK;
    __real_esp_vfs_unregister("/dev/null");
    const esp_err_t e = __real_esp_vfs_register("/dev", &V, NULL);       /* longer names, like /dev/uart, still win */
    s_taken = e == ESP_OK;
    return e;
}
static const char *video_name(const char *base) { return base && !strncmp(base, "/dev/video", 10) ? base + 4 : NULL; }

esp_err_t __wrap_esp_vfs_register(const char *base, const esp_vfs_t *vfs, void *ctx)
{
    const char *n = video_name(base);
    if (!n || video_slot_begin() != ESP_OK) return __real_esp_vfs_register(base, vfs, ctx);
    if (find(n) >= 0 || strlen(n) >= sizeof(s_dev[0].name)) return ESP_ERR_INVALID_STATE;
    for (int i = 0; i < DEVS; i++) if (!s_dev[i].vfs) { strcpy(s_dev[i].name, n); s_dev[i].ctx = ctx; s_dev[i].fd = 0; s_dev[i].vfs = vfs; return ESP_OK; }
    return ESP_ERR_NO_MEM;
}
esp_err_t __wrap_esp_vfs_unregister(const char *base)
{
    const char *n = video_name(base); const int i = n ? find(n) : -1;
    if (i < 0) return __real_esp_vfs_unregister(base);
    s_dev[i].vfs = NULL;
    return ESP_OK;
}
#ifdef VIDEO_SLOT_TEST
void video_slot_reset(void) { memset(s_dev, 0, sizeof(s_dev)); s_taken = false; }
#endif
#endif
