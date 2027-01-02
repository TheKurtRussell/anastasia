#include <math.h>
#include <stdlib.h>
#include <string.h>
#include "photo_clean.h"
#include "music.h"                /* anastasia_host_alloc */

void ccm_fit(float m[3][3], float limit, float gain)
{
    for (int i = 0; i < 9; i++) if (!isfinite(m[i / 3][i % 3])) m[i / 3][i % 3] = i % 4 ? 0.0f : 1.0f;
    /* m = C * diag(d), and each row of C adds up to 1 (white stays white). So m * (1/d) = (1,1,1): solve for d. */
    const float (*a)[3] = (const float (*)[3])m; float d[3]; bool ok = true;
    const float det = a[0][0] * (a[1][1] * a[2][2] - a[1][2] * a[2][1]) - a[0][1] * (a[1][0] * a[2][2] - a[1][2] * a[2][0]) + a[0][2] * (a[1][0] * a[2][1] - a[1][1] * a[2][0]);
    for (int k = 0; k < 3; k++) {
        float t[3][3]; memcpy(t, m, sizeof(t)); for (int i = 0; i < 3; i++) t[i][k] = 1.0f;
        const float x = (t[0][0] * (t[1][1] * t[2][2] - t[1][2] * t[2][1]) - t[0][1] * (t[1][0] * t[2][2] - t[1][2] * t[2][0]) + t[0][2] * (t[1][0] * t[2][1] - t[1][1] * t[2][0]));
        d[k] = det / x; if (!(fabsf(x) > 1e-6f) || !(d[k] >= 0.3f && d[k] <= limit)) ok = false;
    }
    if (ok) {
        /* s: how much of the correction to keep. Less when noisy... */
        float s = gain <= 4 ? 1.0f : gain >= 32 ? 0.5f : 1.0f - 0.5f * log2f(gain / 4) / 3;
        /* ...and never so much that a burnt-out spot loses a whole colour. */
        for (int i = 0; i < 3; i++) { const float sum = a[i][0] + a[i][1] + a[i][2], keep = 0.4f * fminf(d[i], 1.0f); if (sum < keep) s = fminf(s, (d[i] - keep) / (d[i] - sum)); }
        for (int i = 0; i < 3; i++) {
            float si = s;
            for (int j = 0; j < 3; j++) { const float id = i == j ? d[i] : 0, v = fabsf(m[i][j]); if (v > limit && v > id) si = fminf(si, (limit - id) / (v - id)); }
            for (int j = 0; j < 3; j++) m[i][j] = si * m[i][j] + (i == j ? (1 - si) * d[i] : 0);
        }
    }
    for (int i = 0; i < 9; i++) m[i / 3][i % 3] = fmaxf(-limit, fminf(limit, m[i / 3][i % 3]));
}

/* Brightness: each pixel moves towards its 5x5 surroundings' mean, the more the
 * flatter they are. Colour: a guided filter at quarter size, steered by the
 * cleaned brightness, so colour follows edges but speckle inside is averaged. */
enum { D = 4, R = 2 };
static inline int lum(uint16_t c) { return (77 * ((c >> 11) * 527 + 23 >> 6) + 150 * ((c >> 5 & 63) * 259 + 33 >> 6) + 29 * ((c & 31) * 527 + 23 >> 6)) >> 8; }
static void box(const float *s, float *o, int w, int h, int r, float *tmp)
{
    for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) { float t = 0; for (int k = -r; k <= r; k++) { int q = x + k; t += s[y * w + (q < 0 ? 0 : q >= w ? w - 1 : q)]; } tmp[y * w + x] = t; }
    const float n = 1.0f / (float)((2 * r + 1) * (2 * r + 1));
    for (int y = 0; y < h; y++) { float *q = o + y * w; memset(q, 0, (size_t)w * 4); for (int k = -r; k <= r; k++) { int z = y + k; const float *p = tmp + (z < 0 ? 0 : z >= h ? h - 1 : z) * w; for (int x = 0; x < w; x++) q[x] += p[x]; } for (int x = 0; x < w; x++) q[x] *= n; }
}
static inline int clamp(int v, int top) { return v < 0 ? 0 : v > top ? top : v; }
bool photo_clean(uint16_t *px, int w, int h, float gain)
{
    float st = gain <= 2 ? 0 : log2f(gain / 2) / 3; if (st > 1.2f) st = 1.2f;
    if (st < 0.05f) return true;
    const int cw = w / D, ch = h / D, cn = cw * ch; const float el = 120 * st, ec = 400 * st;
    uint8_t *Y = anastasia_host_alloc((size_t)w * (size_t)h);
    float *f = anastasia_host_alloc((size_t)cn * 4 * 12); uint8_t *ring = malloc((size_t)w * 5); int32_t *cs = malloc((size_t)w * 8);
    bool ok = Y && f && ring && cs;
    if (ok) {
        /* brightness */
        int32_t *c1 = cs, *c2 = cs + w; memset(cs, 0, (size_t)w * 8);
        for (int k = -R; k <= R; k++) { int y = clamp(k, h - 1); uint8_t *r = ring + (k + 5) % 5 * w; for (int x = 0; x < w; x++) { r[x] = (uint8_t)lum(px[y * w + x]); c1[x] += r[x]; c2[x] += r[x] * r[x]; } }
        const int32_t e = (int32_t)(el * 625);
        for (int y = 0; y < h; y++) {
            const uint8_t *me = ring + y % 5 * w; uint8_t *o = Y + y * w; int32_t a = 0, b = 0;
            for (int k = -R; k <= R; k++) { int q = clamp(k, w - 1); a += c1[q]; b += c2[q]; }
            for (int x = 0; x < w; x++) {
                const int32_t var = 25 * b - a * a;                                              /* variance x 625 */
                const int32_t q = (int32_t)(((int64_t)var << 12) / (var + e));
                const int32_t v = a * 256 / 25 + (((me[x] * 256 - a * 256 / 25) * q) >> 12);
                o[x] = (uint8_t)clamp((v + 128) >> 8, 255);
                const int in = clamp(x + R + 1, w - 1), out = clamp(x - R, w - 1); a += c1[in] - c1[out]; b += c2[in] - c2[out];
            }
            uint8_t *r = ring + (y + R + 1) % 5 * w; const uint16_t *s = px + clamp(y + R + 1, h - 1) * w;   /* oldest row leaves, next comes in */
            for (int x = 0; x < w; x++) { c1[x] -= r[x]; c2[x] -= r[x] * r[x]; r[x] = (uint8_t)lum(s[x]); c1[x] += r[x]; c2[x] += r[x] * r[x]; }
        }
        /* colour */
        float *I = f, *C = f + cn, *mI = f + 3 * cn, *var = f + 4 * cn, *mp = f + 5 * cn, *t = f + 6 * cn, *tmp = f + 7 * cn, *A = f + 8 * cn, *B = f + 10 * cn;
        for (int y = 0; y < ch; y++) for (int x = 0; x < cw; x++) {
            int i = 0, r = 0, b = 0, l = 0;
            for (int v = 0; v < D; v++) for (int u = 0; u < D; u++) { const int p = (y * D + v) * w + x * D + u; const uint16_t c = px[p]; i += Y[p]; l += lum(c); r += ((c >> 11) * 527 + 23) >> 6; b += ((c & 31) * 527 + 23) >> 6; }
            I[y * cw + x] = (float)i / (D * D); C[y * cw + x] = (float)(b - l) / (D * D); C[cn + y * cw + x] = (float)(r - l) / (D * D);
        }
        box(I, mI, cw, ch, R, tmp);
        for (int i = 0; i < cn; i++) t[i] = I[i] * I[i];
        box(t, var, cw, ch, R, tmp); for (int i = 0; i < cn; i++) var[i] -= mI[i] * mI[i];
        for (int c = 0; c < 2; c++) {
            const float *P = C + c * cn; float *ac = A + c * cn, *bc = B + c * cn;
            box(P, mp, cw, ch, R, tmp); for (int i = 0; i < cn; i++) t[i] = I[i] * P[i];
            box(t, ac, cw, ch, R, tmp);
            for (int i = 0; i < cn; i++) { const float k = (ac[i] - mI[i] * mp[i]) / (var[i] + ec); t[i] = k; bc[i] = mp[i] - k * mI[i]; }
            box(t, ac, cw, ch, R, tmp); memcpy(t, bc, (size_t)cn * 4); box(t, bc, cw, ch, R, tmp);
        }
        /* put together; the faint pattern hides the steps of 16-bit colour */
        static const int8_t BAY[4][4] = { { -8, 0, -6, 2 }, { 4, -4, 6, -2 }, { -5, 3, -7, 1 }, { 7, -1, 5, -3 } };
        for (int y = 0; y < h; y++) {
            float fy = ((float)y + 0.5f) / D - 0.5f; if (fy < 0) fy = 0; int y0 = (int)fy; if (y0 > ch - 2) y0 = ch - 2; fy -= (float)y0; if (fy > 1) fy = 1;
            for (int x0 = -1; x0 < cw; x0++) {                                                   /* between cell centres x0 and x0+1 */
                const int p = clamp(x0, cw - 1), q = clamp(x0 + 1, cw - 1); float e0[4], e1[4];
                const float *S[4] = { A, B, A + cn, B + cn };
                for (int k = 0; k < 4; k++) { const float *s = S[k] + y0 * cw; e0[k] = s[p] + (s[p + cw] - s[p]) * fy; e1[k] = s[q] + (s[q + cw] - s[q]) * fy; }
                for (int u = 0; u < D; u++) {
                    const int x = x0 * D + D / 2 + u; if (x < 0 || x >= w) continue;
                    const float g = ((float)u + 0.5f) / D; const int yy = Y[y * w + x];
                    const int db = (int)lrintf((e0[0] + (e1[0] - e0[0]) * g) * (float)yy + e0[1] + (e1[1] - e0[1]) * g), dr = (int)lrintf((e0[2] + (e1[2] - e0[2]) * g) * (float)yy + e0[3] + (e1[3] - e0[3]) * g);
                    const int n = BAY[y & 3][x & 3], rr = yy + dr, bb = yy + db, gg = yy - ((77 * dr + 29 * db) * 437 >> 16);
                    px[y * w + x] = (uint16_t)(clamp(rr + n / 2 + 4, 255) >> 3 << 11 | clamp(gg + n / 4 + 2, 255) >> 2 << 5 | clamp(bb + n / 2 + 4, 255) >> 3);
                }
            }
            if (!(y & 15)) anastasia_host_worker_yield();
        }
    }
    free(Y); free(f); free(ring); free(cs);
    return ok;
}
