/* Video recording: see record.cpp. Camera thread unless noted. */
#pragma once
#include <stddef.h>
#include <stdint.h>
int  rec_rotation(void);                        /* how the device was held at the start; -1: not recording. Otherwise finish with: */
void rec_leave(void);
bool rec_needs_poster(void);
void rec_poster(const uint8_t *jpeg, size_t n); /* copied; may be empty */
uint8_t *rec_take(void);                        /* room for one picture, YUV 4:2:0 as the encoder wants it; NULL: busy, skip this one */
void rec_give(uint8_t *yuv, bool ok);
static constexpr size_t REC_FRAME = (size_t)1280 * 720 * 3 / 2;
void rec_yield_port(void);                      /* loop thread: stop, and hand the sound port back at once */
int  camera_rotation(void);                     /* camera.cpp */
void rec_loop(void);                            /* loop thread, every pass */
/* main.cpp: the microphones and the speaker share one port. Loop thread. */
bool sound_lend_port(void);
void sound_return_port(void);
