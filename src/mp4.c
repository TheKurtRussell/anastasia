#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "mp4.h"
#include "music.h"                          /* anastasia_host_alloc, anastasia_host_worker_yield */

enum { BUF = 65536 };
typedef struct { uint32_t *v; uint32_t n, cap; } list_t;
typedef struct { list_t size, dur, chunk, per, key; uint32_t n; } track_t;         /* chunk: where; per: samples in it */
struct mp4 {
    int fd, w, h, rate; bool bad; uint8_t *buf; uint32_t fill, pos, mdat, secs_at;
    track_t t[2]; int last; uint32_t prev; uint8_t sps[64], pps[32]; int nsps, npps; uint32_t first;
};
static const uint8_t UUID[16] = { 'A', 'n', 'a', 's', 't', 'a', 's', 'i', 'a', 'P', 'o', 's', 't', 'e', 'r', '1' };

static bool add(list_t *l, uint32_t x)
{
    if (l->n == l->cap) { uint32_t c = l->cap ? l->cap * 2 : 1024; uint32_t *v = anastasia_host_alloc((size_t)c * 4); if (!v) return false; if (l->v) memcpy(v, l->v, (size_t)l->n * 4); free(l->v); l->v = v; l->cap = c; }
    l->v[l->n++] = x; return true;
}
static void flush(mp4_t *m)
{
    for (uint32_t o = 0; o < m->fill && !m->bad; ) { uint32_t c = m->fill - o > 32768 ? 32768 : m->fill - o; if (write(m->fd, m->buf + o, c) != (ssize_t)c) m->bad = true; o += c; anastasia_host_worker_yield(); }
    m->fill = 0;
}
static void put(mp4_t *m, const void *d, size_t n)
{
    const uint8_t *s = d; m->pos += (uint32_t)n;
    while (n) { size_t c = BUF - m->fill; if (c > n) c = n; memcpy(m->buf + m->fill, s, c); m->fill += (uint32_t)c; s += c; n -= c; if (m->fill == BUF) flush(m); }
}
static void be(uint8_t *p, uint32_t v) { p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16); p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v; }
static void put4(mp4_t *m, uint32_t v) { uint8_t b[4]; be(b, v); put(m, b, 4); }

mp4_t *mp4_open(const char *path, int w, int h, int rate, const uint8_t *poster, size_t pn)
{
    mp4_t *m = calloc(1, sizeof(*m)); if (!m) return NULL;
    m->w = w; m->h = h; m->rate = rate; m->last = -1; m->buf = malloc(BUF); if (!m->buf) m->buf = anastasia_host_alloc(BUF);
    m->fd = m->buf ? open(path, O_RDWR | O_CREAT | O_TRUNC, 0666) : -1;
    if (m->fd < 0) { free(m->buf); free(m); return NULL; }
    put4(m, 28); put(m, "ftypisom\0\0\2\0isomavc1mp42" , 24);
    put4(m, (uint32_t)(28 + pn)); put(m, "uuid", 4); put(m, UUID, 16); m->secs_at = m->pos; put4(m, 0); put(m, poster, pn);
    m->mdat = m->pos; put4(m, 0); put(m, "mdat", 4);
    return m;
}
uint32_t mp4_bytes(const mp4_t *m) { return m->pos; }
static bool sample(mp4_t *m, int k, uint32_t at, uint32_t n)
{
    track_t *t = &m->t[k]; bool ok = add(&t->size, n); t->n++;
    if (m->last != k) { ok = ok && add(&t->chunk, at) && add(&t->per, 1); m->last = k; } else t->per.v[t->per.n - 1]++;
    if (!ok) m->bad = true;
    return ok;
}
/* Next start code at or after p: returns where it begins, and where the data after it begins. */
static const uint8_t *next_nal(const uint8_t *p, const uint8_t *e, const uint8_t **body)
{
    for (; p + 3 <= e; p++) { p = memchr(p, 0, (size_t)(e - p)); if (!p || p + 3 > e) break; if (!p[1] && p[2] == 1) { *body = p + 3; return p; } }
    *body = e; return e;
}
bool mp4_video(mp4_t *m, const uint8_t *d, size_t n, uint32_t t, bool key)
{
    if (m->bad) return false;
    const uint8_t *e = d + n, *p, *q; uint32_t at = m->pos; next_nal(d, e, &p);
    while (p < e) {
        const uint8_t *nb, *z = next_nal(p, e, &nb); q = z; while (q > p && !q[-1]) q--;                /* zeros before the next start code */
        const uint32_t len = (uint32_t)(q - p); const int ty = len ? p[0] & 31 : 9;
        if (ty == 7) { if (!m->nsps && len <= sizeof(m->sps)) { memcpy(m->sps, p, len); m->nsps = (int)len; } }
        else if (ty == 8) { if (!m->npps && len <= sizeof(m->pps)) { memcpy(m->pps, p, len); m->npps = (int)len; } }
        else if (ty != 9) { put4(m, len); put(m, p, len); }
        p = nb;
    }
    if (m->pos == at) return true;
    track_t *v = &m->t[0];
    if (!v->n) m->first = t; else if (!add(&v->dur, t - m->prev)) m->bad = true;
    m->prev = t; if (key && !add(&v->key, v->n + 1)) m->bad = true;
    return sample(m, 0, at, m->pos - at) && !m->bad;
}
bool mp4_audio(mp4_t *m, const uint8_t *d, size_t n) { if (m->bad) return false; const uint32_t at = m->pos; put(m, d, n); return sample(m, 1, at, (uint32_t)n) && !m->bad; }

/* ---- the index ----------------------------------------------------------- */
typedef struct { uint8_t *b; uint32_t n; } out_t;
static void o1(out_t *o, int v) { o->b[o->n++] = (uint8_t)v; } static void o2(out_t *o, int v) { o1(o, v >> 8); o1(o, v); } static void o4(out_t *o, uint32_t v) { be(o->b + o->n, v); o->n += 4; }
static void ob(out_t *o, const void *d, int n) { memcpy(o->b + o->n, d, (size_t)n); o->n += (uint32_t)n; } static void oz(out_t *o, int n) { memset(o->b + o->n, 0, (size_t)n); o->n += (uint32_t)n; }
static uint32_t box(out_t *o, const char *ty) { uint32_t a = o->n; o4(o, 0); ob(o, ty, 4); return a; } static void end(out_t *o, uint32_t a) { be(o->b + a, o->n - a); }
static void matrix(out_t *o) { static const uint32_t M[9] = { 0x10000, 0, 0, 0, 0x10000, 0, 0, 0, 0x40000000 }; for (int i = 0; i < 9; i++) o4(o, M[i]); }
static void track(mp4_t *m, out_t *o, int k, uint32_t made, uint32_t scale, uint32_t dur, uint32_t ms)
{
    track_t *t = &m->t[k]; uint32_t a = box(o, "trak"), b = box(o, "tkhd"), c, d, e;
    o4(o, 3); o4(o, made); o4(o, made); o4(o, (uint32_t)k + 1); o4(o, 0); o4(o, ms); oz(o, 8); o2(o, 0); o2(o, 0); o2(o, k ? 0x100 : 0); o2(o, 0); matrix(o); o4(o, k ? 0 : (uint32_t)m->w << 16); o4(o, k ? 0 : (uint32_t)m->h << 16); end(o, b);
    if (k) { b = box(o, "edts"); c = box(o, "elst"); o4(o, 0); o4(o, 1); o4(o, ms); { const uint32_t skip = 2048 + (uint32_t)((uint64_t)m->first * scale / 90000); o4(o, skip < dur ? skip : 0); } o4(o, 0x10000); end(o, c); end(o, b); }   /* the sound encoder's start-up delay, and sound from before the first picture */
    b = box(o, "mdia"); c = box(o, "mdhd"); o4(o, 0); o4(o, made); o4(o, made); o4(o, scale); o4(o, dur); o2(o, 0x55C4); o2(o, 0); end(o, c);
    c = box(o, "hdlr"); oz(o, 8); ob(o, k ? "soun" : "vide", 4); oz(o, 12); ob(o, "Tab5", 5); end(o, c);
    c = box(o, "minf"); if (k) { d = box(o, "smhd"); oz(o, 8); } else { d = box(o, "vmhd"); o4(o, 1); oz(o, 8); } end(o, d);
    d = box(o, "dinf"); e = box(o, "dref"); o4(o, 0); o4(o, 1); o4(o, 12); ob(o, "url ", 4); o4(o, 1); end(o, e); end(o, d);
    d = box(o, "stbl"); e = box(o, "stsd"); o4(o, 0); o4(o, 1);
    if (!k) {
        uint32_t f = box(o, "avc1"), g; oz(o, 6); o2(o, 1); oz(o, 16); o2(o, m->w); o2(o, m->h); o4(o, 0x480000); o4(o, 0x480000); o4(o, 0); o2(o, 1); oz(o, 32); o2(o, 24); o2(o, -1);
        g = box(o, "avcC"); o1(o, 1); ob(o, m->sps + 1, 3); o1(o, 0xFF); o1(o, 0xE1); o2(o, m->nsps); ob(o, m->sps, m->nsps); o1(o, 1); o2(o, m->npps); ob(o, m->pps, m->npps); end(o, g);
        g = box(o, "colr"); ob(o, "nclx", 4); o2(o, 1); o2(o, 1); o2(o, 1); o1(o, 0); end(o, g); end(o, f);      /* BT.709, TV range */
    } else {
        static const int R[] = { 96000, 88200, 64000, 48000, 44100, 32000, 24000, 22050, 16000 }; int r = 0; while (r < 8 && R[r] != m->rate) r++;
        uint32_t f = box(o, "mp4a"), g; oz(o, 6); o2(o, 1); oz(o, 8); o2(o, 1); o2(o, 16); o4(o, 0); o4(o, (uint32_t)m->rate << 16);
        g = box(o, "esds"); o4(o, 0); o1(o, 3); o1(o, 25); o2(o, 2); o1(o, 0); o1(o, 4); o1(o, 17); o1(o, 0x40); o1(o, 0x15); o1(o, 0); o2(o, 1536); o4(o, 64000); o4(o, 64000);
        o1(o, 5); o1(o, 2); o2(o, 2 << 11 | r << 7 | 1 << 3); o1(o, 6); o1(o, 1); o1(o, 2); end(o, g); end(o, f);
    }
    end(o, e);
    e = box(o, "stts"); o4(o, 0); uint32_t at = o->n, runs = 0; o4(o, 0);
    if (k) { o4(o, t->n); o4(o, 1024); runs = 1; }
    else for (uint32_t i = 0; i < t->n; ) { uint32_t v = t->dur.n ? t->dur.v[i < t->dur.n ? i : t->dur.n - 1] : 3000, j = i + 1; while (j < t->n && (j < t->dur.n ? t->dur.v[j] : t->dur.v[t->dur.n - 1]) == v) j++; o4(o, j - i); o4(o, v); runs++; i = j; }
    be(o->b + at, runs); end(o, e);
    if (!k) { e = box(o, "stss"); o4(o, 0); o4(o, t->key.n); for (uint32_t i = 0; i < t->key.n; i++) o4(o, t->key.v[i]); end(o, e); }
    e = box(o, "stsc"); o4(o, 0); at = o->n; o4(o, 0); runs = 0;
    for (uint32_t i = 0; i < t->per.n; i++) if (!i || t->per.v[i] != t->per.v[i - 1]) { o4(o, i + 1); o4(o, t->per.v[i]); o4(o, 1); runs++; }
    be(o->b + at, runs); end(o, e);
    e = box(o, "stsz"); o4(o, 0); o4(o, 0); o4(o, t->n); for (uint32_t i = 0; i < t->n; i++) o4(o, t->size.v[i]); end(o, e);
    e = box(o, "stco"); o4(o, 0); o4(o, t->chunk.n); for (uint32_t i = 0; i < t->chunk.n; i++) o4(o, t->chunk.v[i]); end(o, e);
    end(o, d); end(o, c); end(o, b); end(o, a);
}
bool mp4_close(mp4_t *m, time_t when)
{
    const uint32_t end_at = m->pos, made = (uint32_t)(when + 2082844800ll); uint32_t nv = m->t[0].n, na = m->t[1].n, vd = 0; bool ok = nv && m->nsps && m->npps && !m->bad;
    if (ok) {
        vd = m->prev - m->first + (m->t[0].dur.n ? m->t[0].dur.v[m->t[0].dur.n - 1] : 3000); const uint32_t vms = vd / 90, ad = na * 1024, ams = (uint32_t)((uint64_t)ad * 1000 / (uint32_t)m->rate);
        out_t o = { anastasia_host_alloc(8192 + (size_t)nv * 20 + (size_t)na * 12 + ((size_t)m->t[0].chunk.n + m->t[1].chunk.n) * 20), 0 };
        if (o.b) {
            uint32_t a = box(&o, "moov"), b = box(&o, "mvhd"); o4(&o, 0); o4(&o, made); o4(&o, made); o4(&o, 1000); o4(&o, vms); o4(&o, 0x10000); o2(&o, 0x100); oz(&o, 10); matrix(&o); oz(&o, 24); o4(&o, 3); end(&o, b);
            track(m, &o, 0, made, 90000, vd, vms); if (na) track(m, &o, 1, made, (uint32_t)m->rate, ad, ams < vms ? ams : vms); end(&o, a);
            put(m, o.b, o.n); free(o.b);
        } else ok = false;
    }
    flush(m);
    uint8_t b[4]; be(b, end_at - m->mdat); if (ok && (lseek(m->fd, (off_t)m->mdat, SEEK_SET) < 0 || write(m->fd, b, 4) != 4)) ok = false;
    be(b, (vd + 45000) / 90000); if (ok && (lseek(m->fd, (off_t)m->secs_at, SEEK_SET) < 0 || write(m->fd, b, 4) != 4)) ok = false;
    ok = ok && !m->bad; if (close(m->fd)) ok = false;
    for (int k = 0; k < 2; k++) { track_t *t = &m->t[k]; free(t->size.v); free(t->dur.v); free(t->chunk.v); free(t->per.v); free(t->key.v); }
    free(m->buf); free(m);
    return ok;
}
uint8_t *mp4_poster(const char *path, size_t *n, int *secs)
{
    uint8_t h[56], *d = NULL; int f = open(path, O_RDONLY); *n = 0; *secs = -1; if (f < 0) return NULL;
    if (read(f, h, 56) == 56 && !memcmp(h + 4, "ftyp", 4) && !memcmp(h + 32, "uuid", 4) && !memcmp(h + 36, UUID, 16)) {
        const uint32_t len = ((uint32_t)h[28] << 24 | h[29] << 16 | h[30] << 8 | h[31]); *secs = (int)((uint32_t)h[52] << 24 | h[53] << 16 | h[54] << 8 | h[55]);
        if (len > 28 && len < 2000000 && (d = anastasia_host_alloc(len - 28))) { uint32_t g = 0; int r = 1; while (g < len - 28 && (r = (int)read(f, d + g, len - 28 - g > 32768 ? 32768 : len - 28 - g)) > 0) g += (uint32_t)r; if (g == len - 28) *n = g; else { free(d); d = NULL; } }
    }
    close(f); return d;
}

/* ---- packets ------------------------------------------------------------- */
enum { SKIP = 255 };
bool pktq_put(pktq_t *q, int kind, bool key, uint32_t t, const void *d, uint32_t n)
{
    const uint32_t need = (16 + n + 15) & ~15u; uint32_t tail = q->cap - q->w, pad = need > tail ? tail : 0;      /* a packet never wraps around */
    if (need > q->cap || q->used + pad + need > q->cap) return false;
    if (pad) { ((pkt_t *)(void *)(q->b + q->w))->kind = SKIP; q->used += pad; q->w = 0; }
    pkt_t *p = (pkt_t *)(void *)(q->b + q->w); p->len = n; p->t = t; p->kind = (uint8_t)kind; p->key = key; memcpy(p + 1, d, n);
    q->w = (q->w + need) % q->cap; q->used += need;
    return true;
}
const pkt_t *pktq_peek(pktq_t *q)
{
    if (!q->used) return NULL;
    const pkt_t *p = (const pkt_t *)(const void *)(q->b + q->r);
    if (p->kind == SKIP) { q->used -= q->cap - q->r; q->r = 0; p = (const pkt_t *)(const void *)q->b; }
    return p;
}
void pktq_pop(pktq_t *q) { const pkt_t *p = pktq_peek(q); if (!p) return; const uint32_t need = (16 + p->len + 15) & ~15u; q->r = (q->r + need) % q->cap; q->used -= need; }
