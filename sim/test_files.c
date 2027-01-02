/* File manager core, on a real folder tree: argv[1] = empty scratch folder. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "files.h"
#include "music.h"
static char R[256]; static const char *root; static uint64_t freeb = 1ull << 34; static int cancel_at, yields, nav_at; static int maxpct;
void *anastasia_host_alloc(size_t n) { return malloc(n); }
const char *anastasia_host_card_mount(void) { return root; }
void anastasia_host_audio_flush(void) {}
bool anastasia_host_card_space(uint64_t *t, uint64_t *f) { *t = 1ull << 35; *f = freeb; return true; }
bool anastasia_host_image_fit(const uint8_t *d, size_t n, int w, int h, uint16_t *o) { (void)n; (void)w; (void)h; (void)o; return d[0] == 0xFF; }
void *anastasia_host_store_read(const char *n, size_t *l) { (void)n; *l = 0; return NULL; }
bool anastasia_host_store_write(const char *n, const void *d, size_t l) { (void)n; (void)d; (void)l; return false; }
static files_status_t st;
void anastasia_host_worker_yield(void) { files_status(&st); if (st.percent > maxpct) maxpct = st.percent; if (++yields == cancel_at) files_cancel(); if (yields == nav_at) files_open("keep"); }
static int bad;
#define OK(c) do { if (!(c)) { printf("FAIL line %d: %s   [%s]\n", __LINE__, #c, st.message); bad++; } } while (0)
static bool run(void) { yields = 0; while (files_step()); files_status(&st); return st.result_ok; }
static void go(const char *n) { files_open(n); run(); }
static char *P(const char *p) { static char b[4][400]; static int k; k = (k + 1) & 3; snprintf(b[k], 400, "%s/%s", R, p); return b[k]; }
static bool has(const char *p) { struct stat s; return !stat(P(p), &s); }
static long size(const char *p) { struct stat s; return stat(P(p), &s) ? -1 : (long)s.st_size; }
static void put(const char *p, size_t n) { FILE *f = fopen(P(p), "wb"); for (size_t i = 0; i < n; i++) fputc((int)(i * 7 + i / 251), f); fclose(f); }
static bool same(const char *a, const char *b) { char c[900]; snprintf(c, sizeof(c), "cmp -s '%s' '%s'", P(a), P(b)); return !system(c); }
#define N(...) (const char *const[]){ __VA_ARGS__ }
int main(int argc, char **argv) {
    (void)argc; strcpy(R, argv[1]); go(""); OK(st.state == FILES_NO_CARD); root = R;
    mkdir(P("keep"), 0777); mkdir(P("a"), 0777); mkdir(P("a/sub"), 0777); put("a/one.bin", 200000); put("a/sub/two.txt", 10); put("a/.hid", 5); put("t10.txt", 1); put("t2.txt", 1); put(".secret", 1);
    go(""); OK(st.state == FILES_READY && st.count == 4 && st.root); OK(!strcmp(files_entry(0)->name, "a") && !strcmp(files_entry(2)->name, "t2.txt") && !strcmp(files_entry(3)->name, "t10.txt")); OK(st.free == freeb);
    go("a"); OK(!strcmp(st.dir, "/a") && st.count == 2 && !st.root); OK(files_entry(1)->size == 200000); go("sub"); go(".."); OK(!strcmp(st.dir, "/a")); go(".."); go(".."); OK(st.root);
    /* create, rename */
    OK(files_mkdir("New")); OK(!files_mkdir("x")); OK(run() && has("New")); files_mkdir("New"); OK(!run()); files_new_text("n.txt"); OK(run() && size("n.txt") == 0);
    files_rename("t2.txt", "t10.txt"); OK(!run() && has("t2.txt")); files_rename("t2.txt", "T2.txt"); OK(run() && has("T2.txt") && !has("t2.txt"));
    OK(files_bad_name("a/b") && files_bad_name("") && files_bad_name("x.") && files_bad_name(" x") && !files_bad_name("Ok name (1).txt"));
    /* copy a folder (hidden files too), twice: never overwrites */
    files_clip_set(N("a", "t10.txt"), 2, false); go("keep"); maxpct = 0; files_paste(); OK(run()); OK(maxpct >= 90); OK(same("a/one.bin", "keep/a/one.bin") && has("keep/a/sub/two.txt") && has("keep/a/.hid") && has("a/one.bin"));
    files_paste(); OK(run() && has("keep/a (2)/one.bin") && has("keep/t10 (2).txt")); OK(st.clip == 2);
    go(".."); files_paste(); OK(run() && has("a (2)/sub/two.txt") && has("t10 (2).txt"));
    /* into itself: refused, nothing changed */
    go("a"); files_paste(); OK(!run() && !has("a/a")); go("sub"); files_paste(); OK(!run()); go(".."); go("..");
    files_clip_set(N("a"), 1, true); go("a"); go("sub"); files_paste(); OK(!run() && has("a/sub/two.txt")); go(".."); go("..");
    /* move; move onto itself is harmless */
    files_clip_set(N("t10.txt"), 1, true); files_paste(); OK(run() && has("t10.txt") && !has("t10 (3).txt"));
    files_clip_set(N("a (2)", "t10.txt"), 2, true); go("New"); files_paste(); OK(run() && has("New/a (2)/one.bin") && !has("a (2)") && !has("t10.txt") && st.clip == 0); go("..");
    /* no room; cancelled half way: no leftovers, source intact; browsing during a copy */
    files_clip_set(N("a"), 1, false); go("New"); freeb = 1000; files_paste(); OK(!run() && !has("New/a")); freeb = 1ull << 34;
    cancel_at = 9; files_paste(); OK(!run()); OK(!has("New/a") && has("a/one.bin")); cancel_at = 0;
    go(".."); nav_at = 7; files_clip_set(N("a"), 1, false); go("New"); files_paste(); run(); nav_at = 0; OK(has("New/a/one.bin") && !has("New/keep/a")); go("..");
    files_clip_set(N("gone"), 1, false); files_paste(); OK(!run());
    /* text: edit, keep CRLF, refuse binary, big file read only */
    FILE *f = fopen(P("w.txt"), "wb"); fputs("one\r\ntw\xC3\xB6\r\n", f); fclose(f); files_view_text("w.txt"); run(); OK(st.view == VIEW_TEXT && !st.view_readonly && !strcmp(files_text(), "one\ntw\xC3\xB6\n"));
    files_save_text("w.txt", "one\nthree\n"); OK(run() && size("w.txt") == 12 && !has("~anastasia.tmp")); files_view_text("a/one.bin"); run(); OK(st.view == VIEW_FAILED);
    f = fopen(P("big.log"), "wb"); for (int i = 0; i < 9000; i++) fputs("\xC3\xB6\n", f); fclose(f); files_view_text("big.log"); run(); OK(st.view == VIEW_TEXT && st.view_readonly && strlen(files_text()) >= FILES_TEXT - 3);
    /* delete */
    files_delete(N("keep", "New", "w.txt"), 3); OK(run() && !has("keep") && !has("New") && !has("w.txt") && has("a/one.bin") && has(".secret")); files_delete(N("nope"), 1); OK(!run());
    /* folder vanishes; card pulled mid-way */
    go("a"); system(({ static char c[300]; snprintf(c, 300, "rm -r '%s'", P("a")); c; })); go(""); OK(st.root && st.state == FILES_READY); root = NULL; go(""); OK(st.state == FILES_NO_CARD); files_mkdir("z"); OK(!run());
    puts(bad ? "files: FAILED" : "files: ALL PASS"); return bad != 0;
}
