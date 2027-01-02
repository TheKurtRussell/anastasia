/* Colour matrix and noise clean-up. With a file argument: clean a picture (w h gain in out, raw RGB565). */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "photo_clean.h"
void *anastasia_host_alloc(size_t n) { return malloc(n); } void anastasia_host_worker_yield(void) {}
static int bad; 
#define OK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); bad++; } } while (0)
/* the library's own tables for this sensor, and the white balance that goes with each light */
static const struct { int k; float r, b, c[9]; } L[] = {
  { 2292, 1.14f, 3.44f, { 2.3384, -.0453, -1.2931, -.7008, 2.0795, -.3787, -.7768, -2.7677, 4.5445 } }, { 2780, 1.38f, 2.41f, { 2.3862, -.2663, -1.1199, -.6061, 2.0379, -.4318, -.3462, -1.5729, 2.919 } },
  { 3055, 1.52f, 2.17f, { 2.3647, -.407, -.9577, -.5832, 1.9531, -.3699, -.2728, -1.3316, 2.6043 } }, { 4193, 2.0f, 1.77f, { 2.0841, -.762, -.3221, -.4528, 1.671, -.2181, -.3583, -.5935, 1.9518 } }, { 5040, 2.3f, 1.63f, { 2.0601, -.7831, -.277, -.4029, 1.629, -.2261, -.3123, -.5083, 1.8205 } } };
static float R1(void) { return rand() / (float)RAND_MAX; } static float G1(void) { return R1() + R1() + R1() + R1() - 2; }
int main(int ac, char **av) {
    if (ac == 6) { int w = atoi(av[1]), h = atoi(av[2]); uint16_t *p = malloc(w * h * 2); FILE *f = fopen(av[4], "rb"); fread(p, 2, w * h, f); fclose(f); photo_clean(p, w, h, atof(av[3])); f = fopen(av[5], "wb"); fwrite(p, 2, w * h, f); return 0; }
    for (int l = 0; l < 5; l++) for (float g = 1; g <= 64; g *= 2) { float m[3][3], o[3][3]; const float d[3] = { L[l].r, 1, L[l].b };
        for (int i = 0; i < 9; i++) m[i / 3][i % 3] = L[l].c[i] * d[i % 3]; memcpy(o, m, sizeof(m)); ccm_fit(m, 3.99f, g); float noise = 0, was = 0;
        for (int i = 0; i < 3; i++) { float white = m[i][0] / d[0] + m[i][1] / d[1] + m[i][2] / d[2], burnt = m[i][0] + m[i][1] + m[i][2]; OK(fabsf(white - 1) < .02f); OK(burnt > .39f);
            for (int j = 0; j < 3; j++) { OK(fabsf(m[i][j]) <= 3.991f); noise += m[i][j] * m[i][j]; was += o[i][j] * o[i][j]; } }
        OK(noise <= was * 1.001f); if (l == 4 && g <= 4) for (int i = 0; i < 9; i++) OK(fabsf(m[i / 3][i % 3] - o[i / 3][i % 3]) < .8f); if (g == 16) printf("  %d K: blue %.1f -> %.1f, noise x%.2f\n", L[l].k, o[2][2], m[2][2], sqrtf(noise / was)); }
    for (int k = 0; k < 200000; k++) { float a[3][3]; for (int i = 0; i < 9; i++) a[i / 3][i % 3] = k % 50 ? (rand() % 4000 - 2000) / 100.0f : i == k % 9 ? NAN : INFINITY; ccm_fit(a, 3.99f, 1 + k % 70); for (int i = 0; i < 9; i++) OK(fabsf(a[i / 3][i % 3]) <= 3.991f); }
    /* two flat halves with an edge, plus heavy noise */
    for (int t = 0; t < 2; t++) { int w = t ? 720 : 1280, h = t ? 1280 : 720; uint16_t *p = malloc(w * h * 2), *q = malloc(w * h * 2); double e[2] = { 0 }; static const float K[2][3] = { { 200, 140, 100 }, { 60, 70, 110 } };
        for (int i = 0; i < w * h; i++) { const float *c = K[i % w >= w / 2]; int v[3]; for (int k = 0; k < 3; k++) { v[k] = c[k] + 40 * G1(); v[k] = v[k] < 0 ? 0 : v[k] > 255 ? 255 : v[k]; } p[i] = v[0] >> 3 << 11 | v[1] >> 2 << 5 | v[2] >> 3; }
        memcpy(q, p, w * h * 2); OK(photo_clean(q, w, h, 1)); OK(!memcmp(p, q, w * h * 2)); OK(photo_clean(q, w, h, 32));
        for (int s = 0; s < 2; s++) { const uint16_t *a = s ? q : p; for (int i = 0; i < w * h; i++) { if (abs(i % w - w / 2) < 12) continue; const float *c = K[i % w >= w / 2]; float r = ((a[i] >> 11) * 8 + 4) - c[0], b = ((a[i] & 31) * 8 + 4) - c[2]; e[s] += r * r + b * b; } e[s] = sqrt(e[s] / w / h / 2); }
        printf("  noise %.1f -> %.1f\n", e[0], e[1]); OK(e[1] < e[0] * .55); int a = 0, b = 0; for (int y = 0; y < h; y++) { a += q[y * w + w / 2 - 3] >> 11; b += q[y * w + w / 2 + 3] >> 11; } OK(a - b > h * 13);      /* the edge is still sharp */ free(p); free(q); }
    puts(bad ? "picture quality: FAILED" : "picture quality: ALL PASS"); return bad != 0;
}
