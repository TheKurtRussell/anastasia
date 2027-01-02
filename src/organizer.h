/*
 * Organizer core: calendar events, reminders and notes — dates, repeats, alarm
 * scheduling and saving. No LVGL, no hardware: storage goes through the host
 * hooks, and the current time is always passed in, so it is testable anywhere.
 *
 * Times are local wall-clock minutes since 1970-01-01 00:00.
 */
#ifndef ORGANIZER_H
#define ORGANIZER_H
#include <stdbool.h>
#include <stdint.h>

#define ORG_NEVER     INT32_MAX
#define ORG_MAX_ITEMS 300
#define ORG_MAX_NOTES 200
#define ORG_TITLE_LEN 96
#define ORG_NOTE_LEN  4000

enum { ORG_EVENT, ORG_REMINDER };
enum { ORG_ONCE, ORG_DAILY, ORG_WEEKDAYS, ORG_WEEKLY, ORG_MONTHLY, ORG_YEARLY };
enum { ORG_ALERT_NONE, ORG_ALERT_0, ORG_ALERT_5, ORG_ALERT_15, ORG_ALERT_60, ORG_ALERT_DAY, ORG_ALERT_COUNT };

typedef struct {
    uint32_t id;
    int32_t  when;        /* first occurrence                              */
    int32_t  handled;     /* alerts up to this moment have been dealt with */
    int32_t  done_upto;   /* repeating: occurrences up to here are done    */
    int32_t  snooze;      /* extra one-off alert time, 0 = none            */
    uint8_t  kind, dated, repeat, alert, done;
    char     title[ORG_TITLE_LEN];
} org_item_t;

typedef struct { uint32_t id; int32_t updated; char *text; } org_note_t;

/* dates */
int32_t org_day(int y, int m, int d);                       /* days since 1970 */
void    org_civil(int32_t day, int *y, int *m, int *d);
int     org_days_in_month(int y, int m);
static inline int org_weekday(int32_t day) { return (int)(((day % 7) + 11) % 7); }  /* 0 = Sunday */

/* events + reminders */
void        org_load(void);
int         org_count(void);
org_item_t *org_at(int i);
org_item_t *org_find(uint32_t id);
uint32_t    org_save_item(const org_item_t *in, int32_t now);   /* id 0 = new; returns 0 if full */
void        org_delete(uint32_t id);
bool        org_occurs_on(const org_item_t *it, int32_t day);
int32_t     org_next_occurrence(const org_item_t *it, int32_t after);   /* first one > after */
int32_t     org_shown_time(const org_item_t *it, int32_t now);          /* the date to list it under */
void        org_toggle_done(uint32_t id, int32_t now);

/* alarms: call every second; returns the item whose alert is due, or NULL.
 * It stays due until dismissed or snoozed. */
org_item_t *org_due(int32_t now, int32_t *alert_at, int32_t *occurrence);
void        org_dismiss(uint32_t id, int32_t now, bool mark_done);
void        org_snooze(uint32_t id, int32_t now, int minutes);

/* notes (newest first) */
int         org_note_count(void);
org_note_t *org_note_at(int i);
org_note_t *org_note_find(uint32_t id);
uint32_t    org_note_save(uint32_t id, const char *text, int32_t now);  /* empty text deletes */
#endif
