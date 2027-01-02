#include <stdlib.h>
#include <string.h>
#include "organizer.h"
#include "anastasia_ui.h"      /* host storage hooks */

static const int LEAD[ORG_ALERT_COUNT] = { 0, 0, 5, 15, 60, 1440 };   /* minutes before */

/* ---- dates --------------------------------------------------------------- */
int32_t org_day(int y, int m, int d)
{
    y -= m <= 2;
    int era = (y >= 0 ? y : y - 399) / 400, yoe = y - era * 400;
    int doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    return era * 146097 + yoe * 365 + yoe / 4 - yoe / 100 + doy - 719468;
}
void org_civil(int32_t z, int *y, int *m, int *d)
{
    z += 719468;
    int era = (z >= 0 ? z : z - 146096) / 146097, doe = z - era * 146097;
    int yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    int doy = doe - (365 * yoe + yoe / 4 - yoe / 100), mp = (5 * doy + 2) / 153;
    *d = doy - (153 * mp + 2) / 5 + 1;
    *m = mp < 10 ? mp + 3 : mp - 9;
    *y = yoe + era * 400 + (*m <= 2);
}
int org_days_in_month(int y, int m)
{
    static const uint8_t N[] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
    return m == 2 && ((y % 4 == 0 && y % 100) || y % 400 == 0) ? 29 : N[m - 1];
}

/* ---- store --------------------------------------------------------------- */
#define ITEMS_MAGIC 0x3149524Fu     /* "ORI1" */
#define NOTES_MAGIC 0x314E524Fu     /* "ORN1" */
typedef struct { uint32_t magic, rec_size, count, next_id; } hdr_t;

static org_item_t *s_items;  static int s_n;  static uint32_t s_next_id = 1;
static int32_t    *s_next;                       /* each item's next alert (derived, not saved) */
static org_note_t  s_notes[ORG_MAX_NOTES]; static int s_nn; static uint32_t s_next_note = 1;
static int32_t     s_last, s_jump;               /* clock sanity, see org_due */

static void reschedule(int i);

static void items_write(void)
{
    size_t n = sizeof(hdr_t) + (size_t)s_n * sizeof(org_item_t);
    uint8_t *b = anastasia_host_alloc(n);
    if (!b) return;
    hdr_t h = { ITEMS_MAGIC, sizeof(org_item_t), (uint32_t)s_n, s_next_id };
    memcpy(b, &h, sizeof(h)); memcpy(b + sizeof(h), s_items, (size_t)s_n * sizeof(org_item_t));
    anastasia_host_store_write("items", b, n);
    free(b);
}

static void notes_write(void)
{
    size_t n = sizeof(hdr_t);
    for (int i = 0; i < s_nn; i++) n += 12 + strlen(s_notes[i].text);
    uint8_t *b = anastasia_host_alloc(n), *p = b;
    if (!b) return;
    hdr_t h = { NOTES_MAGIC, 0, (uint32_t)s_nn, s_next_note };
    memcpy(p, &h, sizeof(h)); p += sizeof(h);
    for (int i = 0; i < s_nn; i++) {
        uint32_t len = (uint32_t)strlen(s_notes[i].text);
        memcpy(p, &s_notes[i].id, 4); memcpy(p + 4, &s_notes[i].updated, 4); memcpy(p + 8, &len, 4);
        memcpy(p + 12, s_notes[i].text, len); p += 12 + len;
    }
    anastasia_host_store_write("notes", b, n);
    free(b);
}

void org_load(void)
{
    s_n = s_nn = 0; s_last = s_jump = 0;
    if (!s_items) s_items = anastasia_host_alloc(ORG_MAX_ITEMS * sizeof(org_item_t));
    if (!s_next)  s_next  = anastasia_host_alloc(ORG_MAX_ITEMS * sizeof(int32_t));

    size_t n = 0; hdr_t h;
    uint8_t *b = anastasia_host_store_read("items", &n);
    if (b && s_items && s_next && n >= sizeof(h)) {
        memcpy(&h, b, sizeof(h));
        if (h.magic == ITEMS_MAGIC && h.rec_size >= 24 && h.count <= ORG_MAX_ITEMS &&
            n >= sizeof(h) + (size_t)h.count * h.rec_size) {
            /* Copy by the saved record size, so new fields can be appended later. */
            size_t rec = h.rec_size < sizeof(org_item_t) ? h.rec_size : sizeof(org_item_t);
            for (uint32_t i = 0; i < h.count; i++) {
                org_item_t *it = &s_items[s_n];
                memset(it, 0, sizeof(*it));
                memcpy(it, b + sizeof(h) + i * h.rec_size, rec);
                it->title[ORG_TITLE_LEN - 1] = 0;
                if (!it->id || it->repeat > ORG_YEARLY || it->alert >= ORG_ALERT_COUNT) continue;
                reschedule(s_n++);
            }
            s_next_id = h.next_id;
        }
    }
    free(b);

    b = anastasia_host_store_read("notes", &n);
    if (b && n >= sizeof(h)) {
        memcpy(&h, b, sizeof(h));
        uint8_t *p = b + sizeof(h), *end = b + n;
        if (h.magic == NOTES_MAGIC) {
            for (uint32_t i = 0; i < h.count && s_nn < ORG_MAX_NOTES && end - p >= 12; i++) {
                uint32_t len; memcpy(&len, p + 8, 4);
                if (len > (uint32_t)(end - p - 12)) break;
                org_note_t *t = &s_notes[s_nn];
                if (!(t->text = anastasia_host_alloc(len + 1))) break;
                memcpy(&t->id, p, 4); memcpy(&t->updated, p + 4, 4);
                memcpy(t->text, p + 12, len); t->text[len] = 0;
                p += 12 + len; s_nn++;
            }
            s_next_note = h.next_id;
        }
    }
    free(b);
}

/* ---- items --------------------------------------------------------------- */
int org_count(void) { return s_n; }
org_item_t *org_at(int i) { return &s_items[i]; }
static int index_of(uint32_t id)
{
    for (int i = 0; i < s_n; i++) if (s_items[i].id == id) return i;
    return -1;
}
org_item_t *org_find(uint32_t id) { int i = index_of(id); return i < 0 ? NULL : &s_items[i]; }

bool org_occurs_on(const org_item_t *it, int32_t day)
{
    int32_t start = it->when / 1440;
    if (!it->dated || day < start) return false;
    int y, m, d, y0, m0, d0;
    switch (it->repeat) {
        case ORG_ONCE:     return day == start;
        case ORG_DAILY:    return true;
        case ORG_WEEKDAYS: { int w = org_weekday(day); return w >= 1 && w <= 5; }
        case ORG_WEEKLY:   return (day - start) % 7 == 0;
    }
    org_civil(day, &y, &m, &d); org_civil(start, &y0, &m0, &d0);
    if (it->repeat == ORG_YEARLY && m != m0) return false;
    int last = org_days_in_month(y, m);               /* the 31st falls on the last day of short months */
    return d == (d0 < last ? d0 : last);
}

int32_t org_next_occurrence(const org_item_t *it, int32_t after)
{
    if (!it->dated) return ORG_NEVER;
    if (it->repeat == ORG_ONCE) return it->when > after ? it->when : ORG_NEVER;
    int32_t start = it->when / 1440, tod = it->when % 1440;
    int32_t day = after < it->when ? start : after / 1440;
    for (int i = 0; i < 368; i++, day++)
        if (day * 1440 + tod > after && org_occurs_on(it, day)) return day * 1440 + tod;
    return ORG_NEVER;
}

int32_t org_shown_time(const org_item_t *it, int32_t now)
{
    if (!it->dated || it->repeat == ORG_ONCE) return it->dated ? it->when : ORG_NEVER;
    return org_next_occurrence(it, now - 1 > it->done_upto ? now - 1 : it->done_upto);
}

/* The occurrence whose alert comes next. */
static int32_t pending_occurrence(const org_item_t *it)
{
    int32_t from = it->handled + LEAD[it->alert];
    return org_next_occurrence(it, from > it->done_upto ? from : it->done_upto);
}

static void reschedule(int i)
{
    const org_item_t *it = &s_items[i];
    s_next[i] = ORG_NEVER;
    if (!it->dated || it->done || it->alert == ORG_ALERT_NONE) return;
    int32_t occ = pending_occurrence(it);
    if (occ != ORG_NEVER) s_next[i] = occ - LEAD[it->alert];
    if (it->snooze && it->snooze < s_next[i]) s_next[i] = it->snooze;
}

uint32_t org_save_item(const org_item_t *in, int32_t now)
{
    int i = in->id ? index_of(in->id) : -1;
    if (i < 0) {
        if (!s_items || !s_next || s_n >= ORG_MAX_ITEMS) return 0;
        i = s_n++; memset(&s_items[i], 0, sizeof(org_item_t));
        s_items[i].id = s_next_id++;
        s_items[i].when = -1;
    }
    org_item_t *it = &s_items[i];
    bool moved = it->when != in->when || it->repeat != in->repeat || it->alert != in->alert || it->dated != in->dated;
    it->kind = in->kind; it->dated = in->dated; it->repeat = in->dated ? in->repeat : ORG_ONCE;
    it->alert = in->alert; it->when = in->when;
    memcpy(it->title, in->title, ORG_TITLE_LEN); it->title[ORG_TITLE_LEN - 1] = 0;
    if (moved) {
        /* A new schedule: only alerts from this minute on count. */
        it->handled = now - 1; it->done_upto = 0; it->snooze = 0; it->done = 0;
        /* "15 min before" something 5 min away: that moment is gone, so alert at the time itself. */
        int32_t t = org_next_occurrence(it, now - 1);
        if (it->alert != ORG_ALERT_NONE && t != ORG_NEVER && t - LEAD[it->alert] < now) it->snooze = t;
    }
    reschedule(i);
    items_write();
    return it->id;
}

void org_delete(uint32_t id)
{
    int i = index_of(id);
    if (i < 0) return;
    memmove(&s_items[i], &s_items[i + 1], (size_t)(s_n - i - 1) * sizeof(org_item_t));
    memmove(&s_next[i], &s_next[i + 1], (size_t)(s_n - i - 1) * sizeof(int32_t));
    s_n--;
    items_write();
}

void org_toggle_done(uint32_t id, int32_t now)
{
    int i = index_of(id);
    if (i < 0) return;
    org_item_t *it = &s_items[i];
    if (it->repeat != ORG_ONCE) {                  /* repeating: tick off this one, move to the next */
        int32_t t = org_shown_time(it, now);
        if (t != ORG_NEVER) it->done_upto = t;
        it->snooze = 0;
    } else {
        it->done = !it->done;
        it->snooze = 0;
        if (!it->done && it->handled < now) it->handled = now;   /* un-ticking must not ring the past */
    }
    reschedule(i);
    items_write();
}

/* ---- alarms -------------------------------------------------------------- */
org_item_t *org_due(int32_t now, int32_t *alert_at, int32_t *occurrence)
{
    /* One bad clock read must not set off every alarm: a jump only counts once
     * two reads in a row agree on it. */
    if (!s_last || now < s_last || now > s_last + 2) {
        bool agreed = s_jump && now >= s_jump && now <= s_jump + 2;
        if (!agreed) { s_jump = now; return NULL; }
        if (s_last && now < s_last - 5)            /* clock was ahead and got corrected */
            for (int i = 0; i < s_n; i++) {
                if (s_items[i].handled >= now) s_items[i].handled = now - 1;
                reschedule(i);
            }
    }
    s_last = now; s_jump = 0;

    int best = -1;
    for (int i = 0; i < s_n; i++)
        if (s_next[i] <= now && (best < 0 || s_next[i] < s_next[best])) best = i;
    if (best < 0) return NULL;

    org_item_t *it = &s_items[best];
    *alert_at = s_next[best];
    /* The occurrence this is about; after a long power-off, the latest one. */
    int32_t t = (it->snooze && it->snooze <= now) ? it->snooze : pending_occurrence(it);
    if (it->snooze && it->snooze <= now) {
        int32_t o = it->when, from = it->snooze - 1440 > it->when ? it->snooze - 1440 : it->when - 1;
        for (int k = 0; k < 3; k++) { int32_t x = org_next_occurrence(it, from); if (x == ORG_NEVER || x > now + LEAD[it->alert]) break; o = from = x; }
        t = o;
    } else {
        for (int k = 0; k < 400; k++) {
            int32_t x = org_next_occurrence(it, t);
            if (x == ORG_NEVER || x - LEAD[it->alert] > now) break;
            t = x; *alert_at = x - LEAD[it->alert];
        }
    }
    *occurrence = t;
    return it;
}

void org_dismiss(uint32_t id, int32_t now, bool mark_done)
{
    int i = index_of(id);
    if (i < 0) return;
    org_item_t *it = &s_items[i];
    if (mark_done) {
        if (it->repeat == ORG_ONCE) it->done = 1;
        else {
            int32_t t = org_next_occurrence(it, (it->handled > it->done_upto ? it->handled : it->done_upto));
            for (int k = 0; k < 400 && t != ORG_NEVER && t <= now + LEAD[it->alert]; k++) {
                it->done_upto = t; t = org_next_occurrence(it, t);
            }
        }
    }
    it->handled = now; it->snooze = 0;
    reschedule(i);
    items_write();
}

void org_snooze(uint32_t id, int32_t now, int minutes)
{
    int i = index_of(id);
    if (i < 0) return;
    s_items[i].handled = now; s_items[i].snooze = now + minutes;
    reschedule(i);
    items_write();
}

/* ---- notes --------------------------------------------------------------- */
int org_note_count(void) { return s_nn; }
org_note_t *org_note_at(int i) { return &s_notes[i]; }
org_note_t *org_note_find(uint32_t id)
{
    for (int i = 0; i < s_nn; i++) if (s_notes[i].id == id) return &s_notes[i];
    return NULL;
}
uint32_t org_note_save(uint32_t id, const char *text, int32_t now)
{
    org_note_t *t = id ? org_note_find(id) : NULL;
    if (t && !strcmp(t->text, text)) return id;
    bool empty = text[strspn(text, " \n")] == 0;
    if (empty && !t) return 0;
    int i = t ? (int)(t - s_notes) : s_nn;
    if (empty) {
        free(t->text);
        memmove(t, t + 1, (size_t)(s_nn - i - 1) * sizeof(*t)); s_nn--;
        notes_write();
        return 0;
    }
    if (!t && s_nn >= ORG_MAX_NOTES) return 0;
    size_t len = strlen(text);
    char *copy = anastasia_host_alloc(len + 1);
    if (!copy) return id;
    memcpy(copy, text, len + 1);
    org_note_t nt = { t ? t->id : s_next_note++, now, copy };
    if (t) free(t->text); else s_nn++;
    memmove(&s_notes[1], &s_notes[0], (size_t)i * sizeof(nt));     /* newest first */
    s_notes[0] = nt;
    notes_write();
    return nt.id;
}
