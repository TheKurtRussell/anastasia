/* Alarm sounds, synthesised so no audio files are needed. Mono 16-bit, 24 kHz. */
#ifndef CHIME_H
#define CHIME_H
#include <stddef.h>
#include <stdint.h>
#define CHIME_RATE  24000
#define CHIME_MAX   (CHIME_RATE * 2)          /* longest sound, in samples */
#define CHIME_COUNT 3                         /* 0..2 alarms; CHIME_COUNT = volume blip */
size_t chime_render(int which, int16_t *out); /* out holds CHIME_MAX; returns length */
#endif
