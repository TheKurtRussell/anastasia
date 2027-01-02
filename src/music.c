#include <dirent.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#define MINIMP3_IMPLEMENTATION
#include "minimp3.h"            /* public domain, github.com/lieff/minimp3 */
#include "music.h"

/* ---- shared state -------------------------------------------------------- */
static music_track_t **s_track;             /* sorted; replaced only after a scan command */
static atomic_int  s_lib, s_count, s_cur = -1, s_pos, s_dur, s_repeat, s_artver;
static atomic_bool s_playing, s_failed, s_shuffle, s_hold;
static uint16_t   *s_art[2]; static atomic_bool s_has_art;

enum { C_SCAN = 1, C_PLAY, C_TOGGLE, C_NEXT, C_PREV, C_SEEK, C_SHUFFLE, C_PATH };
static struct { int op, arg; } s_q[16]; static atomic_uint s_qw, s_qr;
static void push(int op, int arg)
{
    unsigned w = atomic_load(&s_qw);
    if (w - atomic_load(&s_qr) >= 16) return;
    s_q[w % 16].op = op; s_q[w % 16].arg = arg;
    atomic_store(&s_qw, w + 1);
}

void music_scan(void)
{
    if (s_lib == MUSIC_SCANNING) return;
    s_lib = MUSIC_SCANNING; s_count = 0;    /* from here the UI no longer touches the tracks */
    push(C_SCAN, 0);
}
const music_track_t *music_track(int i) { return s_lib == MUSIC_READY && i >= 0 && i < s_count ? s_track[i] : NULL; }
void music_play(int i)          { push(C_PLAY, i); }
void music_toggle(void)         { push(C_TOGGLE, 0); }
void music_next(void)           { push(C_NEXT, 0); }
void music_prev(void)           { push(C_PREV, 0); }
void music_seek(int s)          { s_pos = s; push(C_SEEK, s); }
void music_set_shuffle(bool on) { s_shuffle = on; push(C_SHUFFLE, on); }
void music_set_repeat(int m)    { s_repeat = m; }
void music_hold(bool on)        { s_hold = on; }
static char s_want[512]; static atomic_bool s_stale, s_drop, s_open;
void music_play_path(const char *p)
{
    snprintf(s_want, sizeof(s_want), "%s", p);
    if (s_lib != MUSIC_READY || (s_stale && !s_playing)) music_scan();
    push(C_PATH, 0);
}
bool music_stale(void)      { return s_stale; }
void music_mark_stale(void) { s_stale = true; }
void music_release(void)    { s_drop = true; }
static char s_openpath[512];                /* valid while s_open */
bool music_uses(const char *p)
{
    size_t n = strlen(p);
    return s_open && !strncasecmp(s_openpath, p, n) && (!s_openpath[n] || s_openpath[n] == '/');
}
const uint16_t *music_art(int *version) { int v = s_artver; *version = v; return s_has_art ? s_art[v & 1] : NULL; }
void music_status(music_status_t *o)
{
    o->library = s_lib; o->count = s_count; o->current = s_lib == MUSIC_READY ? s_cur : -1;
    o->playing = s_playing; o->failed = s_failed; o->pos = s_pos; o->dur = s_dur;
    o->shuffle = s_shuffle; o->repeat = s_repeat;
}

/* ---- text: the on-screen fonts are ASCII, so accents are folded ----------- */
static void put_cp(char *o, size_t n, size_t *k, uint32_t c)
{
    static const char L1[] = "AAAAAAACEEEEIIIIDNOOOOOxOUUUUYTsaaaaaaaceeeeiiiidnooooo/ouuuuyty";   /* U+00C0..FF */
    char b[4] = "?";
    if (c >= 0x300 && c < 0x370) return;                                   /* combining accent */
    if (c >= 32 && c < 127) b[0] = (char)c;
    else if (c < 32 || c == 0xA0) b[0] = ' ';
    else if (c >= 0xC0 && c <= 0xFF) b[0] = L1[c - 0xC0];
    else if (c == 0x2018 || c == 0x2019 || c == 0xB4) b[0] = '\'';
    else if (c == 0x201C || c == 0x201D) b[0] = '"';
    else if (c >= 0x2010 && c <= 0x2015) b[0] = '-';
    else if (c == 0x2026) strcpy(b, "...");
    for (char *p = b; *p && *k + 1 < n; p++) o[(*k)++] = *p;
}
/* ID3 text: encoding byte, then text. Stops at the first terminator. */
static void id3_text(const uint8_t *d, size_t len, char *o, size_t n)
{
    size_t k = 0;
    if (!len) return;
    int enc = *d++; len--;
    if (enc == 1 || enc == 2) {
        bool be = enc == 2;
        if (len >= 2 && ((d[0] == 0xFF && d[1] == 0xFE) || (d[0] == 0xFE && d[1] == 0xFF))) { be = d[0] == 0xFE; d += 2; len -= 2; }
        for (; len >= 2; d += 2, len -= 2) {
            uint32_t c = be ? d[0] << 8 | d[1] : d[1] << 8 | d[0];
            if (!c) break;
            if (c >= 0xDC00 && c < 0xE000) continue;                       /* second half of a pair */
            put_cp(o, n, &k, c);
        }
    } else for (size_t i = 0; i < len && d[i]; ) {
        uint32_t c = d[i++];
        if (enc == 3 && c >= 0xC0) {
            int more = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : 1;
            c &= 0x3F >> more;
            while (more-- && i < len && (d[i] & 0xC0) == 0x80) c = c << 6 | (d[i++] & 0x3F);
        }
        put_cp(o, n, &k, c);
    }
    while (k && o[k - 1] == ' ') k--;
    o[k] = 0;
}

/* ---- ID3 tags ------------------------------------------------------------ */
typedef struct { long audio; long art; size_t art_len; bool art_unsync; int art_hdr; } id3_t;
static uint32_t be(const uint8_t *p, int n, int bits) { uint32_t v = 0; while (n--) v = v << bits | *p++; return v; }

/* Reads the tag at the start of f. t may be NULL. Never trusts a size field. */
static void id3_read(FILE *f, music_track_t *t, id3_t *out)
{
    uint8_t h[10], buf[260];
    memset(out, 0, sizeof(*out));
    rewind(f);
    if (fread(h, 1, 10, f) != 10 || memcmp(h, "ID3", 3) || h[3] < 2 || h[3] > 4) return;
    const int ver = h[3], fh = ver == 2 ? 6 : 10;
    long end = 10 + (long)be(h + 6, 4, 7), p = 10;
    out->audio = end + (h[5] & 0x10 ? 10 : 0);
    if (ver > 2 && (h[5] & 0x40)) {                                        /* extended header */
        if (fread(buf, 1, 4, f) != 4) return;
        p += ver == 4 ? (long)be(buf, 4, 7) : 4 + (long)be(buf, 4, 8);
    }
    for (int guard = 0; p + fh < end && guard < 300; guard++) {
        if (fseek(f, p, SEEK_SET) || (int)fread(h, 1, (size_t)fh, f) != fh || !h[0]) break;
        long sz = ver == 2 ? (long)be(h + 3, 3, 8) : (long)be(h + 4, 4, ver == 4 ? 7 : 8);
        long body = p + fh;
        if (sz <= 0 || body + sz > end) break;
        int skip = ver == 4 && (h[9] & 1) ? 4 : 0;                         /* data length indicator */
        const char *id = (const char *)h;
        #define IS(a, b) (ver == 2 ? !memcmp(id, b, 3) : !memcmp(id, a, 4))
        bool ti = IS("TIT2", "TT2"), ar = IS("TPE1", "TP1"), al = IS("TALB", "TAL"), no = IS("TRCK", "TRK");
        if (t && (ti || ar || al || no)) {
            fseek(f, body + skip, SEEK_SET);
            size_t n = fread(buf, 1, (size_t)(sz - skip) < sizeof(buf) ? (size_t)(sz - skip) : sizeof(buf), f);
            char num[16] = "";
            if (ti) id3_text(buf, n, t->title, sizeof(t->title));
            else if (ar) id3_text(buf, n, t->artist, sizeof(t->artist));
            else if (al) id3_text(buf, n, t->album, sizeof(t->album));
            else { id3_text(buf, n, num, sizeof(num)); t->number = atoi(num); }
        } else if (IS("APIC", "PIC") && !out->art && sz > 64) {
            fseek(f, body + skip, SEEK_SET);
            size_t n = fread(buf, 1, (size_t)(sz - skip) < sizeof(buf) ? (size_t)(sz - skip) : sizeof(buf), f), i = 1;
            if (ver == 2) i += 3; else { while (i < n && buf[i]) i++; i++; }
            i++;                                                           /* picture type */
            bool wide = buf[0] == 1 || buf[0] == 2;                        /* description, one or two byte text */
            while (i + 1 < n && (buf[i] || (wide && buf[i + 1]))) i += wide ? 2 : 1;
            i += wide ? 2 : 1;
            if (i < n) {
                out->art = body + skip + (long)i; out->art_len = (size_t)(sz - skip) - i;
                out->art_unsync = ver == 4 ? h[9] & 2 : false;
            }
        }
        p = body + sz;
    }
    rewind(f);
    if (fread(h, 1, 10, f) == 10 && ver < 4 && (h[5] & 0x80)) out->art_unsync = true;
}

static void read_tags(FILE *f, music_track_t *t)
{
    id3_t id; id3_read(f, t, &id);
    uint8_t v1[129];
    if (!t->title[0] && !fseek(f, -128, SEEK_END) && fread(v1, 1, 128, f) == 128 && !memcmp(v1, "TAG", 3)) {
        uint8_t b[32] = { 0 };                                             /* ID3v1: fixed Latin-1 fields */
        memcpy(b + 1, v1 + 3, 30);  id3_text(b, 31, t->title, sizeof(t->title));
        memcpy(b + 1, v1 + 33, 30); if (!t->artist[0]) id3_text(b, 31, t->artist, sizeof(t->artist));
        memcpy(b + 1, v1 + 63, 30); if (!t->album[0])  id3_text(b, 31, t->album, sizeof(t->album));
    }
    if (!t->title[0]) {                                                    /* no tags: use the file name */
        const char *s = strrchr(t->path, '/'); s = s ? s + 1 : t->path;
        uint8_t b[200]; b[0] = 3; size_t n = strlen(s) - 4; if (n > 198) n = 198;
        memcpy(b + 1, s, n); id3_text(b, n + 1, t->title, sizeof(t->title));
    }
    if (!t->artist[0]) strcpy(t->artist, "Unknown artist");
}

static int s_have;                                  /* tracks allocated */

/* ---- library ------------------------------------------------------------- */
static void scan_dir(const char *dir, int depth)
{
    DIR *d = opendir(dir);
    if (!d) return;
    struct dirent *e; char p[400];
    while ((e = readdir(d)) && s_count < MUSIC_MAX_TRACKS) {
        size_t n = strlen(e->d_name);
        if (e->d_name[0] == '.' || !strcasecmp(e->d_name, "System Volume Information")) continue;  /* incl. macOS "._" files */
        if ((size_t)snprintf(p, sizeof(p), "%s/%s", dir, e->d_name) >= sizeof(p)) continue;
        if (e->d_type == DT_DIR) { if (depth < 5) scan_dir(p, depth + 1); continue; }
        if (n < 5 || strcasecmp(e->d_name + n - 4, ".mp3")) continue;
        FILE *f = fopen(p, "rb");
        if (!f) continue;
        music_track_t *t = anastasia_host_alloc(sizeof(*t) + strlen(p) + 1);
        if (t) {
            memset(t, 0, sizeof(*t));
            t->path = (char *)(t + 1); strcpy(t->path, p);
            read_tags(f, t);
            s_track[s_count] = t; s_count++;
        }
        fclose(f);
        anastasia_host_worker_yield();
    }
    closedir(d);
}
static int cmp_track(const void *a, const void *b)
{
    const music_track_t *x = *(music_track_t *const *)a, *y = *(music_track_t *const *)b;
    int c = strcasecmp(x->artist, y->artist);
    if (!c) c = strcasecmp(x->album, y->album);
    if (!c) c = x->number - y->number;
    if (!c) c = strcasecmp(x->title, y->title);
    return c ? c : strcmp(x->path, y->path);
}

/* ---- play order ---------------------------------------------------------- */
static uint16_t *s_order; static int s_at;          /* s_order[s_at] is the current track */
static void make_order(void)
{
    int n = s_count, cur = s_cur < 0 ? 0 : s_cur;
    for (int i = 0; i < n; i++) s_order[i] = (uint16_t)i;
    s_at = cur;
    if (!s_shuffle || n < 2) return;
    s_order[0] = (uint16_t)cur; s_order[cur] = 0; s_at = 0;                /* current first, the rest mixed */
    for (int i = n - 1; i > 1; i--) { int j = 1 + rand() % i; uint16_t t = s_order[i]; s_order[i] = s_order[j]; s_order[j] = t; }
}

/* ---- decoding ------------------------------------------------------------ */
#define INBUF 32768
static FILE   *s_f;
static uint8_t *s_in; static int s_in_n, s_in_p; static bool s_eof;
static mp3dec_t *s_dec;
static long    s_start, s_size;                     /* audio bytes in the file */
static uint8_t s_toc[100]; static bool s_has_toc; static long s_toc_bytes;
static int     s_hz; static int64_t s_done;         /* frames decoded so far */

static void refill(void)
{
    if (s_eof || s_in_n - s_in_p >= INBUF / 2) return;
    memmove(s_in, s_in + s_in_p, (size_t)(s_in_n - s_in_p)); s_in_n -= s_in_p; s_in_p = 0;
    size_t r = fread(s_in + s_in_n, 1, (size_t)(INBUF - s_in_n), s_f);
    if (!r) s_eof = true;
    s_in_n += (int)r;
}
static void seek_bytes(long at)
{
    fseek(s_f, at, SEEK_SET);
    s_in_n = s_in_p = 0; s_eof = false; mp3dec_init(s_dec);
    refill();
}
static void close_track(void)
{
    if (s_f) fclose(s_f);
    s_f = NULL; s_open = false;
}

static void load_art(const id3_t *id, const char *path)
{
    size_t len = id->art_len; FILE *f = s_f, *own = NULL; bool ok = false;
    if (!id->art) {                                                        /* album folders often hold a picture */
        static const char *const N[] = { "cover.jpg", "folder.jpg", "cover.png" };
        char p[420]; int dir = (int)(strrchr(path, '/') - path);
        for (int i = 0; i < 3 && !own; i++) { snprintf(p, sizeof(p), "%.*s/%s", dir, path, N[i]); own = fopen(p, "rb"); }
        if (own) { fseek(own, 0, SEEK_END); len = (size_t)ftell(own); rewind(own); f = own; }
    } else fseek(f, id->art, SEEK_SET);
    int next = s_artver + 1;
    if (!s_art[next & 1]) s_art[next & 1] = anastasia_host_alloc(MUSIC_ART * MUSIC_ART * 2);
    if ((id->art || own) && len > 64 && len < 4 * 1024 * 1024 && s_art[next & 1]) {
        uint8_t *d = anastasia_host_alloc(len);
        if (d && fread(d, 1, len, f) == len) {
            if (id->art && id->art_unsync) {                               /* undo FF 00 stuffing */
                size_t w = 0;
                for (size_t r = 0; r < len; r++) { d[w++] = d[r]; if (d[r] == 0xFF && r + 1 < len && !d[r + 1]) r++; }
                len = w;
            }
            ok = anastasia_host_image_fit(d, len, MUSIC_ART, MUSIC_ART, s_art[next & 1]);
        }
        free(d);
    }
    if (own) fclose(own);
    s_has_art = ok; s_artver = next;
}

static bool open_track(int i)
{
    close_track();
    s_cur = i; s_pos = 0; s_dur = 0; s_done = 0; s_has_toc = false; s_failed = false;
    snprintf(s_openpath, sizeof(s_openpath), "%s", s_track[i]->path); s_open = true;
    s_f = fopen(s_track[i]->path, "rb");
    if (!s_f) { s_failed = true; s_open = false; return false; }
    id3_t id; id3_read(s_f, NULL, &id);
    load_art(&id, s_track[i]->path);
    fseek(s_f, 0, SEEK_END); s_size = ftell(s_f);

    /* Find the first audio frame (a few files have junk after the tag). */
    mp3dec_frame_info_t fi = { 0 }; int samples = 0;
    s_start = id.audio < s_size ? id.audio : 0;
    for (int tries = 0; tries < 16 && !samples; tries++) {
        seek_bytes(s_start);
        if (!s_in_n) break;
        samples = mp3dec_decode_frame(s_dec, s_in, s_in_n, NULL, &fi);
        if (samples) s_start += fi.frame_offset;
        else s_start += fi.frame_bytes > 0 ? fi.frame_bytes : INBUF / 2;
    }
    if (!samples || !fi.hz) { s_failed = true; close_track(); return false; }
    s_hz = fi.hz;

    /* Length: exact from a Xing/Info header, otherwise from the bit rate. */
    const uint8_t *x = s_in + fi.frame_offset; int n = s_in_n - fi.frame_offset; if (n > 200) n = 200;
    long frames = 0;
    for (int k = 4; k + 120 < n; k++) if (!memcmp(x + k, "Xing", 4) || !memcmp(x + k, "Info", 4)) {
        uint32_t fl = be(x + k + 4, 4, 8); const uint8_t *q = x + k + 8;
        if (fl & 1) { frames = (long)be(q, 4, 8); q += 4; }
        if (fl & 2) { s_toc_bytes = (long)be(q, 4, 8); q += 4; } else s_toc_bytes = s_size - s_start;
        if ((fl & 4) && q + 100 <= s_in + s_in_n) { memcpy(s_toc, q, 100); s_has_toc = s_toc_bytes > 0; }
        s_start += fi.frame_bytes - fi.frame_offset;                       /* this frame holds no sound */
        break;
    }
    s_dur = frames > 0 ? (int)((int64_t)frames * samples / s_hz)
          : fi.bitrate_kbps ? (int)((s_size - s_start) / (fi.bitrate_kbps * 125)) : 0;
    seek_bytes(s_start);
    return true;
}

static void seek_time(int sec)
{
    if (!s_f || s_dur <= 0) return;
    if (sec < 0) sec = 0;
    if (sec >= s_dur) sec = s_dur - 1;
    double fr = (double)sec / s_dur; long at;
    if (s_has_toc) {                                                       /* variable bit rate: use its seek table */
        double pc = fr * 100; int a = (int)pc; if (a > 99) a = 99;
        double lo = s_toc[a], hi = a < 99 ? s_toc[a + 1] : 256;
        at = s_start + (long)((lo + (hi - lo) * (pc - a)) / 256 * s_toc_bytes);
    } else at = s_start + (long)(fr * (s_size - s_start));
    seek_bytes(at < s_size ? at : s_start);
    s_done = (int64_t)sec * s_hz; s_pos = sec;
}

/* Move through the play order; skips unreadable files, gives up after a full lap. */
static void go(int dir, bool by_user)
{
    int n = s_count;
    for (int tries = 0; n && tries < n; tries++) {
        int at = s_at + dir;
        if (at >= n || at < 0) {
            if (!by_user && s_repeat != MUSIC_REPEAT_ALL) {                /* end of the list: stop at its start */
                s_at = 0; open_track(s_order[0]); s_playing = false; return;
            }
            at = at < 0 ? n - 1 : 0;
        }
        s_at = at;
        if (open_track(s_order[at])) return;
        anastasia_host_worker_yield();
    }
    s_playing = false;
}

static void do_scan(void)
{
    s_stale = false;
    s_playing = false; close_track(); s_cur = -1; s_has_art = false; s_artver++;
    if (!s_track) s_track = anastasia_host_alloc(MUSIC_MAX_TRACKS * sizeof(*s_track));
    if (!s_order) s_order = anastasia_host_alloc(MUSIC_MAX_TRACKS * sizeof(*s_order));
    if (!s_in)    s_in    = anastasia_host_alloc(INBUF);
    if (!s_dec)   s_dec   = malloc(sizeof(*s_dec));
    for (int i = 0; i < s_have; i++) free(s_track[i]);
    s_have = 0; s_count = 0;
    const char *root = s_track && s_order && s_in && s_dec ? anastasia_host_card_mount() : NULL;
    if (!root) { s_lib = MUSIC_NO_CARD; return; }
    char p[64]; snprintf(p, sizeof(p), "%s/Music", root);
    scan_dir(p, 0);
    if (!s_count) scan_dir(root, 0);                                       /* no Music folder: look everywhere */
    s_have = s_count;
    qsort(s_track, (size_t)s_have, sizeof(*s_track), cmp_track);
    make_order();
    s_lib = MUSIC_READY;
}

/* Play one file by path; one outside the Music folder joins the end of the list. */
static void play_path(void)
{
    int i = 0;
    while (i < s_count && strcasecmp(s_track[i]->path, s_want)) i++;
    if (i == s_count) {
        FILE *f = s_count < MUSIC_MAX_TRACKS ? fopen(s_want, "rb") : NULL;
        music_track_t *t = f ? anastasia_host_alloc(sizeof(*t) + strlen(s_want) + 1) : NULL;
        if (!t) { if (f) fclose(f); s_failed = true; return; }
        memset(t, 0, sizeof(*t)); t->path = (char *)(t + 1); strcpy(t->path, s_want);
        read_tags(f, t); fclose(f);
        s_track[i] = t; s_order[i] = (uint16_t)i; s_have++; s_count++;
    }
    anastasia_host_audio_flush();
    s_cur = i; make_order();
    s_playing = open_track(i);
}

static void run_command(int op, int arg)
{
    if (op == C_SCAN) { anastasia_host_audio_flush(); do_scan(); return; }
    if (op == C_PATH && s_lib == MUSIC_READY) { play_path(); return; }
    if (s_lib != MUSIC_READY || !s_count) return;
    switch (op) {
    case C_PLAY:
        if (arg < 0 || arg >= s_count) return;
        anastasia_host_audio_flush();
        s_cur = arg;
        if (s_shuffle) make_order(); else s_at = arg;
        s_playing = open_track(arg);
        break;
    case C_TOGGLE:
        if (s_playing) { s_playing = false; anastasia_host_audio_flush(); }
        else if (s_f) s_playing = true;
        else { int i = s_cur < 0 ? s_order[s_at] : s_cur; s_playing = open_track(i); }
        break;
    case C_NEXT: case C_PREV:
        if (s_cur < 0) return;
        anastasia_host_audio_flush();
        if (op == C_PREV && s_done > 3 * (int64_t)s_hz && s_f) seek_time(0);
        else go(op == C_NEXT ? 1 : -1, true);
        break;
    case C_SEEK:    anastasia_host_audio_flush(); seek_time(arg); break;
    case C_SHUFFLE: make_order(); break;
    }
}

int music_step(int16_t *pcm, int *rate)
{
    static bool held;
    if (s_drop) { s_drop = false; anastasia_host_audio_flush(); s_playing = false; close_track(); }
    while (atomic_load(&s_qr) != atomic_load(&s_qw)) {
        unsigned r = atomic_load(&s_qr); int op = s_q[r % 16].op, arg = s_q[r % 16].arg;
        atomic_store(&s_qr, r + 1);
        run_command(op, arg);
    }
    if (s_hold != held) { held = s_hold; if (held) anastasia_host_audio_flush(); }
    if (!s_playing || held || !s_f) return 0;

    int out = 0;
    while (out + 1152 <= MUSIC_PCM / 2) {
        refill();
        int16_t *dst = pcm + out * 2;
        mp3dec_frame_info_t fi;
        int n = mp3dec_decode_frame(s_dec, s_in + s_in_p, s_in_n - s_in_p, dst, &fi);
        s_in_p += fi.frame_bytes;
        if (!fi.frame_bytes) {                                             /* end of the file, or the card is gone */
            if (!s_eof) { s_in_p = s_in_n; continue; }
            if (out) break;
            if (s_dur > 5 && s_done < (int64_t)s_hz) { s_failed = true; s_playing = false; close_track(); return 0; }
            if (s_repeat == MUSIC_REPEAT_ONE) seek_bytes(s_start), s_done = 0, s_pos = 0;
            else go(1, false);
            return 0;
        }
        if (!n) continue;
        if (fi.channels == 1) for (int i = n - 1; i >= 0; i--) dst[2 * i] = dst[2 * i + 1] = dst[i];
        if (fi.hz != s_hz) { if (out) { s_in_p -= fi.frame_bytes; break; } s_hz = fi.hz; }
        out += n;
    }
    s_done += out;
    s_pos = (int)(s_done / s_hz);
    *rate = s_hz;
    return out;
}
