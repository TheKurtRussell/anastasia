#include <fcntl.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include "photos.h"
#include "files.h"
#include "music.h"              /* shared host hooks */
#include "organizer.h"
#include "mp4.h"

/* ---- JPEG / EXIF --------------------------------------------------------- */
static uint32_t rd(const uint8_t *p, int n, bool le) { uint32_t v = 0; for (int i = 0; i < n; i++) v |= (uint32_t)p[le ? i : n - 1 - i] << (8 * i); return v; }

typedef struct { int orient; const uint8_t *thumb; size_t thumb_len; } exif_t;
/* Every offset in the block is checked against its end: files can lie. */
static void exif_parse(const uint8_t *t, size_t n, exif_t *e)            /* t: TIFF header */
{
    if (n < 8) return;
    const bool le = t[0] == 'I'; uint32_t ifd = rd(t + 4, 4, le), toff = 0, tlen = 0;
    for (int k = 0; k < 2 && ifd && ifd <= n - 2; k++) {          /* not "ifd + 2 <= n": that can wrap */
        uint32_t c = rd(t + ifd, 2, le), p = ifd + 2;
        for (; c && p + 12 <= n; c--, p += 12) {
            uint32_t tag = rd(t + p, 2, le), type = rd(t + p + 2, 2, le), v = rd(t + p + 8, type == 3 ? 2 : 4, le);
            if (!k && tag == 0x0112 && v >= 1 && v <= 8) e->orient = (int)v;
            if (k && tag == 0x0201) toff = v;
            if (k && tag == 0x0202) tlen = v;
        }
        if (c || p + 4 > n) break;
        ifd = rd(t + p, 4, le);
    }
    if (toff && tlen > 100 && toff < n && tlen <= n - toff && t[toff] == 0xFF && t[toff + 1] == 0xD8) { e->thumb = t + toff; e->thumb_len = tlen; }
}
static bool jpeg_scan(const uint8_t *d, size_t n, int *w, int *h, bool *base, exif_t *e)
{
    if (e) memset(e, 0, sizeof(*e)), e->orient = 1;
    if (n < 4 || d[0] != 0xFF || d[1] != 0xD8) return false;
    for (size_t p = 2; p + 4 <= n; ) {
        if (d[p] != 0xFF) return false;
        int m = d[p + 1]; if (m == 0xFF) { p++; continue; }
        if (m == 0x01 || (m >= 0xD0 && m <= 0xD8)) { p += 2; continue; }
        size_t len = rd(d + p + 2, 2, false);
        if (len < 2 || p + 2 + len > n) return false;
        if (m == 0xE1 && e && len > 16 && !memcmp(d + p + 4, "Exif\0", 6)) exif_parse(d + p + 10, len - 8, e);
        if (m >= 0xC0 && m <= 0xCF && m != 0xC4 && m != 0xC8 && m != 0xCC) {
            if (len < 8) return false;
            *h = (int)rd(d + p + 5, 2, false); *w = (int)rd(d + p + 7, 2, false); *base = m == 0xC0;
            return *w > 0 && *h > 0;
        }
        if (m == 0xDA || m == 0xD9) return false;
        p += 2 + len;
    }
    return false;
}
bool photo_size(const uint8_t *d, size_t n, int *w, int *h, bool *base)
{
    if (n > 24 && !memcmp(d + 1, "PNG", 3)) { *w = (int)rd(d + 16, 4, false); *h = (int)rd(d + 20, 4, false); *base = false; return *w > 0 && *h > 0; }
    return jpeg_scan(d, n, w, h, base, NULL);
}
/* orient 3, 6 or 8 (mirrored variants are shown unmirrored): src sw x sh into dst */
static void turn(const uint16_t *s, int sw, int sh, uint16_t *d, int orient)
{
    for (int y = 0; y < sh; y++) for (int x = 0; x < sw; x++) {
        uint16_t v = s[y * sw + x];
        if (orient == 3) d[(sh - 1 - y) * sw + (sw - 1 - x)] = v;
        else if (orient == 6) d[x * sh + (sh - 1 - y)] = v;                /* 90 clockwise */
        else d[(sw - 1 - x) * sh + y] = v;                                 /* 90 counter-clockwise */
    }
}
static int orient_of(int o) { return o == 4 ? 3 : o == 5 ? 6 : o == 7 ? 8 : o == 2 ? 1 : o; }
static bool fit_turned(const uint8_t *d, size_t n, int w, int h, uint16_t *out, int orient)
{
    orient = orient_of(orient);
    if (orient < 3) return anastasia_host_image_fit(d, n, w, h, out);
    bool side = orient != 3; uint16_t *t = anastasia_host_alloc((size_t)w * (size_t)h * 2);
    bool ok = t && anastasia_host_image_fit(d, n, side ? h : w, side ? w : h, t);
    if (ok) turn(t, side ? h : w, side ? w : h, out, orient);
    free(t);
    return ok;
}
bool photo_fit(const uint8_t *d, size_t n, int w, int h, uint16_t *out)
{
    exif_t e = { 1, NULL, 0 }; int a, b; bool c;
    jpeg_scan(d, n, &a, &b, &c, &e);
    return fit_turned(d, n, w, h, out, e.orient);
}
/* Square thumbnail, filled edge to edge. Uses the small one cameras embed when there is one. */
static bool make_thumb(const uint8_t *d, size_t n, uint16_t *out, bool whole)
{
    exif_t e = { 1, NULL, 0 }; int w = 0, h = 0; bool c; const uint8_t *src = d; size_t len = n;
    bool got = jpeg_scan(d, n, &w, &h, &c, &e);
    if (e.thumb) { src = e.thumb; len = e.thumb_len; } else if (!whole) return false;
    if (!photo_size(src, len, &w, &h, &c)) { if (!got) return false; }
    const int T = PHOTO_THUMB; int tw = T, th = T;
    if (w > h) tw = (int)((long long)w * T / h); else th = (int)((long long)h * T / w);
    if (tw > 4 * T) tw = 4 * T;
    if (th > 4 * T) th = 4 * T;
    uint16_t *big = anastasia_host_alloc((size_t)tw * (size_t)th * 2), *sq = anastasia_host_alloc((size_t)T * T * 2);
    bool ok = big && sq && anastasia_host_image_fit(src, len, tw, th, big);
    if (ok) {
        for (int y = 0; y < T; y++) memcpy(sq + y * T, big + (y + (th - T) / 2) * tw + (tw - T) / 2, (size_t)T * 2);
        int o = orient_of(e.orient);
        if (o >= 3) turn(sq, T, T, out, o); else memcpy(out, sq, (size_t)T * T * 2);
    }
    free(big); free(sq);
    return ok;
}
void photo_scale(const uint16_t *s, int sw, int sh, int st, uint16_t *d, int dw, int dh, int ds)
{
    /* Four samples per output pixel: smooth enough, and quick from PSRAM. */
    for (int y = 0; y < dh; y++) {
        int y0 = (int)((4LL * y + 1) * sh / (4LL * dh)), y1 = (int)((4LL * y + 3) * sh / (4LL * dh));
        const uint16_t *a = s + (size_t)y0 * (size_t)st, *b = s + (size_t)y1 * (size_t)st; uint16_t *o = d + (size_t)y * (size_t)ds;
        uint32_t fx = (uint32_t)(((uint64_t)sw << 16) / (uint32_t)dw), p = fx / 4, q = fx / 4 * 3;
        for (int x = 0; x < dw; x++, p += fx, q += fx) {
            uint32_t m = a[p >> 16], n = a[q >> 16], u = b[p >> 16], v = b[q >> 16];
            uint32_t rb = (m & 0xF81F) + (n & 0xF81F) + (u & 0xF81F) + (v & 0xF81F) + 0x1002;
            uint32_t g = (m & 0x07E0) + (n & 0x07E0) + (u & 0x07E0) + (v & 0x07E0) + 0x40;
            o[x] = (uint16_t)(((rb >> 2) & 0xF81F) | ((g >> 2) & 0x07E0));
        }
    }
}

/* ---- list ---------------------------------------------------------------- */
static photo_t *s_ph[2]; static int s_n[2]; static atomic_int s_front, s_ver, s_state, s_saved, s_saving;
static atomic_bool s_load, s_sfail; static _Atomic uint32_t s_del;
static const char *s_root;

void photos_load(void) { if (s_state != PHOTOS_READY) s_state = PHOTOS_LOADING; s_load = true; }
void photos_status(photos_status_t *o)
{
    o->state = s_state; o->count = s_state == PHOTOS_READY || s_state == PHOTOS_LOADING ? s_n[s_front] : 0; o->version = s_ver;
    o->saving = s_saving; o->saved = s_saved; o->save_failed = s_sfail;
}
const photo_t *photos_at(int i) { int f = s_front; return i >= 0 && i < s_n[f] ? &s_ph[f][i] : NULL; }
static int find_id(uint32_t id) { int f = s_front; for (int i = 0; i < s_n[f]; i++) if (s_ph[f][i].id == id) return i; return -1; }
static uint32_t id_at(int i) { const photo_t *p = photos_at(i); return p ? p->id : 0; }

static int cmp_photo(const void *a, const void *b)
{
    const photo_t *x = a, *y = b;
    return x->when != y->when ? (x->when < y->when ? 1 : -1) : strcmp(y->path, x->path);
}
static bool is_pic(const char *n)
{
    const char *e = strrchr(n, '.');
    return e && (!strcasecmp(e, ".jpg") || !strcasecmp(e, ".jpeg") || !strcasecmp(e, ".png") || !strcasecmp(e, ".mp4"));
}
static bool is_vid(const char *n) { const char *e = strrchr(n, '.'); return e && !strcasecmp(e, ".mp4"); }
bool photos_is_video(int i) { const photo_t *p = photos_at(i); return p && is_vid(p->path); }
static void do_list(void)
{
    s_load = false;
    for (int i = 0; i < 2; i++) if (!s_ph[i]) s_ph[i] = anastasia_host_alloc(PHOTOS_MAX * sizeof(photo_t));
    static files_entry_t *ent; if (!ent) ent = anastasia_host_alloc(FILES_MAX * sizeof(*ent));
    s_root = s_ph[0] && s_ph[1] && ent ? anastasia_host_card_mount() : NULL;
    if (!s_root) { s_n[0] = s_n[1] = 0; s_state = PHOTOS_NO_CARD; s_ver++; return; }
    int b = !s_front, n = 0;
    for (int i = 0; i < s_n[b]; i++) free(s_ph[b][i].path);
    s_n[b] = 0;
    /* Folders still to look in, walked as a queue. */
    enum { Q = 128 }; char *q[Q]; int qn = 0;
    static const char *const START[] = { "DCIM", "Photos", "Pictures" };
    for (int i = 0; i < 3; i++) if ((q[qn] = malloc(300))) snprintf(q[qn++], 300, "%s/%s", s_root, START[i]);
    for (int k = 0; k < qn; k++) {
        bool more; int c = files_list(q[k], ent, &more);
        for (int i = 0; i < c; i++) {
            size_t len = strlen(q[k]) + strlen(ent[i].name) + 2;
            if (ent[i].dir) { if (qn < Q && len < 300 && (q[qn] = malloc(300))) snprintf(q[qn++], 300, "%s/%s", q[k], ent[i].name); continue; }
            if (!is_pic(ent[i].name) || ent[i].size < 64 || n >= PHOTOS_MAX) continue;
            char *p = anastasia_host_alloc(len); if (!p) break;
            snprintf(p, len, "%s/%s", q[k], ent[i].name);
            uint32_t id = 2166136261u; for (const char *s = p; *s; s++) id = (id ^ (uint8_t)*s) * 16777619u;
            id ^= ent[i].size * 2654435761u; if (!id) id = 1;              /* same place, different picture: new id */
            s_ph[b][n++] = (photo_t){ id, ent[i].when, p };
        }
        free(q[k]); anastasia_host_worker_yield();
    }
    qsort(s_ph[b], (size_t)n, sizeof(photo_t), cmp_photo);
    s_n[b] = n; s_front = b; s_state = PHOTOS_READY; s_ver++;
}

/* ---- caches (keyed by id, so they survive the list changing) -------------- */
#define THUMBS 120
static struct { _Atomic uint32_t id; uint16_t *px; int secs; } s_th[THUMBS];        /* id 0 = empty */
static atomic_int s_t0 = 0, s_t1 = -1;
typedef struct { _Atomic uint32_t id; atomic_bool bad; uint16_t *px; } slot_t;
static slot_t s_vw[3], s_zm; static atomic_int s_vi = -1, s_vwd, s_vht, s_zi = -1;
static int s_cw, s_ch;                                                     /* size the view slots hold */
static uint32_t s_badth[32]; static int s_badn;                            /* pictures with no usable thumbnail */

void photos_want_thumbs(int a, int b) { s_t0 = a; s_t1 = b; }
const uint16_t *photos_thumb(int i)
{
    uint32_t id = id_at(i);
    for (int k = 0; id && k < THUMBS; k++) if (s_th[k].id == id) return s_th[k].px;
    return NULL;
}
int photos_secs(int i) { uint32_t id = id_at(i); for (int k = 0; id && k < THUMBS; k++) if (s_th[k].id == id) return s_th[k].secs; return -1; }
void photos_want_view(int i, int w, int h) { s_vwd = w; s_vht = h; s_vi = i; if (i < 0) s_zi = -1; }
const uint16_t *photos_view(int i, bool *failed)
{
    uint32_t id = id_at(i); *failed = false;
    if (s_cw != s_vwd || s_ch != s_vht) return NULL;
    for (int k = 0; id && k < 3; k++) if (s_vw[k].id == id) { *failed = s_vw[k].bad; return s_vw[k].bad ? NULL : s_vw[k].px; }
    return NULL;
}
void photos_want_zoom(int i) { s_zi = i; }
const uint16_t *photos_zoom(int i) { uint32_t id = id_at(i); return id && s_zm.id == id && !s_zm.bad ? s_zm.px : NULL; }
void photos_delete(int i) { s_del = id_at(i); }

static uint8_t *read_file(const char *p, size_t max, size_t *n, bool *whole)
{
    struct stat st; *n = 0; *whole = true; int secs;
    if (is_vid(p)) return mp4_poster(p, n, &secs);              /* its still picture */
    if (stat(p, &st) || st.st_size < 64 || st.st_size > 24 * 1024 * 1024) return NULL;
    size_t len = (size_t)st.st_size; *whole = len <= max; if (len > max) len = max;
    uint8_t *d = anastasia_host_alloc(len); int f = d ? open(p, O_RDONLY) : -1, r = 1;
    while (f >= 0 && *n < len && (r = (int)read(f, d + *n, len - *n > 65536 ? 65536 : len - *n)) > 0) { *n += (size_t)r; anastasia_host_worker_yield(); }
    if (f >= 0) close(f);
    if (*n != len) { free(d); d = NULL; }
    return d;
}
static bool step_thumb(void)
{
    int a = s_t0, b = s_t1;
    for (int i = a < 0 ? 0 : a; i <= b; i++) {
        const photo_t *p = photos_at(i); if (!p) break;
        bool skip = photos_thumb(i) != NULL; for (int k = 0; k < 32; k++) if (s_badth[k] == p->id) skip = true;
        if (skip) continue;
        int slot = -1;
        for (int k = 0; k < THUMBS && slot < 0; k++) if (!s_th[k].id) slot = k;
        for (int k = 0; k < THUMBS && slot < 0; k++) { int x = find_id(s_th[k].id); if (x < a || x > b) slot = k; }
        if (slot < 0) return false;
        s_th[slot].id = 0;
        if (!s_th[slot].px && !(s_th[slot].px = anastasia_host_alloc(PHOTO_THUMB * PHOTO_THUMB * 2))) return false;
        /* The embedded thumbnail sits in the first 128 KB; only read it all if there is none. */
        uint32_t id = p->id; size_t n; bool whole, ok = false;
        s_th[slot].secs = -1; uint8_t *d;
        if (is_vid(p->path)) { whole = true; d = mp4_poster(p->path, &n, &s_th[slot].secs); } else d = read_file(p->path, 131072, &n, &whole);
        if (d) ok = make_thumb(d, n, s_th[slot].px, whole);
        if (!ok && d && !whole) { free(d); d = read_file(p->path, 24 * 1024 * 1024, &n, &whole); if (d) ok = make_thumb(d, n, s_th[slot].px, true); }
        free(d);
        if (ok) s_th[slot].id = id; else s_badth[s_badn++ % 32] = id;
        return true;
    }
    return false;
}
static bool load_slot(slot_t *s, const photo_t *p, int w, int h)
{
    s->id = 0;
    if (!s->px && !(s->px = anastasia_host_alloc((size_t)w * (size_t)h * 2))) return false;
    uint32_t id = p->id; size_t n; bool whole; uint8_t *d = read_file(p->path, 24 * 1024 * 1024, &n, &whole);
    s->bad = !(d && photo_fit(d, n, w, h, s->px));
    free(d); s->id = id;
    return true;
}
static void drop(slot_t *s) { s->id = 0; free(s->px); s->px = NULL; }
static bool step_view(void)
{
    int i = s_vi, w = s_vwd, h = s_vht;
    if (i < 0) {
        if (!s_cw) return false;
        s_cw = s_ch = 0; for (int k = 0; k < 3; k++) drop(&s_vw[k]);
        drop(&s_zm); return true;
    }
    if (w != s_cw || h != s_ch) { for (int k = 0; k < 3; k++) drop(&s_vw[k]); drop(&s_zm); s_cw = w; s_ch = h; }
    static const int ORDER[3] = { 0, 1, -1 };
    for (int o = 0; o < 3; o++) {
        if (o == 1 && s_zi >= 0 && photos_at(s_zi) && s_zm.id != id_at(s_zi)) return load_slot(&s_zm, photos_at(s_zi), w * 2, h * 2);
        const photo_t *p = photos_at(i + ORDER[o]); if (!p) continue;
        bool have = false; for (int k = 0; k < 3; k++) if (s_vw[k].id == p->id) have = true;
        if (have) continue;
        for (int k = 0; k < 3; k++) {
            uint32_t id = s_vw[k].id;
            if (!id || (id != id_at(i) && id != id_at(i + 1) && id != id_at(i - 1))) return load_slot(&s_vw[k], p, w, h);
        }
    }
    if (s_zi < 0 && s_zm.px) { drop(&s_zm); return true; }
    return false;
}

/* ---- saving -------------------------------------------------------------- */
enum { SQ = 4 };
static struct { uint8_t *j, *t; size_t n, tn; time_t at; } s_sq[SQ]; static atomic_uint s_sw, s_sr;
bool photos_save(uint8_t *j, size_t n, const uint8_t *t, size_t tn)
{
    unsigned w = s_sw;
    if (w - s_sr >= SQ) { free(j); s_sfail = true; return false; }
    uint8_t *c = tn ? anastasia_host_alloc(tn) : NULL; if (c) memcpy(c, t, tn); else tn = 0;
    s_sq[w % SQ].j = j; s_sq[w % SQ].n = n; s_sq[w % SQ].t = c; s_sq[w % SQ].tn = tn; s_sq[w % SQ].at = time(NULL);
    s_saving++; s_sw = w + 1;
    return true;
}
static void w2(uint8_t **p, uint32_t v) { *(*p)++ = (uint8_t)(v >> 8); *(*p)++ = (uint8_t)v; }
static void w4(uint8_t **p, uint32_t v) { w2(p, v >> 16); w2(p, v); }
static void tag(uint8_t **p, int id, int type, uint32_t n, uint32_t v) { w2(p, (uint32_t)id); w2(p, (uint32_t)type); w4(p, n); if (type == 3) { w2(p, v); w2(p, 0); } else w4(p, v); }
/* EXIF block: upright, date taken, camera name, thumbnail. Returns its length (at most 220 + tn). */
static size_t exif_make(uint8_t *o, const struct tm *t, const uint8_t *th, size_t tn)
{
    char date[24]; strftime(date, sizeof(date), "%Y:%m:%d %H:%M:%S", t);
    uint8_t *p = o; w2(&p, 0xFFE1); uint8_t *lenp = p; w2(&p, 0); memcpy(p, "Exif\0\0", 6); p += 6;
    uint8_t *tiff = p; memcpy(p, "MM\0*", 4); p += 4; w4(&p, 8);
    enum { IFD0 = 8, N0 = 5, AFTER0 = IFD0 + 2 + N0 * 12 + 4, MAKE = AFTER0, MODEL = MAKE + 8, DATE = MODEL + 6, EXIF = DATE + 20, IFD1 = EXIF + 2 + 12 + 4, THUMB = IFD1 + 2 + 3 * 12 + 4 };
    w2(&p, N0); tag(&p, 0x010F, 2, 8, MAKE); tag(&p, 0x0110, 2, 5, MODEL); tag(&p, 0x0112, 3, 1, 1); tag(&p, 0x0132, 2, 20, DATE); tag(&p, 0x8769, 4, 1, EXIF);
    w4(&p, tn ? IFD1 : 0);
    memcpy(p, "M5Stack\0Tab5\0\0", 14); p += 14; memcpy(p, date, 20); p += 20;
    w2(&p, 1); tag(&p, 0x9003, 2, 20, DATE); w4(&p, 0);
    if (tn) { w2(&p, 3); tag(&p, 0x0103, 3, 1, 6); tag(&p, 0x0201, 4, 1, THUMB); tag(&p, 0x0202, 4, 1, (uint32_t)tn); w4(&p, 0); memcpy(p, th, tn); p += tn; }
    (void)tiff; w2(&lenp, (uint32_t)(p - o - 2));
    return (size_t)(p - o);
}
static bool write_all(int f, const uint8_t *d, size_t n)
{
    while (n) { size_t c = n > 32768 ? 32768 : n; if (write(f, d, c) != (ssize_t)c) return false; d += c; n -= c; anastasia_host_worker_yield(); }
    return true;
}
static bool step_save(void)
{
    unsigned r = s_sr; if (r == s_sw) return false;
    uint8_t *j = s_sq[r % SQ].j, *t = s_sq[r % SQ].t; size_t n = s_sq[r % SQ].n, tn = s_sq[r % SQ].tn; time_t at = s_sq[r % SQ].at;
    const char *root = anastasia_host_card_mount(); bool ok = false; struct stat st; char p[96], tmp[64];
    uint8_t *ex = anastasia_host_alloc(256 + tn);
    if (root && ex && n > 4 && tn < 60000) {
        struct tm tm; localtime_r(&at, &tm); char stamp[24]; strftime(stamp, sizeof(stamp), "%Y%m%d_%H%M%S", &tm);
        snprintf(p, sizeof(p), "%s/DCIM", root); if (stat(p, &st)) mkdir(p, 0777);
        snprintf(p, sizeof(p), "%s/DCIM/IMG_%s.jpg", root, stamp);
        for (int k = 2; k < 100 && !stat(p, &st); k++) snprintf(p, sizeof(p), "%s/DCIM/IMG_%s_%d.jpg", root, stamp, k);
        snprintf(tmp, sizeof(tmp), "%s/DCIM/.saving.tmp", root);          /* gets its real name only when complete */
        size_t en = exif_make(ex, &tm, t, tn); int f = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0666);
        ok = f >= 0 && write_all(f, j, 2) && write_all(f, ex, en) && write_all(f, j + 2, n - 2);
        if (f >= 0 && close(f)) ok = false;
        ok = ok && !rename(tmp, p); if (!ok) unlink(tmp);
    }
    free(ex); free(j); free(t);
    s_sfail = !ok; if (ok) s_saved++;
    s_sr = r + 1; s_saving--;
    if (s_state != PHOTOS_UNLOADED && ok) do_list();
    return true;
}

bool photos_step(void)
{
    if (step_save()) return true;
    if (s_load) { do_list(); return true; }
    uint32_t del = s_del;
    if (del) {
        s_del = 0; const photo_t *p = photos_at(find_id(del));
        if (p) { unlink(p->path); do_list(); }
        return true;
    }
    if (s_state != PHOTOS_READY) return false;
    return step_view() || (s_vi < 0 && step_thumb());
}
