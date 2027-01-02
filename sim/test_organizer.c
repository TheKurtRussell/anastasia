/* Organizer core tests: dates, repeats, alarms, saving. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "organizer.h"
#include "chime.h"
#include "anastasia_ui.h"
static struct { char name[16]; void *p; size_t n; } F[4];
void *anastasia_host_alloc(size_t n) { return malloc(n); }
void *anastasia_host_store_read(const char *n, size_t *len) {
    for (int i = 0; i < 4; i++) if (!strcmp(F[i].name, n)) { void *c = malloc(F[i].n); memcpy(c, F[i].p, F[i].n); *len = F[i].n; return c; }
    *len = 0; return NULL; }
bool anastasia_host_store_write(const char *n, const void *d, size_t len) {
    for (int i = 0; i < 4; i++) if (!F[i].name[0] || !strcmp(F[i].name, n)) {
        strcpy(F[i].name, n); free(F[i].p); F[i].p = malloc(len); memcpy(F[i].p, d, len); F[i].n = len; return true; }
    return false; }
static int bad;
#define OK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); bad++; } } while (0)
static int32_t T(int y, int m, int d, int h, int mi) { return org_day(y, m, d) * 1440 + h * 60 + mi; }
static int32_t at, occ;
/* run the clock minute by minute; returns when something first rings */
static int32_t run(int32_t from, int32_t to) { for (int32_t t = from; t <= to; t++) for (int k = 0; k < 2; k++) if (org_due(t, &at, &occ)) return t; return -1; }
static uint32_t add(int32_t when, int rep, int alert, int32_t now) {
    org_item_t i = { .when = when, .dated = 1, .repeat = rep, .alert = alert, .kind = ORG_REMINDER }; strcpy(i.title, "x"); return org_save_item(&i, now); }
static void reset(void) { for (int i = 0; i < 4; i++) { free(F[i].p); memset(&F[i], 0, sizeof(F[i])); } org_load(); }
int main(void) {
    for (int32_t d = -1000; d < 60000; d++) { int y, m, dd; org_civil(d, &y, &m, &dd); if (org_day(y, m, dd) != d) { OK(0); break; } }
    OK(org_weekday(org_day(2027, 1, 1)) == 5); OK(org_weekday(org_day(1970, 1, 1)) == 4);
    int32_t now = T(2027, 1, 1, 20, 0); uint32_t id;

    reset(); id = add(now + 30, ORG_ONCE, ORG_ALERT_0, now);                 /* rings on the minute */
    OK(run(now, now + 60) == now + 30); OK(occ == now + 30);
    OK(run(now + 31, now + 31) == now + 31);                                  /* stays due until handled */
    org_snooze(id, now + 31, 10); OK(run(now + 32, now + 90) == now + 41); OK(occ == now + 30);
    org_dismiss(id, now + 41, true); OK(run(now + 41, now + 5000) == -1); OK(org_find(id)->done);

    reset(); add(now + 30, ORG_ONCE, ORG_ALERT_15, now); OK(run(now, now + 60) == now + 15); OK(occ == now + 30);
    reset(); add(now + 5, ORG_ONCE, ORG_ALERT_15, now); OK(run(now, now + 60) == now + 5);   /* lead already gone */
    reset(); add(now - 5, ORG_ONCE, ORG_ALERT_0, now); OK(run(now, now + 600) == -1);        /* past: silent */
    reset(); add(now, ORG_ONCE, ORG_ALERT_0, now); OK(run(now, now + 5) == now);             /* this very minute */
    reset(); add(now + 5, ORG_ONCE, ORG_ALERT_NONE, now); OK(run(now, now + 60) == -1);

    reset(); id = add(now + 60, ORG_DAILY, ORG_ALERT_60, now);                /* daily, 1 h ahead */
    OK(run(now, now + 10) == now); org_dismiss(id, now, false);
    OK(run(now + 1, now + 3000) == now + 1440); OK(occ == now + 1500);
    org_dismiss(id, now + 1440, true); OK(run(now + 1441, now + 4000) == now + 2880);

    reset(); id = add(now + 10, ORG_WEEKDAYS, ORG_ALERT_0, now);              /* Fri, then Mon */
    OK(run(now, now + 20) == now + 10); org_dismiss(id, now + 10, false);
    OK(run(now + 11, now + 9000) == now + 10 + 3 * 1440);

    org_item_t m = { .when = T(2027, 1, 31, 9, 0), .dated = 1, .repeat = ORG_MONTHLY };
    OK(org_next_occurrence(&m, m.when) == T(2027, 2, 28, 9, 0));
    OK(org_next_occurrence(&m, T(2027, 2, 28, 9, 0)) == T(2027, 3, 31, 9, 0));
    m.repeat = ORG_YEARLY; m.when = T(2028, 2, 29, 9, 0);
    OK(org_next_occurrence(&m, m.when) == T(2029, 2, 28, 9, 0));
    m.when = T(2027, 1, 1, 9, 0); OK(org_next_occurrence(&m, m.when) == T(2028, 1, 1, 9, 0));

    reset(); id = add(now + 60, ORG_DAILY, ORG_ALERT_0, now); run(now, now + 5);   /* off for 3 days */
    org_load(); OK(org_count() == 1);
    OK(run(now + 3 * 1440, now + 3 * 1440 + 1) == now + 3 * 1440); OK(occ == now + 60 + 2 * 1440); OK(at == occ);
    org_dismiss(id, now + 3 * 1440, false); OK(run(now + 3 * 1440, now + 5 * 1440) == now + 60 + 3 * 1440);

    reset(); add(now + 600, ORG_ONCE, ORG_ALERT_0, now); run(now, now + 2);        /* one bad clock read */
    OK(!org_due(now + 90000, &at, &occ)); OK(!org_due(now + 3, &at, &occ)); OK(run(now + 3, now + 700) == now + 600);
    reset(); id = add(now + 600, ORG_ONCE, ORG_ALERT_0, now + 0); run(now + 50000, now + 50001); org_dismiss(id, now + 50001, false);
    OK(run(now, now + 700) == now + 600);                                          /* clock was ahead, corrected */

    reset(); id = add(now + 60, ORG_DAILY, ORG_ALERT_0, now); org_toggle_done(id, now);      /* tick early */
    OK(org_shown_time(org_find(id), now) == now + 1500); OK(run(now, now + 3000) == now + 1500);
    reset(); id = add(now + 60, ORG_ONCE, ORG_ALERT_0, now); org_toggle_done(id, now); OK(run(now, now + 99) == -1);
    org_toggle_done(id, now + 100); OK(run(now + 100, now + 200) == -1);
    org_item_t e = *org_find(id); strcpy(e.title, "renamed"); org_save_item(&e, now + 200); OK(run(now + 200, now + 210) == -1);
    e.when = now + 300; org_save_item(&e, now + 210); OK(run(now + 210, now + 400) == now + 300); OK(org_count() == 1);

    reset(); uint32_t a = org_note_save(0, "first", 1), b = org_note_save(0, "second\nline", 2);
    OK(org_note_at(0)->id == b); org_note_save(a, "first!", 3); OK(org_note_at(0)->id == a); OK(org_note_count() == 2);
    org_load(); OK(org_note_count() == 2); OK(!strcmp(org_note_find(a)->text, "first!")); OK(!strcmp(org_note_find(b)->text, "second\nline"));
    org_note_save(a, " \n", 4); OK(org_note_count() == 1); OK(org_note_save(0, "", 5) == 0);
    uint32_t c = org_note_save(0, "n", 6); OK(c != a && c != b);
    for (int i = 0; i < 400; i++) add(now + i, ORG_DAILY, 1, now); OK(org_count() == ORG_MAX_ITEMS);
    F[0].n -= 50; org_load(); F[0].n = F[1].n = 3; org_load(); OK(org_count() == 0);         /* damaged files */

    int16_t *pcm = malloc(CHIME_MAX * 2);
    for (int w = 0; w <= CHIME_COUNT; w++) { size_t n = chime_render(w, pcm); int pk = 0, clip = 0;
        for (size_t i = 0; i < n; i++) { int v = abs(pcm[i]); if (v > pk) pk = v; clip += v >= 32000; }
        printf("sound %d: %zu samples, peak %d, end %d\n", w, n, pk, pcm[n - 1]); OK(pk > 12000 && !clip && abs(pcm[n - 1]) < 400); }
    puts(bad ? "FAILED" : "organizer: ALL PASS"); return bad != 0;
}
