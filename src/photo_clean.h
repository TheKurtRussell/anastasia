/* Picture quality: colour matrix within the chip's limits, and noise clean-up for stills. */
#pragma once
#include <stdbool.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
/* Make a colour matrix usable. The library multiplies its colour correction by the white balance;
 * in warm light that passes what the chip takes (limit), turns clipped highlights purple and
 * multiplies noise. Ease the correction back towards none, keeping the white balance, as far as
 * needed. gain: the sensor's amplification, 1 = bright light. */
void ccm_fit(float m[3][3], float limit, float gain);
/* Remove noise from an RGB565 picture in place; stronger with more gain, nothing in good light.
 * Colour speckle goes, edges stay. False if out of memory (picture unchanged). */
bool photo_clean(uint16_t *px, int w, int h, float gain);
#ifdef __cplusplus
}
#endif
