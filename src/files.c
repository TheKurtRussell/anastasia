#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include "files.h"
#include "music.h"              /* shared host hooks; releasing a song before its file goes */
#include "organizer.h"          /* org_day */
#include "photos.h"
#ifdef ESP_PLATFORM
#include "ff.h"
#endif

/* ---- shared state -------------------------------------------------------- */
static files_entry_t *s_ent[2]; static int s_cnt[2];
static atomic_int  s_front, s_ver, s_state, s_pct, s_result, s_view;
static atomic_bool s_trunc, s_nav, s_busy, s_cancel, s_ok, s_ro;
static char s_root[32], s_dir[FILES_PATH], s_navto[FILES_PATH];
static char s_item[64], s_msg[120]; static const char *s_doing = "";
static _Atomic uint64_t s_total, s_free;
static atomic_bool s_space_due;

enum { J_NONE, J_MKDIR, J_TEXTNEW, J_RENAME, J_DELETE, J_PASTE, J_READ, J_IMAGE, J_SAVE };
static struct { int op, n, w, h; char a[256], b[256]; char *names; } s_job;
static char *s_clip; static int s_clip_n; static bool s_clip_cut; static char s_clip_dir[FILES_PATH];
static char *s_text, *s_savetext; static uint16_t *s_img; static bool s_crlf;

static void say(bool ok, const char *fmt, const char *arg)
{
    snprintf(s_msg, sizeof(s_msg), fmt, arg); s_ok = ok;
}

/* ---- UI side ------------------------------------------------------------- */
void files_status(files_status_t *o)
{
    memset(o, 0, sizeof(*o));
    o->state = s_state; o->count = s_state == FILES_READY || s_state == FILES_LOADING ? s_cnt[s_front] : 0;
    o->version = s_ver; o->truncated = s_trunc;
    size_t r = strlen(s_root);
    o->dir = s_dir[0] && s_dir[r] ? s_dir + r : "/"; o->root = !strcmp(o->dir, "/");
    o->total = s_total; o->free = s_free;
    o->busy = s_busy; o->percent = s_pct; o->doing = s_doing; o->item = s_item;
    o->result = s_result; o->result_ok = s_ok; o->message = s_msg;
    o->clip = s_clip_n; o->clip_cut = s_clip_cut; o->view = s_view; o->view_readonly = s_ro;
}
const files_entry_t *files_entry(int i) { int f = s_front; return i >= 0 && i < s_cnt[f] ? &s_ent[f][i] : NULL; }
void files_open(const char *name)
{
    if (s_nav) return;
    snprintf(s_navto, sizeof(s_navto), "%s", name);
    if (s_state != FILES_READY) s_state = FILES_LOADING;
    s_nav = true;
}
void files_full_path(const char *name, char *out) 
{
    /* Too long: an empty path, so the operation fails instead of hitting a shortened name. */
    if (snprintf(out, FILES_PATH, "%s/%s", s_dir, name) >= FILES_PATH) out[0] = 0;
}

const char *files_bad_name(const char *n)
{
    size_t len = strlen(n);
    if (!len) return "Type a name first.";
    if (len > 200) return "That name is too long.";
    if (strpbrk(n, "\\/:*?\"<>|")) return "Names can't contain  \\ / : * ? \" < > |";
    for (const char *p = n; *p; p++) if ((unsigned char)*p < 32) return "That name has a character that can't be used.";
    if (n[0] == ' ' || n[len - 1] == ' ' || n[len - 1] == '.') return "Names can't start with a space, or end with a space or dot.";
    return NULL;
}
static bool start(int op)
{
    s_job.op = op; s_pct = 0; s_cancel = false; s_item[0] = 0; s_doing = "Working";
    s_busy = true;                          /* last: hands s_job to the worker */
    return true;
}
static char *pack(const char *const *names, int n)
{
    size_t len = 1; for (int i = 0; i < n; i++) len += strlen(names[i]) + 1;
    char *b = anastasia_host_alloc(len), *p = b;
    if (b) { for (int i = 0; i < n; i++) { strcpy(p, names[i]); p += strlen(p) + 1; } *p = 0; }
    return b;
}
static bool one(int op, const char *a, const char *b)
{
    if (s_busy) return false;
    snprintf(s_job.a, sizeof(s_job.a), "%s", a); snprintf(s_job.b, sizeof(s_job.b), "%s", b);
    return start(op);
}
bool files_mkdir(const char *n)                     { return one(J_MKDIR, n, ""); }
bool files_new_text(const char *n)                  { return one(J_TEXTNEW, n, ""); }
bool files_rename(const char *a, const char *b)     { return one(J_RENAME, a, b); }
bool files_delete(const char *const *names, int n)
{
    if (s_busy || n < 1 || !(s_job.names = pack(names, n))) return false;
    s_job.n = n; return start(J_DELETE);
}
bool files_clip_set(const char *const *names, int n, bool cut)
{
    if (s_busy) return false;
    files_clip_clear();
    if (!(s_clip = pack(names, n))) return false;
    s_clip_n = n; s_clip_cut = cut; strcpy(s_clip_dir, s_dir);
    return true;
}
void files_clip_clear(void) { if (!s_busy) { free(s_clip); s_clip = NULL; s_clip_n = 0; } }
bool files_paste(void)      { return !s_busy && s_clip_n && start(J_PASTE); }
void files_cancel(void)     { s_cancel = true; }
bool files_view_text(const char *n) { if (s_busy) return false; s_view = VIEW_LOADING; return one(J_READ, n, ""); }
bool files_view_image(const char *n, int w, int h)
{
    if (s_busy) return false;
    s_view = VIEW_LOADING; s_job.w = w; s_job.h = h; return one(J_IMAGE, n, "");
}
const char *files_text(void)      { return s_view == VIEW_TEXT ? s_text : ""; }
const uint16_t *files_image(void) { return s_view == VIEW_IMAGE ? s_img : NULL; }
void files_view_close(void)       { s_view = VIEW_NONE; }
bool files_save_text(const char *n, const char *t)
{
    if (s_busy || !(s_savetext = anastasia_host_alloc(strlen(t) + 1))) return false;
    strcpy(s_savetext, t); return one(J_SAVE, n, "");
}

/* ---- listing ------------------------------------------------------------- */
static bool hidden(const char *n) { return n[0] == '.' || !strcasecmp(n, "System Volume Information"); }
static int cmp_ent(const void *a, const void *b)
{
    const files_entry_t *x = a, *y = b;
    if (x->dir != y->dir) return y->dir - x->dir;
    const char *p = x->name, *q = y->name;                                 /* "Track 2" before "Track 10" */
    while (*p && *q) {
        if (*p >= '0' && *p <= '9' && *q >= '0' && *q <= '9') {
            unsigned long u = strtoul(p, (char **)&p, 10), v = strtoul(q, (char **)&q, 10);
            if (u != v) return u < v ? -1 : 1;
            continue;
        }
        int c = (*p | (*p >= 'A' && *p <= 'Z' ? 32 : 0)) - (*q | (*q >= 'A' && *q <= 'Z' ? 32 : 0));
        if (c) return c;
        p++; q++;
    }
    return *p ? 1 : *q ? -1 : strcmp(x->name, y->name);
}
/* Reads a folder into e; returns the count, or -1 if it can't be opened. */
int files_list(const char *dir, files_entry_t *e, bool *more)
{
    int n = 0; *more = false;
#ifdef ESP_PLATFORM
    /* FatFs directly: names, sizes and dates in one pass. stat() per file would
     * search the folder from the start every time. */
    FF_DIR *d = malloc(sizeof(FF_DIR)); FILINFO *fi = malloc(sizeof(FILINFO));
    char p[FILES_PATH + 4]; const char *rel = strchr(dir + 1, '/');                /* "/sd/Music" -> "0:/Music" */
    snprintf(p, sizeof(p), "0:%s", rel ? rel : "/");
    if (!d || !fi || f_opendir(d, p) != FR_OK) { free(d); free(fi); return -1; }
    while (f_readdir(d, fi) == FR_OK && fi->fname[0]) {
        if (hidden(fi->fname) || strlen(fi->fname) > 255) continue;
        if (n >= FILES_MAX) { *more = true; break; }
        strcpy(e[n].name, fi->fname);
        e[n].dir = fi->fattrib & AM_DIR; e[n].size = (uint32_t)fi->fsize;
        e[n].when = fi->fdate ? org_day(1980 + (fi->fdate >> 9), (fi->fdate >> 5) & 15, fi->fdate & 31) * 1440
                              + (fi->ftime >> 11) * 60 + ((fi->ftime >> 5) & 63) : 0;
        n++;
    }
    f_closedir(d); free(d); free(fi);
#else
    DIR *d = opendir(dir); struct dirent *x; struct stat st; char p[FILES_PATH + 260];
    if (!d) return -1;
    while ((x = readdir(d))) {
        if (hidden(x->d_name)) continue;
        if (n >= FILES_MAX) { *more = true; break; }
        snprintf(p, sizeof(p), "%s/%s", dir, x->d_name);
        if (stat(p, &st)) continue;
        struct tm t; localtime_r(&st.st_mtime, &t);
        strcpy(e[n].name, x->d_name); e[n].dir = S_ISDIR(st.st_mode); e[n].size = (uint32_t)st.st_size;
        e[n].when = org_day(t.tm_year + 1900, t.tm_mon + 1, t.tm_mday) * 1440 + t.tm_hour * 60 + t.tm_min; n++;
    }
    closedir(d);
#endif
    qsort(e, (size_t)n, sizeof(*e), cmp_ent);
    return n;
}
static void do_nav(void)
{
    char want[FILES_PATH]; strcpy(want, s_navto); s_nav = false;
    for (int i = 0; i < 2; i++) if (!s_ent[i]) s_ent[i] = anastasia_host_alloc(FILES_MAX * sizeof(files_entry_t));
    /* Mounting also notices a card that was pulled or swapped. */
    const char *root = s_ent[0] && s_ent[1] ? anastasia_host_card_mount() : NULL;
    if (!root) { s_cnt[0] = s_cnt[1] = 0; s_dir[0] = 0; s_total = 0; s_state = FILES_NO_CARD; s_ver++; return; }
    snprintf(s_root, sizeof(s_root), "%s", root);
    if (!s_dir[0]) strcpy(s_dir, s_root);

    char to[FILES_PATH]; strcpy(to, s_dir);
    if (!strcmp(want, "..")) { char *s = strrchr(to, '/'); if (s && strlen(to) > strlen(s_root)) *s = 0; }
    else if (want[0]) {
        if (strlen(to) + strlen(want) + 2 > sizeof(to)) { say(false, "That folder is nested too deep to open.", ""); s_result++; return; }
        strcat(strcat(to, "/"), want);
    }
    int b = !s_front; bool more; int n = files_list(to, s_ent[b], &more);
    if (n < 0 && strcmp(to, s_root)) { strcpy(to, s_root); n = files_list(to, s_ent[b], &more); }   /* the folder is gone: back to the top */
    if (n < 0) { s_cnt[0] = s_cnt[1] = 0; s_state = FILES_NO_CARD; s_ver++; return; }
    strcpy(s_dir, to); s_cnt[b] = n; s_trunc = more; s_front = b; s_state = FILES_READY; s_ver++;
    s_space_due = true;
}

/* ---- jobs ---------------------------------------------------------------- */
static uint64_t s_bytes, s_bytes_done; static int s_items, s_items_done; static bool s_by_items;
static void progress(void)
{
    uint64_t t = s_by_items ? (uint64_t)s_items : s_bytes, d = s_by_items ? (uint64_t)s_items_done : s_bytes_done;
    s_pct = t ? (int)(d * 100 / t) : 0;
}
/* Between chunks: keep folders browsable, notice Cancel. */
static bool carry_on(void) { if (s_nav) do_nav(); anastasia_host_worker_yield(); return !s_cancel; }
static bool exists(const char *p) { struct stat st; return !stat(p, &st); }
static bool is_dir(const char *p) { struct stat st; return !stat(p, &st) && S_ISDIR(st.st_mode); }
static bool join(char *p, const char *name)
{
    size_t n = strlen(p);
    if (n + strlen(name) + 2 > FILES_PATH) return false;
    p[n] = '/'; strcpy(p + n + 1, name); return true;
}
/* Is path the same as, or inside, folder? FAT ignores case, so this does too. */
static bool inside(const char *path, const char *folder)
{
    size_t n = strlen(folder);
    return !strncasecmp(path, folder, n) && (!path[n] || path[n] == '/');
}
/* A free name in dir: "a.txt", "a (2).txt", ... */
static bool free_name(const char *dir, const char *name, bool folder, char *out)
{
    const char *dot = folder ? NULL : strrchr(name, '.');
    int stem = dot && dot != name ? (int)(dot - name) : (int)strlen(name);
    for (int k = 1; k < 1000; k++) {
        int n = k == 1 ? snprintf(out, FILES_PATH, "%s/%s", dir, name)
                       : snprintf(out, FILES_PATH, "%s/%.*s (%d)%s", dir, stem, name, k, name + stem);
        if (n >= FILES_PATH) return false;
        if (!exists(out)) return true;
    }
    return false;
}
#define DEPTH 16
/* Visit everything under p (a FILES_PATH buffer, restored on return). */
static bool measure(char *p, int depth)
{
    struct stat st;
    if (stat(p, &st)) return false;
    s_items++;
    if (!S_ISDIR(st.st_mode)) { s_bytes += (uint64_t)st.st_size; return carry_on(); }
    DIR *d = opendir(p); struct dirent *e; bool ok = d && depth < DEPTH; size_t n = strlen(p);
    while (ok && (e = readdir(d))) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        ok = join(p, e->d_name) && measure(p, depth + 1); p[n] = 0;
    }
    if (d) closedir(d);
    return ok;
}
static const char *s_why;                                                  /* reason for the last failure */
static bool copy_file(const char *src, const char *dst)
{
    static uint8_t *buf; enum { CH = 32768 };
    if (!buf) buf = anastasia_host_alloc(CH);
    int in = buf ? open(src, O_RDONLY) : -1, out = -1; bool ok = false; uint64_t n = 0;
    struct stat st;
    if (in >= 0 && !fstat(in, &st)) out = open(dst, O_WRONLY | O_CREAT | O_EXCL, 0666);
    if (out >= 0) {
        for (;;) {
            int r = (int)read(in, buf, CH);
            if (r < 0) { s_why = "couldn't be read"; break; }
            if (!r) { ok = n == (uint64_t)st.st_size; if (!ok) s_why = "couldn't be read"; break; }
            if (write(out, buf, (size_t)r) != r) { s_why = "couldn't be written"; break; }
            n += (uint64_t)r; s_bytes_done += (uint64_t)r; progress();
            if (!carry_on()) { s_why = NULL; break; }
        }
        if (close(out)) { ok = false; s_why = "couldn't be written"; }
        struct stat chk;
        if (ok && (stat(dst, &chk) || chk.st_size != st.st_size)) { ok = false; s_why = "couldn't be written"; }
        if (!ok) unlink(dst);                                              /* never leave half a file */
    } else s_why = in < 0 ? "couldn't be read" : "couldn't be written";
    if (in >= 0) close(in);
    return ok;
}
static void set_item(const char *p) { const char *s = strrchr(p, '/'); snprintf(s_item, sizeof(s_item), "%s", s ? s + 1 : p); }
static bool remove_tree(char *p, int depth)
{
    size_t n = strlen(p); struct stat st;
    if (stat(p, &st)) return false;
    if (S_ISDIR(st.st_mode)) {
        DIR *d = opendir(p); struct dirent *e; bool ok = d && depth < DEPTH;
        while (ok && (e = readdir(d))) {
            if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
            ok = join(p, e->d_name) && remove_tree(p, depth + 1); p[n] = 0;
        }
        if (d) closedir(d);
        if (!ok || rmdir(p)) return false;
    } else { set_item(p); if (unlink(p)) return false; }
    s_items_done++; progress();
    return carry_on();
}
static bool copy_tree(char *src, char *dst, int depth)
{
    set_item(src); s_items_done++;
    if (!is_dir(src)) return copy_file(src, dst);
    if (mkdir(dst, 0777)) { s_why = "couldn't be written"; return false; }
    DIR *d = opendir(src); struct dirent *e; bool ok = d && depth < DEPTH; size_t a = strlen(src), b = strlen(dst);
    if (!ok) s_why = "couldn't be read";
    while (ok && (e = readdir(d))) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        if (!join(src, e->d_name) || !join(dst, e->d_name)) { s_why = "has a path that's too long"; ok = false; }
        else ok = copy_tree(src, dst, depth + 1);
        src[a] = 0; dst[b] = 0;
    }
    if (d) closedir(d);
    return ok;
}

/* The player must let go of a file before it is moved or deleted: FatFs does
 * not protect open files. */
static void release(const char *path)
{
    if (!music_uses(path)) return;
    music_release();
    for (int i = 0; i < 400 && music_uses(path); i++) anastasia_host_worker_yield();
}

static void job_delete(void)
{
    char p[FILES_PATH], base[FILES_PATH]; int done = 0; bool failed = false;
    s_doing = "Deleting"; s_by_items = true; s_items = s_items_done = 0; s_bytes = 0;
    strcpy(base, s_dir);
    const char *n = s_job.names;
    for (int i = 0; i < s_job.n && !s_cancel; i++, n += strlen(n) + 1) { strcpy(p, base); if (join(p, n)) measure(p, 0); }
    n = s_job.names;
    for (int i = 0; i < s_job.n && !s_cancel; i++, n += strlen(n) + 1) {
        strcpy(p, base);
        if (!join(p, n)) { failed = true; continue; }
        release(p);
        if (remove_tree(p, 0)) done++; else if (!s_cancel) { failed = true; say(false, "Couldn't delete all of %s", n); }
    }
    char k[16]; snprintf(k, sizeof(k), "%d", done);
    if (s_cancel) say(false, "Stopped. Some items were already deleted.", "");
    else if (!failed) say(true, done == 1 ? "Deleted %s item" : "Deleted %s items", k);
}

static void job_paste(void)
{
    char src[FILES_PATH], dst[FILES_PATH], to[FILES_PATH]; int done = 0;
    strcpy(to, s_dir);                                                     /* fixed now: browsing may continue */
    s_doing = s_clip_cut ? "Moving" : "Copying";
    s_by_items = s_clip_cut; s_items = s_items_done = 0; s_bytes = s_bytes_done = 0;
    const char *n = s_clip;
    for (int i = 0; i < s_clip_n; i++, n += strlen(n) + 1) {
        strcpy(src, s_clip_dir);
        if (!join(src, n) || !exists(src)) { say(false, "%s isn't there any more.", n); return; }
        if (is_dir(src) && inside(to, src)) { say(false, "Can't put %s inside itself.", n); return; }
        if (!s_clip_cut && !measure(src, 0)) { say(false, s_cancel ? "Cancelled." : "Couldn't read %s", n); return; }
    }
    if (s_clip_cut) s_items = s_clip_n;
    else {
        uint64_t total = 0, avail = 0;
        if (anastasia_host_card_space(&total, &avail) && s_bytes + (uint64_t)s_items * 32768 > avail) {
            say(false, "Not enough free space on the card.", ""); return;
        }
    }
    n = s_clip;
    for (int i = 0; i < s_clip_n && !s_cancel; i++, n += strlen(n) + 1) {
        strcpy(src, s_clip_dir); join(src, n);
        bool folder = is_dir(src);
        if (s_clip_cut && !strcasecmp(s_clip_dir, to)) { done++; continue; }   /* moved to where it already is */
        if (!free_name(to, n, folder, dst)) { say(false, "Couldn't find a free name for %s", n); return; }
        s_why = "couldn't be written";
        if (s_clip_cut) {
            set_item(src); release(src);
            if (rename(src, dst)) { say(false, "Couldn't move %s", n); return; }
            s_items_done++; progress(); carry_on();
        } else {
            char top[FILES_PATH]; strcpy(top, dst);
            if (!copy_tree(src, dst, 0)) {
                if (exists(top)) { bool c = s_cancel; s_cancel = false; remove_tree(top, 0); s_cancel = c; }   /* undo this item */
                if (s_cancel) break;
                char m[100]; snprintf(m, sizeof(m), "%.60s %s", s_item, s_why ? s_why : "failed");
                say(false, "Copy stopped: %s", m); return;
            }
        }
        done++;
    }
    if (s_cancel) { say(false, "Cancelled.", ""); return; }
    char k[16]; snprintf(k, sizeof(k), "%d", done);
    say(true, s_clip_cut ? (done == 1 ? "Moved %s item" : "Moved %s items") : (done == 1 ? "Copied %s item" : "Copied %s items"), k);
    if (s_clip_cut) { free(s_clip); s_clip = NULL; s_clip_n = 0; }
}

static bool utf8_ok(const uint8_t *s, size_t n)
{
    for (size_t i = 0; i < n; ) {
        int k = s[i] < 0x80 ? 0 : (s[i] & 0xE0) == 0xC0 ? 1 : (s[i] & 0xF0) == 0xE0 ? 2 : (s[i] & 0xF8) == 0xF0 ? 3 : -1;
        if (k < 0 || i + (size_t)k >= n + (k == 0)) return false;
        for (int j = 1; j <= k; j++) if ((s[i + (size_t)j] & 0xC0) != 0x80) return false;
        i += (size_t)k + 1;
    }
    return true;
}
static void job_read(void)
{
    char p[FILES_PATH]; files_full_path(s_job.a, p); s_doing = "Opening";
    if (!s_text) s_text = anastasia_host_alloc(FILES_TEXT + 1);
    struct stat st; int f = s_text && !stat(p, &st) ? open(p, O_RDONLY) : -1;
    int n = f >= 0 ? (int)read(f, s_text, FILES_TEXT) : -1;
    if (f >= 0) close(f);
    if (n < 0) { s_view = VIEW_FAILED; say(false, "Couldn't open %s", s_job.a); return; }
    s_ro = st.st_size > n;                                                 /* longer files: first part, read only */
    while (s_ro && n && (s_text[n] & 0xC0) == 0x80) n--;                   /* don't cut a character in half */
    if (memchr(s_text, 0, (size_t)n) || !utf8_ok((uint8_t *)s_text, (size_t)n)) {
        bool bin = memchr(s_text, 0, (size_t)n); s_ro = true;
        if (bin) { s_view = VIEW_FAILED; say(false, "%s isn't a text file", s_job.a); return; }
        for (int i = 0; i < n; i++) if ((uint8_t)s_text[i] >= 0x80) s_text[i] = '?';     /* an older encoding */
    }
    s_text[n] = 0; s_crlf = false;
    char *w = s_text;
    for (char *r = s_text; *r; r++) { if (r[0] == '\r' && r[1] == '\n') { s_crlf = true; continue; } *w++ = *r; }
    *w = 0;
    s_view = VIEW_TEXT; s_msg[0] = 0; s_ok = true;
}
static void job_save(void)
{
    char p[FILES_PATH], t[FILES_PATH]; files_full_path(s_job.a, p); s_doing = "Saving";
    files_full_path("~anastasia.tmp", t);
    FILE *f = p[0] && t[0] ? fopen(t, "wb") : NULL; bool ok = f != NULL;
    for (const char *c = s_savetext; ok && *c; c++) {
        if (*c == '\n' && s_crlf) ok = fputc('\r', f) != EOF;
        ok = ok && fputc(*c, f) != EOF;
    }
    if (f && fclose(f)) ok = false;
    /* The old version goes only once the new one is safely on the card. */
    if (ok) { unlink(p); ok = !rename(t, p); } else unlink(t);
    free(s_savetext); s_savetext = NULL;
    say(ok, ok ? "Saved %s" : "Couldn't save %s", s_job.a);
}
static void job_image(void)
{
    char p[FILES_PATH]; files_full_path(s_job.a, p); s_doing = "Opening";
    struct stat st; bool ok = false; uint8_t *d = NULL;
    free(s_img); s_img = NULL;
    if (!stat(p, &st) && st.st_size > 64 && st.st_size < 16 * 1024 * 1024) {
        d = anastasia_host_alloc((size_t)st.st_size);
        s_img = anastasia_host_alloc((size_t)(s_job.w * s_job.h) * 2);
        int f = d && s_img ? open(p, O_RDONLY) : -1; size_t n = 0; int r = 1;
        while (f >= 0 && n < (size_t)st.st_size && (r = (int)read(f, d + n, (size_t)st.st_size - n > 65536 ? 65536 : (size_t)st.st_size - n)) > 0) {
            n += (size_t)r; s_pct = (int)(n * 100 / (size_t)st.st_size); if (!carry_on()) break;
        }
        if (f >= 0) close(f);
        ok = n == (size_t)st.st_size && photo_fit(d, n, s_job.w, s_job.h, s_img);
    }
    free(d);
    s_view = ok ? VIEW_IMAGE : VIEW_FAILED;
    if (ok) { s_msg[0] = 0; s_ok = true; } else say(false, "Couldn't show %s", s_job.a);
}

static bool is_mp3(const char *n) { size_t l = strlen(n); return l > 4 && !strcasecmp(n + l - 4, ".mp3"); }

bool files_step(void)
{
    if (s_nav) { do_nav(); return true; }
    if (s_busy) {
        char p[FILES_PATH], q[FILES_PATH]; bool relist = true;
        files_full_path(s_job.a, p);
        if (s_state != FILES_READY) say(false, "The card isn't ready.", "");
        else switch (s_job.op) {
        case J_MKDIR:
            if (exists(p)) say(false, "%s already exists here.", s_job.a);
            else { bool ok = !mkdir(p, 0777); say(ok, ok ? "Created %s" : "Couldn't create %s", s_job.a); }
            break;
        case J_TEXTNEW: {
            int f = exists(p) ? -2 : open(p, O_WRONLY | O_CREAT | O_EXCL, 0666);
            if (f >= 0) close(f);
            say(f >= 0, f >= 0 ? "Created %s" : f == -2 ? "%s already exists here." : "Couldn't create %s", s_job.a);
            break; }
        case J_RENAME:
            files_full_path(s_job.b, q);
            if (!p[0] || !q[0]) say(false, "That name makes the path too long.", "");
            else if (strcasecmp(p, q) && exists(q)) say(false, "%s already exists here.", s_job.b);
            else {
                release(p);
                bool ok = !rename(p, q); say(ok, ok ? "Renamed to %s" : "Couldn't rename to %s", s_job.b);
                if (ok && (is_mp3(s_job.a) || is_mp3(s_job.b) || is_dir(q))) music_mark_stale();
            }
            break;
        case J_DELETE: job_delete(); free(s_job.names); s_job.names = NULL; music_mark_stale(); break;
        case J_PASTE:  job_paste(); music_mark_stale(); break;
        case J_READ:   job_read();  relist = false; break;
        case J_IMAGE:  job_image(); relist = false; break;
        case J_SAVE:   job_save();  break;
        }
        s_busy = false; s_result++;
        if (relist && s_state == FILES_READY && !s_nav) { s_navto[0] = 0; do_nav(); }
        return true;
    }
    if (s_space_due) {                                                     /* can take a moment: after the list is up */
        s_space_due = false;
        uint64_t t = 0, f = 0;
        if (anastasia_host_card_space(&t, &f)) { s_total = t; s_free = f; }
        return true;
    }
    return false;
}
