/*
 * Camera roll core: finds pictures on the microSD card, decodes thumbnails and
 * full-screen views, saves new shots, deletes. Plain C; one worker thread calls
 * photos_step() and does all the work, the UI only asks and looks.
 */
#ifndef PHOTOS_H
#define PHOTOS_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

#define PHOTOS_MAX   2000
#define PHOTO_THUMB  160                     /* square, RGB565 */

enum { PHOTOS_UNLOADED, PHOTOS_LOADING, PHOTOS_READY, PHOTOS_NO_CARD };
typedef struct {
    int  state, count, version;              /* version changes whenever the list does */
    int  saving, saved;                      /* shots waiting to be written; total written */
    bool save_failed;                        /* the last shot could not be written */
} photos_status_t;
typedef struct { uint32_t id; int32_t when; char *path; } photo_t;      /* when: minutes since 1970, local */

/* UI thread */
void photos_load(void);
void photos_status(photos_status_t *out);
const photo_t *photos_at(int i);             /* newest first */
void photos_want_thumbs(int first, int last);
const uint16_t *photos_thumb(int i);         /* NULL until ready */
bool photos_is_video(int i);
int  photos_secs(int i);                     /* length of a video, once its thumbnail is there; else -1 */
/* Full-screen pictures: i and its neighbours are prepared. failed = can't be decoded. */
void photos_want_view(int i, int w, int h);  /* i < 0: done, free the memory */
const uint16_t *photos_view(int i, bool *failed);
void photos_want_zoom(int i);                /* twice the view size; i < 0: done */
const uint16_t *photos_zoom(int i);
void photos_delete(int i);

/* Any thread. Takes ownership of jpeg (free()d). thumb: small JPEG for the EXIF block, copied. */
bool photos_save(uint8_t *jpeg, size_t len, const uint8_t *thumb, size_t thumb_len);

/* Worker thread; false = nothing to do */
bool photos_step(void);

/* Decode a JPEG or PNG in memory to fit w x h, upright (applies the EXIF orientation). */
bool photo_fit(const uint8_t *data, size_t len, int w, int h, uint16_t *out);
/* Scale RGB565 to dw x dh, averaging when shrinking. */
void photo_scale(const uint16_t *src, int sw, int sh, int stride, uint16_t *dst, int dw, int dh, int dstride);
bool photo_size(const uint8_t *data, size_t len, int *w, int *h, bool *baseline);
#ifdef __cplusplus
}
#endif
#endif
