/*
 * Music player core: finds MP3s, reads their tags, decodes and sequences them.
 * Plain C with stdio and no hardware, so the simulator runs the same code.
 *
 * Two threads: the UI calls the control functions; one worker calls music_step()
 * in a loop and owns all file access. Commands cross over in a small queue.
 */
#ifndef MUSIC_H
#define MUSIC_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

#define MUSIC_MAX_TRACKS 2000
#define MUSIC_ART        300                /* artwork is MUSIC_ART x MUSIC_ART, RGB565 */
#define MUSIC_PCM        (1152 * 2 * 4)     /* samples music_step() may write (stereo) */

typedef struct {
    char *path;
    char  title[96], artist[64], album[64];
    int   number;
} music_track_t;

enum { MUSIC_UNLOADED, MUSIC_SCANNING, MUSIC_READY, MUSIC_NO_CARD };
enum { MUSIC_REPEAT_OFF, MUSIC_REPEAT_ALL, MUSIC_REPEAT_ONE };

typedef struct {
    int  library;           /* MUSIC_UNLOADED.. */
    int  count;             /* tracks (or found so far while scanning) */
    int  current;           /* track index, -1 = none */
    bool playing;
    bool failed;            /* the last track could not be read */
    int  pos, dur;          /* seconds; dur 0 = unknown */
    bool shuffle; int repeat;
} music_status_t;

/* UI thread */
void music_scan(void);
void music_status(music_status_t *out);
const music_track_t *music_track(int i);            /* only while MUSIC_READY */
void music_play(int i);
void music_toggle(void);
void music_next(void);
void music_prev(void);
void music_seek(int seconds);
void music_set_shuffle(bool on);
void music_set_repeat(int mode);
void music_play_path(const char *path);             /* any MP3 on the card; loads the library if needed */
bool music_stale(void);                             /* files changed since the last scan */
void music_hold(bool on);                           /* silence without changing play/pause */
const uint16_t *music_art(int *version);            /* NULL = none; version changes with each track */

/* Worker thread: does pending work, then decodes. Returns the number of stereo
 * frames written to pcm (interleaved), or 0 when there is nothing to play. */
int  music_step(int16_t *pcm, int *rate);

/* Any thread: for code about to move or delete files. */
void music_mark_stale(void);
bool music_uses(const char *path);                  /* is this file, or one inside this folder, open? */
void music_release(void);                           /* stop and close it (soon) */

/* Supplied by the host, called on the worker thread. */
const char *anastasia_host_card_mount(void);        /* mount (or remount); root path or NULL */
void anastasia_host_audio_flush(void);              /* drop music that is queued but not heard yet */
void anastasia_host_worker_yield(void);
bool anastasia_host_image_fit(const uint8_t *data, size_t len, int w, int h, uint16_t *out);  /* JPEG/PNG */
void *anastasia_host_alloc(size_t bytes);
#ifdef __cplusplus
}
#endif
#endif
