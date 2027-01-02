/* H.264 stream (start codes) + wav samples in, MP4 out, through the same packet queue as on the device. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "mp4.h"
#include "voAAC.h"
#include "cmnMemory.h"
void *anastasia_host_alloc(size_t n) { return malloc(n); } void anastasia_host_worker_yield(void) {}
static uint8_t *load(const char *p, size_t *n) { FILE *f = fopen(p, "rb"); fseek(f, 0, 2); *n = ftell(f); rewind(f); uint8_t *d = malloc(*n + 8); fread(d, 1, *n, f); fclose(f); return d; }
int main(int c, char **v) {      /* in.h264 in.s16 poster.jpg out.mp4 w h */
    size_t n, an, pn; uint8_t *d = load(v[1], &n), *j = load(v[3], &pn); int16_t *a = (int16_t *)load(v[2], &an); an /= 2;
    VO_AUDIO_CODECAPI api; VO_MEM_OPERATOR mo = { cmnMemAlloc, cmnMemFree, cmnMemSet, cmnMemCopy, cmnMemCheck }; VO_CODEC_INIT_USERDATA ud = { VO_IMF_USERMEMOPERATOR, &mo }; VO_HANDLE h; voGetAACEncAPI(&api);
    mo.Alloc = cmnMemAlloc; mo.Copy = cmnMemCopy; mo.Free = cmnMemFree; mo.Set = cmnMemSet; mo.Check = cmnMemCheck; api.Init(&h, VO_AUDIO_CodingAAC, &ud); AACENC_PARAM p = { 0 }; p.sampleRate = 48000; p.bitRate = 64000; p.nChannels = 1; p.adtsUsed = 0; if (api.SetParam(h, VO_PID_AAC_ENCPARAM, &p)) return 2;
    pktq_t q = { malloc(700 * 1024 & ~15), 700 * 1024 & ~15 }; mp4_t *m = mp4_open(v[4], atoi(v[5]), atoi(v[6]), 48000, j, pn); size_t i = 0, ai = 0; uint32_t t = 12345, fr = 0; int bad = 0;
    while (i < n || q.used) {
        if (i < n) { size_t e = i + 4; int key = 0, vcl = 0; for (size_t k = i; k + 4 < n; k++) if (!d[k] && !d[k + 1] && d[k + 2] == 1) { int ty = d[k + 3] & 31; if (vcl && (ty == 7 || ty == 5 || ty == 1 || ty == 9)) { e = k; while (!d[e - 1]) e--; break; } if (ty == 5) key = 1; if (ty == 5 || ty == 1) vcl = 1; k += 3; } else e = n; if (!vcl) e = n;
            if (!pktq_put(&q, 0, key, t, d + i, e - i)) bad |= q.used < q.cap / 2; else { i = e; fr++; t += fr % 7 ? 3000 : 6000; } }
        while (ai + 1024 <= an && ai * 90000ull / 48000 < t - 12345) { VO_CODECBUFFER in = { (VO_PBYTE)(a + ai), 2048 }, out; VO_AUDIO_OUTPUTINFO oi; uint8_t b[2048]; out.Buffer = b; out.Length = sizeof(b); api.SetInputData(h, &in); if (api.GetOutputData(h, &out, &oi) == VO_ERR_NONE && !pktq_put(&q, 1, 0, 0, b, out.Length)) break; ai += 1024; }
        for (int k = rand() % 40; k > 0 && q.used; k--) { const pkt_t *x = pktq_peek(&q); bad |= !(x->kind ? mp4_audio(m, (void *)(x + 1), x->len) : mp4_video(m, (void *)(x + 1), x->len, x->t, x->key)); pktq_pop(&q); }
    }
    bad |= !mp4_close(m, 1798855200); int s; size_t g; uint8_t *z = mp4_poster(v[4], &g, &s); bad |= !z || g != pn || memcmp(z, j, pn); printf("%u pictures, %d s, %s\n", fr, s, bad ? "FAILED" : "ok"); return bad;
}
