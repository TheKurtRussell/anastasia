/* Camera roll core. argv[1] = card folder prepared by test_photos.sh */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "photos.h"
#include "files.h"
#include "music.h"
static const char *root; static int fits; static size_t biggest;
void *anastasia_host_alloc(size_t n) { return malloc(n); }
const char *anastasia_host_card_mount(void) { return root; }
void anastasia_host_audio_flush(void) {} void anastasia_host_worker_yield(void) {}
bool anastasia_host_card_space(uint64_t *t, uint64_t *f) { *t = *f = 1 << 30; return true; }
void *anastasia_host_store_read(const char *n, size_t *l) { (void)n; *l = 0; return NULL; }
bool anastasia_host_store_write(const char *n, const void *d, size_t l) { (void)n; (void)d; (void)l; return false; }
bool anastasia_host_image_fit(const uint8_t *d, size_t n, int w, int h, uint16_t *o) {
    fits++; if (n > biggest) biggest = n; FILE *f = fopen("/tmp/tpimg", "wb"); fwrite(d, 1, n, f); fclose(f); char c[300];
    snprintf(c, 300, "convert /tmp/tpimg -resize %dx%d -background black -gravity center -extent %dx%d -depth 8 rgb:- 2>/dev/null", w, h, w, h);
    FILE *p = popen(c, "r"); uint8_t x[3]; int k = 0; while (k < w * h && fread(x, 1, 3, p) == 3) o[k++] = (uint16_t)((x[0] >> 3) << 11 | (x[1] >> 2) << 5 | x[2] >> 3); pclose(p); return k == w * h; }
static int bad; static photos_status_t st;
#define OK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); bad++; } } while (0)
static void run(void) { for (int i = 0; i < 400 && photos_step(); i++); photos_status(&st); }
static int find(const char *n) { for (int i = 0; i < st.count; i++) if (strstr(photos_at(i)->path, n)) return i; return -1; }
static char col(uint16_t v) { int r = v >> 11, g = (v >> 5) & 63, b = v & 31; return r > 20 && g < 20 && b < 12 ? 'R' : b > 20 && r < 12 && g < 20 ? 'B' : g > 30 && r < 12 && b < 12 ? 'G' : r > 20 && g > 40 && b < 12 ? 'Y' : '?'; }
int main(int argc, char **argv) {
    (void)argc; photos_load(); run(); OK(st.state == PHOTOS_NO_CARD); root = argv[1]; photos_load(); run(); OK(st.state == PHOTOS_READY);
    for (int i = 0; i < st.count; i++) printf("  %s\n", photos_at(i)->path);
    OK(st.count == 7 && find("notes") < 0 && find("junk") < 0 && find("sub/deep") >= 0); OK(find("o1.jpg") == 0);     /* newest first */
    /* corners must come out upright for every EXIF orientation: R top-left, G top-right, B bottom-left, Y bottom-right */
    const char *ON[] = { "o1.jpg", "o3.jpg", "o6.jpg", "o8.jpg" };
    for (int k = 0; k < 4; k++) { int i = find(ON[k]); bool f; photos_want_view(i, 400, 300); run(); const uint16_t *p = photos_view(i, &f); OK(p && !f);
        if (p) { char c[5] = { col(p[60 * 400 + 100]), col(p[60 * 400 + 300]), col(p[240 * 400 + 100]), col(p[240 * 400 + 300]), 0 }; if (strcmp(c, "RGBY")) { printf("FAIL %s corners %s\n", ON[k], c); bad++; } } }
    int c = find("o6.jpg"); photos_want_zoom(c); photos_want_view(c, 400, 300); run(); OK(photos_zoom(c) && col(photos_zoom(c)[120 * 800 + 200]) == 'R'); bool f;
    OK(photos_view(c + 1, &f) || f); OK(c == 0 || photos_view(c - 1, &f) || f);                                         /* neighbours ready */
    int b = find("broken"); photos_want_view(b, 400, 300); run(); OK(!photos_view(b, &f) && f);
    photos_want_view(-1, 0, 0); photos_want_thumbs(0, st.count - 1); run(); OK(photos_thumb(c)); if (photos_thumb(c)) { const uint16_t *t = photos_thumb(c); OK(col(t[30 * 160 + 30]) == 'R' && col(t[130 * 160 + 130]) == 'Y'); } OK(!photos_thumb(b));
    /* a saved shot: valid file, newest, date + thumbnail in EXIF, thumbnail used instead of the big picture */
    char cmd[400]; struct stat s; snprintf(cmd, 400, "%s/src.jpg", argv[2]); stat(cmd, &s); FILE *q = fopen(cmd, "rb"); size_t n = (size_t)s.st_size; uint8_t *j = malloc(n); fread(j, 1, n, q); fclose(q);
    snprintf(cmd, 400, "%s/small.jpg", argv[2]); q = fopen(cmd, "rb"); uint8_t th[20000]; size_t tn = fread(th, 1, sizeof(th), q); fclose(q);
    uint8_t *j2 = malloc(n); memcpy(j2, j, n); biggest = 0; OK(photos_save(j, n, th, tn)); run(); OK(st.saved == 1 && biggest == tn); OK(photos_save(j2, n, NULL, 0)); run(); OK(st.saved == 2 && !st.save_failed && st.count == 9 && st.saving == 0);
    int i2 = find("_2.jpg"), i1 = find("DCIM/IMG_"); OK(i2 >= 0 && i1 >= 0 && i1 < 2 && i2 < 2); OK(photos_thumb(find("o6.jpg")));       /* cache survived the new list */
    int ix = i2 == 0 ? 1 : 0; snprintf(cmd, 400, "identify -format '%%w %%h %%[EXIF:DateTimeOriginal] %%[EXIF:Model] %%[EXIF:Orientation]\\n' '%s' 2>&1", photos_at(ix)->path); system(cmd);
    OK(photos_thumb(ix));
    snprintf(cmd, 400, "test ! -e %s/DCIM/.saving.tmp", argv[1]); OK(!system(cmd));
    photos_delete(ix); run(); OK(st.count == 8); root = NULL; photos_save(malloc(100), 100, NULL, 0); run(); OK(st.save_failed && st.saving == 0);
    puts(bad ? "photos: FAILED" : "photos: ALL PASS"); return bad != 0;
}
