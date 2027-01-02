#include <math.h>
#include <string.h>
#include "chime.h"

/* Add a decaying sine. Recursive oscillator: no sin() per sample, so a whole
 * alarm renders in a few milliseconds. */
static void ping(int16_t *out, size_t n, float at, float hz, float amp, float secs)
{
    size_t i0 = (size_t)(at * CHIME_RATE);
    float w = 6.2831853f * hz / CHIME_RATE, r = expf(-4.6f / (secs * CHIME_RATE));
    float a = 2 * r * cosf(w), b = -r * r, y1 = 0, y0 = amp * sinf(w);
    for (size_t i = i0 + 1; i < n; i++) {
        float v = out[i] + y0;
        out[i] = (int16_t)(v > 32000 ? 32000 : v < -32000 ? -32000 : v);
        float y = a * y0 + b * y1; y1 = y0; y0 = y;
    }
}

size_t chime_render(int which, int16_t *out)
{
    size_t n = CHIME_MAX;
    memset(out, 0, CHIME_MAX * sizeof(int16_t));
    if (which == 0) {                                   /* Chime: rising bells */
        static const float N[] = { 880.0f, 1108.7f, 1318.5f, 1760.0f };
        for (int i = 0; i < 4; i++) {
            ping(out, n, i * 0.17f, N[i],         13500, 0.85f);
            ping(out, n, i * 0.17f, N[i] * 2.0f,  5000, 0.45f);
            ping(out, n, i * 0.17f, N[i] * 3.01f, 1500, 0.20f);
        }
    } else if (which == 1) {                            /* Marimba */
        static const float N[] = { 784.0f, 1046.5f, 1318.5f, 1046.5f, 1568.0f, 1318.5f };
        for (int i = 0; i < 6; i++) {
            ping(out, n, i * 0.16f, N[i],        22000, 0.30f);
            ping(out, n, i * 0.16f, N[i] * 3.9f,  5000, 0.06f);
        }
    } else if (which == 2) {                            /* Digital: four beeps */
        for (int b = 0; b < 4; b++) {
            int len = CHIME_RATE * 8 / 100, ramp = CHIME_RATE / 200, s = (int)(b * 0.14f * CHIME_RATE);
            for (int i = 0; i < len; i++) {
                float e = i < ramp ? (float)i / ramp : i > len - ramp ? (float)(len - i) / ramp : 1;
                float p = 6.2831853f * 2048.0f * i / CHIME_RATE;
                out[s + i] = (int16_t)(e * (21000 * sinf(p) + 5000 * sinf(3 * p)));
            }
        }
        n = CHIME_RATE;
    } else {                                            /* Volume blip */
        n = CHIME_RATE / 4;
        ping(out, n, 0, 1046.5f, 16000, 0.15f);
        ping(out, n, 0, 2093.0f, 5000, 0.08f);
    }
    return n;
}
