/* Writes an MP4: H.264 video, AAC-LC mono sound, and a still picture up front for the album. One thread. */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <time.h>
#ifdef __cplusplus
extern "C" {
#endif
#define MP4_MAX 1900000000u                 /* files on the card are read with 32-bit sizes */
typedef struct mp4 mp4_t;
mp4_t *mp4_open(const char *path, int w, int h, int rate, const uint8_t *poster, size_t poster_len);
/* One encoded picture with start codes, as the encoder gives it; t in 1/90000 s since the sound began, rising. */
bool mp4_video(mp4_t *m, const uint8_t *d, size_t n, uint32_t t, bool key);
bool mp4_audio(mp4_t *m, const uint8_t *d, size_t n);      /* one raw AAC frame, 1024 samples */
uint32_t mp4_bytes(const mp4_t *m);
bool mp4_close(mp4_t *m, time_t made);      /* false: something could not be written. Frees m. */
/* The still picture of a file written here (free() it) and its length in seconds. NULL if there is none. */
uint8_t *mp4_poster(const char *path, size_t *n, int *secs);

/* Packets on their way to the card: a ring of bytes. Not locked. */
typedef struct { uint8_t *b; uint32_t cap, r, w, used; } pktq_t;
typedef struct { uint32_t len, t; uint8_t kind, key, pad[6]; } pkt_t;                 /* 16 bytes; data follows */
bool pktq_put(pktq_t *q, int kind, bool key, uint32_t t, const void *d, uint32_t n);
const pkt_t *pktq_peek(pktq_t *q);          /* oldest, or NULL */
void pktq_pop(pktq_t *q);
#ifdef __cplusplus
}
#endif
