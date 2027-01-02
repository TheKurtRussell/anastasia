/* One place in the file device table for both camera devices: see video_slot.c. */
#pragma once
#include "esp_err.h"
#ifdef __cplusplus
extern "C" {
#endif
esp_err_t video_slot_begin(void);
#ifdef __cplusplus
}
#endif
