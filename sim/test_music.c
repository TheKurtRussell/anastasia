/* Music core: library, tags, decoding, seeking, play order. argv[1] = a card folder (see test_music.sh). */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "music.h"
static const char *root; static int arts; static size_t artlen; static int flushes;
void *anastasia_host_alloc(size_t n) { return malloc(n); }
const char *anastasia_host_card_mount(void) { return root; }
void anastasia_host_audio_flush(void) { flushes++; }
void anastasia_host_worker_yield(void) {}
bool anastasia_host_image_fit(const uint8_t *d, size_t n, int w, int h, uint16_t *o) {
    (void)w; (void)h; (void)o; arts++; artlen = n;
    return (d[0] == 0xFF && d[1] == 0xD8 && d[n - 2] == 0xFF && d[n - 1] == 0xD9) || !memcmp(d + 1, "PNG", 3); }
static int bad;
#define OK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); bad++; } } while (0)
static int16_t pcm[MUSIC_PCM]; static music_status_t st;
static int step(void) { int r, n = music_step(pcm, &r); music_status(&st); return n; }
static int find(const char *t) { for (int i = 0; i < st.count; i++) if (!strcmp(music_track(i)->title, t)) return i; return -1; }
/* dominant tone by zero crossings over the next half second */
static double tone(void) { int r = 44100, x = 0, tot = 0; int16_t last = 0; while (tot < r / 2) { int n = music_step(pcm, &r); if (!n) return 0; for (int i = 0; i < n; i++) { int16_t v = pcm[2 * i]; if ((v >= 0) != (last >= 0)) x++; last = v; } tot += n; } return x / 2.0 / ((double)tot / r); }
int main(int argc, char **argv) {
    (void)argc; music_scan(); step(); OK(st.library == MUSIC_NO_CARD); root = argv[1];
    music_scan(); music_status(&st); OK(st.library == MUSIC_SCANNING); OK(!music_track(0)); step();
    OK(st.library == MUSIC_READY);
    for (int i = 0; i < st.count; i++) { const music_track_t *t = music_track(i); printf("  %d %-30s | %s | %s | %d\n", i, t->title, t->artist, t->album, t->number); }
    OK(st.count == 7); OK(!strcmp(music_track(0)->title, "Cafe del Mar - \"Live\"")); OK(music_track(1)->number == 2);
    int a = 0, b = 1, low = find("Low Rate"), nt = find("No Tags Here"), br = find("broken"), ev = find("evil"); OK(low >= 0 && nt >= 0 && br >= 0 && ev >= 0);
    int v0, v; music_art(&v0);
    music_play(b); OK(step() > 0); OK(st.playing && st.current == b); OK(st.dur == 30); OK(music_art(&v) && v != v0); OK(fabs(tone() - 440) < 6);
    music_seek(20); step(); OK(st.pos == 20); OK(fabs(tone() - 440) < 6);
    music_play(a); step(); OK(st.dur == 25); OK(music_art(&v)); OK(fabs(tone() - 550) < 8);            /* VBR, PNG art, ID3v2.4 */
    music_seek(20); long left = 0; int r = 0, n; step(); while (st.current == a && (n = music_step(pcm, &r)) >= 0) { left += n; music_status(&st); }
    printf("  VBR seek to 20 of 25: %.2f s left\n", left / 44100.0); OK(fabs(left / 44100.0 - 5) < 0.6); OK(st.current == b && st.playing);   /* rolled on */
    music_play(low); step(); OK(st.dur == 12); r = 0; music_step(pcm, &r); OK(r == 22050); OK(pcm[200] == pcm[201]); OK(fabs(tone() - 660) < 10);
    music_play(nt); step(); OK(st.dur == 10); OK(!music_art(&v)); OK(fabs(tone() - 330) < 6);
    music_toggle(); OK(!step()); OK(!st.playing); int p = st.pos; music_toggle(); OK(step()); OK(st.playing && st.pos - p <= 1);
    music_hold(true); OK(!step()); OK(st.playing); music_hold(false); OK(step());
    music_prev(); step(); OK(st.current != nt || st.pos == 0);
    music_play(b); step(); music_seek(10); step(); music_prev(); step(); OK(st.current == b && st.pos == 0); music_prev(); step(); OK(st.current == a);
    music_play(ev); step(); OK(!st.playing && st.failed); music_play(br); for (int i = 0; i < 50; i++) step();
    music_set_repeat(MUSIC_REPEAT_ONE); music_play(nt); long f = 0; for (int i = 0; i < 300; i++) f += step(); OK(st.current == nt && st.playing); OK(f > 44100 * 20);
    music_set_repeat(MUSIC_REPEAT_ALL); for (int i = 0; i < 3000; i++) step(); OK(st.playing);
    music_set_repeat(MUSIC_REPEAT_OFF); music_play(st.count - 1); for (int i = 0; i < 3000 && (step() || st.playing); i++); OK(!st.playing);
    music_play(b); step(); music_set_shuffle(true); step(); OK(st.current == b); int seen = 1 << b;
    for (int i = 0; i < 12; i++) { music_next(); step(); seen |= 1 << st.current; } OK((seen & 0x63) == 0x63);
    music_scan(); step(); step(); OK(st.library == MUSIC_READY && st.current == -1 && !st.playing);
    puts(bad ? "music: FAILED" : "music: ALL PASS"); return bad != 0;
}
