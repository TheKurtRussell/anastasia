#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "ccm_fit.h"
int main(void) {
    int bad = 0; float a[3][3] = { { 1.9f, -.4f, -.5f }, { -.3f, 1.6f, -.3f }, { .1f, -.8f, 3.9f } }, b[3][3]; memcpy(b, a, sizeof(a));
    ccm_fit(b, 3.99f); bad |= memcmp(a, b, sizeof(a)) != 0;                                  /* ordinary light: untouched */
    a[2][2] = 7.2998f; memcpy(b, a, sizeof(a)); ccm_fit(b, 3.99f); bad |= b[2][2] != 3.99f || fabsf(b[0][0] - 1.9f * .75f) > 1e-5f;   /* the value from the Tab5 */
    a[2][2] = 4.6f; memcpy(b, a, sizeof(a)); ccm_fit(b, 3.99f); bad |= fabsf(b[2][2] / b[0][0] - 4.6f / 1.9f) > 1e-4f;                  /* a little over: same colours */
    for (int k = 0; k < 200000; k++) { for (int i = 0; i < 9; i++) a[i / 3][i % 3] = k % 50 ? (rand() % 4000 - 2000) / 100.0f : i == k % 9 ? NAN : INFINITY;
        ccm_fit(a, 3.99f); for (int i = 0; i < 9; i++) bad |= !(fabsf(a[i / 3][i % 3]) <= 4.0f); }
    puts(bad ? "colour limits: FAILED" : "colour limits: ALL PASS"); return bad;
}
