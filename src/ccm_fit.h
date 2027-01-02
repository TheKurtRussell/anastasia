/*
 * Bring a colour matrix within what the chip accepts. In dim, warm light the
 * camera library asks for a blue gain of 7 and more; the limit is 4. Dimming
 * the whole picture a little keeps the colours true; what's still too much
 * after that is cut off, which leaves such scenes slightly warm.
 */
#pragma once
#include <math.h>
static inline void ccm_fit(float m[3][3], float limit)
{
    float top = 0;
    for (int i = 0; i < 9; i++) { float *v = &m[i / 3][i % 3]; if (!isfinite(*v)) *v = i % 4 ? 0.0f : 1.0f; if (fabsf(*v) > top) top = fabsf(*v); }
    if (top <= limit) return;
    const float s = fmaxf(limit / top, 0.75f);
    for (int i = 0; i < 9; i++) m[i / 3][i % 3] = fmaxf(-limit, fminf(limit, m[i / 3][i % 3] * s));
}
