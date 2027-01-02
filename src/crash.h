/* Crash notes: see crash.cpp. */
#pragma once
#include <stddef.h>
void crash_begin(void);                         /* first thing in setup() */
void crash_step(const char *what);              /* what the camera is doing; also notes free memory */
void crash_describe_now(char *out, size_t len);
