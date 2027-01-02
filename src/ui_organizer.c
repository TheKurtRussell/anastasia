/*
 * Calendar, Notes, Reminders and the alarm popup. Pure LVGL.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "ui_internal.h"
#include "organizer.h"
#include "chime.h"

#define ORANGE 0xFF9F0A
#define RED    0xFF453A
#define F20 (&lv_font_montserrat_20)
#define F28 (&lv_font_montserrat_28)
#define F48 (&lv_font_montserrat_48)
#define TH  ui_theme()
#define ID_OF(e) ((uint32_t)(uintptr_t)lv_event_get_user_data(e))
#define AS_ID(x) ((void *)(uintptr_t)(x))

static const char *MON[12] = { "January", "February", "March", "April", "May", "June", "July",
                               "August", "September", "October", "November", "December" };
static const char *DOW[7]  = { "Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday" };
static const char *REPEAT_OPTS = "Never\nEvery day\nWeekdays\nEvery week\nEvery month\nEvery year";
static const char *REPEAT_TAG[] = { "", "Every day", "Weekdays", "Every week", "Every month", "Every year" };
static const char *ALERT_OPTS  = "No alarm\nAt the time\n5 minutes before\n15 minutes before\n1 hour before\n1 day before";

static void (*s_refresh)(void);                 /* redraw the visible list after an alarm is handled */

static int32_t now_min(void)
{
    anastasia_datetime_t d; ui_now(&d);
    return org_day(d.year, d.month, d.day) * 1440 + d.hour * 60 + d.minute;
}
static void fmt_time(int32_t t, char *o, size_t n)
{
    int m = t % 1440, h = m / 60;
    snprintf(o, n, "%d:%02d %s", h % 12 ? h % 12 : 12, m % 60, h < 12 ? "AM" : "PM");
}
static void fmt_day(int32_t day, int32_t today, char *o, size_t n)
{
    int y, m, d, y0, m0, d0; org_civil(day, &y, &m, &d); org_civil(today, &y0, &m0, &d0);
    if (day == today)          snprintf(o, n, "Today");
    else if (day == today + 1) snprintf(o, n, "Tomorrow");
    else if (day == today - 1) snprintf(o, n, "Yesterday");
    else if (y == y0)          snprintf(o, n, "%.3s, %.3s %d", DOW[org_weekday(day)], MON[m - 1], d);
    else                       snprintf(o, n, "%.3s, %.3s %d, %d", DOW[org_weekday(day)], MON[m - 1], d, y);
}

/* ---- small widgets ------------------------------------------------------- */
static lv_obj_t *plain(lv_obj_t *p, int x, int y, int w, int h)   /* invisible box that lets taps through */
{
    lv_obj_t *o = lv_obj_create(p);
    lv_obj_remove_style_all(o);
    lv_obj_set_pos(o, x, y); lv_obj_set_size(o, w, h);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    return o;
}
static lv_obj_t *button(lv_obj_t *p, const char *label, int x, int y, int w, int h, uint32_t bg, uint32_t fg,
                        lv_event_cb_t cb, void *ud)
{
    lv_obj_t *b = lv_button_create(p);
    lv_obj_set_pos(b, x, y); lv_obj_set_size(b, w, h);
    lv_obj_set_style_bg_color(b, lv_color_hex(bg), 0);
    lv_obj_set_style_shadow_width(b, 0, 0);
    lv_obj_set_style_radius(b, 14, 0);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, ud);
    lv_obj_center(ui_text(b, label, fg, F20));
    return b;
}
static lv_obj_t *list_box(lv_obj_t *p, int x, int y, int w, int h, int gap)
{
    lv_obj_t *o = plain(p, x, y, w, h);
    lv_obj_add_flag(o, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_scroll_dir(o, LV_DIR_VER);
    lv_obj_set_flex_flow(o, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(o, gap, 0);
    return o;
}
static lv_obj_t *row_card(lv_obj_t *list, int h, lv_event_cb_t cb, void *ud)
{
    lv_obj_t *c = ui_card(list);
    lv_obj_set_size(c, LV_PCT(100), h);
    lv_obj_set_style_pad_all(c, 0, 0);
    lv_obj_remove_flag(c, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_bg_color(c, lv_color_mix(lv_color_hex(TH->text), lv_color_hex(TH->surface), 30), LV_STATE_PRESSED);
    if (cb) lv_obj_add_event_cb(c, cb, LV_EVENT_CLICKED, ud);
    return c;
}
static lv_obj_t *line(lv_obj_t *p, const char *s, int x, int y, int w, uint32_t col, const lv_font_t *f)
{
    lv_obj_t *l = ui_text(p, s, col, f);
    lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
    lv_obj_set_pos(l, x, y); lv_obj_set_size(l, w, lv_font_get_line_height(f));
    return l;
}
static void skin(lv_obj_t *o)                     /* textareas, rollers, dropdowns */
{
    lv_obj_set_style_bg_color(o, lv_color_hex(TH->surface), 0);
    lv_obj_set_style_text_color(o, lv_color_hex(TH->text), 0);
    lv_obj_set_style_border_width(o, 0, 0);
    lv_obj_set_style_radius(o, 14, 0);
}
/* First tap arms the button, a second one deletes. */
static bool confirm(lv_event_t *e)
{
    lv_obj_t *b = lv_event_get_target(e);
    if (lv_obj_has_state(b, LV_STATE_USER_1)) return true;
    lv_obj_add_state(b, LV_STATE_USER_1);
    lv_obj_set_style_bg_color(b, lv_color_hex(RED), 0);
    lv_label_set_text(lv_obj_get_child(b, 0), "Delete?");
    lv_obj_set_style_text_color(lv_obj_get_child(b, 0), lv_color_hex(0xFFFFFF), 0);
    return false;
}

/* ---- on-screen keyboard: shows while a text box is focused --------------- */
static lv_obj_t *s_kb;
static void (*s_kb_changed)(bool open);
static void kb_show(lv_obj_t *ta, bool on)
{
    if (!s_kb) return;
    lv_keyboard_set_textarea(s_kb, on ? ta : NULL);
    if (on) { lv_obj_remove_flag(s_kb, LV_OBJ_FLAG_HIDDEN); lv_obj_move_foreground(s_kb); }
    else    { lv_obj_add_flag(s_kb, LV_OBJ_FLAG_HIDDEN); lv_obj_remove_state(ta, LV_STATE_FOCUSED); }
    if (s_kb_changed) s_kb_changed(on);
}
static void ta_cb(lv_event_t *e)
{
    lv_event_code_t c = lv_event_get_code(e);
    if (c == LV_EVENT_CLICKED) kb_show(lv_event_get_target(e), true);
    else if (c == LV_EVENT_DEFOCUSED || c == LV_EVENT_READY || c == LV_EVENT_CANCEL) kb_show(lv_event_get_target(e), false);
}
static void keyboard_for(lv_obj_t *parent, lv_obj_t *ta)
{
    s_kb = lv_keyboard_create(parent);
    lv_obj_set_size(s_kb, ui_w(), 300);
    lv_obj_align(s_kb, LV_ALIGN_BOTTOM_MID, 0, 0);
    ui_dark_keyboard(s_kb);
    lv_obj_add_flag(s_kb, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_event_cb(ta, ta_cb, LV_EVENT_ALL, NULL);
}

/* For the other UI files. */
lv_obj_t *ui_plain(lv_obj_t *p, int x, int y, int w, int h) { return plain(p, x, y, w, h); }
lv_obj_t *ui_button(lv_obj_t *p, const char *l, int x, int y, int w, int h, uint32_t bg, uint32_t fg, lv_event_cb_t cb, void *ud) { return button(p, l, x, y, w, h, bg, fg, cb, ud); }
lv_obj_t *ui_line(lv_obj_t *p, const char *s, int x, int y, int w, uint32_t col, const lv_font_t *f) { return line(p, s, x, y, w, col, f); }
void ui_skin(lv_obj_t *o) { skin(o); }
void ui_keyboard_for(lv_obj_t *parent, lv_obj_t *ta, void (*changed)(bool)) { keyboard_for(parent, ta); s_kb_changed = changed; }
void ui_keyboard_open(lv_obj_t *ta) { lv_obj_add_state(ta, LV_STATE_FOCUSED); kb_show(ta, true); }
bool ui_keyboard_up(void) { return s_kb && !lv_obj_has_flag(s_kb, LV_OBJ_FLAG_HIDDEN); }
void ui_keyboard_gone(void) { s_kb = NULL; s_kb_changed = NULL; }

/* ---- event / reminder editor --------------------------------------------- */
static org_item_t s_ed;
static void (*s_ed_back)(void);
static lv_obj_t *s_ed_title, *s_ed_when, *s_ed_msg, *s_ed_rep, *s_ed_alert, *s_ed_roll[6];
static int s_ed_year0;
enum { R_MON, R_DAY, R_YEAR, R_HOUR, R_MIN, R_AMPM };

static void ed_read(void)
{
    int v[6]; for (int i = 0; i < 6; i++) v[i] = (int)lv_roller_get_selected(s_ed_roll[i]);
    int y = s_ed_year0 + v[R_YEAR], m = v[R_MON] + 1, d = v[R_DAY] + 1, last = org_days_in_month(y, m);
    if (d > last) { d = last; lv_roller_set_selected(s_ed_roll[R_DAY], (uint32_t)(d - 1), LV_ANIM_ON); }
    s_ed.when   = org_day(y, m, d) * 1440 + ((v[R_HOUR] + 1) % 12 + 12 * v[R_AMPM]) * 60 + v[R_MIN];
    s_ed.repeat = (uint8_t)lv_dropdown_get_selected(s_ed_rep);
    s_ed.alert  = (uint8_t)lv_dropdown_get_selected(s_ed_alert);
}
static void ed_status(void)               /* says in words when it will ring, or why it won't */
{
    char b[120] = "", d[32], t[16]; int32_t now = now_min(); uint32_t col = TH->muted;
    if (s_ed.dated) {
        int32_t o = org_next_occurrence(&s_ed, now - 1);
        if (o == ORG_NEVER) { snprintf(b, sizeof(b), "This time has already passed."); col = ORANGE; }
        else {
            fmt_day(o / 1440, now / 1440, d, sizeof(d)); fmt_time(o, t, sizeof(t));
            bool mute = s_ed.alert && (!anastasia_host_sound_get() || !anastasia_host_volume_get());
            snprintf(b, sizeof(b), "%s%s at %s%s", s_ed.repeat ? "Next: " : "", d, t,
                     !s_ed.alert ? ", no alarm" : mute ? ". Sound is off, so the alarm will only show on screen." : "");
            if (mute) col = ORANGE;
        }
    }
    lv_label_set_text(s_ed_msg, b);
    lv_obj_set_style_text_color(s_ed_msg, lv_color_hex(col), 0);
}
static void ed_changed_cb(lv_event_t *e) { (void)e; ed_read(); ed_status(); }
static void ed_dated_cb(lv_event_t *e)
{
    s_ed.dated = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED);
    if (s_ed.dated) lv_obj_remove_flag(s_ed_when, LV_OBJ_FLAG_HIDDEN); else lv_obj_add_flag(s_ed_when, LV_OBJ_FLAG_HIDDEN);
    ed_status();
}
static void ed_cancel_cb(lv_event_t *e) { (void)e; s_ed_back(); }
static void ed_delete_cb(lv_event_t *e) { if (confirm(e)) { org_delete(s_ed.id); s_ed_back(); } }
static void ed_save_cb(lv_event_t *e)
{
    (void)e;
    const char *t = lv_textarea_get_text(s_ed_title);
    t += strspn(t, " ");
    if (!*t) {
        lv_label_set_text(s_ed_msg, "Type a title first.");
        lv_obj_set_style_text_color(s_ed_msg, lv_color_hex(ORANGE), 0);
        return;
    }
    snprintf(s_ed.title, sizeof(s_ed.title), "%s", t);
    ed_read();
    if (!org_save_item(&s_ed, now_min())) { lv_label_set_text(s_ed_msg, "The list is full. Delete something first."); return; }
    s_ed_back();
}
static lv_obj_t *ed_roller(lv_obj_t *p, const char *opts, int sel, int x, int y, int w)
{
    lv_obj_t *r = lv_roller_create(p);
    lv_roller_set_options(r, opts, LV_ROLLER_MODE_NORMAL);
    skin(r);
    lv_obj_set_style_text_font(r, F28, 0);
    lv_obj_set_style_text_line_space(r, 22, 0);
    lv_obj_set_style_text_color(r, lv_color_hex(TH->muted), 0);
    lv_obj_set_style_bg_color(r, lv_color_hex(TH->accent), LV_PART_SELECTED);
    lv_obj_set_style_text_color(r, lv_color_hex(0xFFFFFF), LV_PART_SELECTED);
    lv_roller_set_visible_row_count(r, 5);
    lv_roller_set_selected(r, (uint32_t)sel, LV_ANIM_OFF);
    lv_obj_set_width(r, w);
    lv_obj_set_pos(r, x, y);
    lv_obj_add_event_cb(r, ed_changed_cb, LV_EVENT_VALUE_CHANGED, NULL);
    return r;
}
static lv_obj_t *ed_dropdown(lv_obj_t *p, const char *name, const char *opts, int sel, int x, int y, int w)
{
    lv_obj_t *l = ui_text(p, name, TH->muted, F20); lv_obj_set_pos(l, x, y);
    lv_obj_t *d = lv_dropdown_create(p);
    lv_dropdown_set_options(d, opts); lv_dropdown_set_selected(d, (uint32_t)sel);
    skin(d);
    lv_obj_set_style_text_font(d, F20, 0); lv_obj_set_style_pad_ver(d, 18, 0);
    lv_obj_t *dl = lv_dropdown_get_list(d);
    skin(dl); lv_obj_set_style_text_font(dl, F20, 0); lv_obj_set_style_text_line_space(dl, 24, 0);
    lv_obj_set_style_max_height(dl, 420, 0);
    lv_obj_set_style_bg_color(dl, lv_color_hex(TH->accent), LV_PART_SELECTED | LV_STATE_CHECKED);
    lv_obj_set_pos(d, x, y + 30); lv_obj_set_width(d, w);
    lv_obj_add_event_cb(d, ed_changed_cb, LV_EVENT_VALUE_CHANGED, NULL);
    return d;
}

static bool s_ed_kb;
static void ed_keep(void)                               /* turned: keep everything typed and picked */
{
    ed_read();
    snprintf(s_ed.title, sizeof(s_ed.title), "%s", lv_textarea_get_text(s_ed_title));
    s_ed_kb = !lv_obj_has_flag(s_kb, LV_OBJ_FLAG_HIDDEN);
}
static void ed_build(void);
static void show_editor(const org_item_t *it, void (*back)(void))
{
    s_ed = *it; s_ed_back = back;
    s_ed_kb = !s_ed.id;                                 /* a new item starts with its title */
    ed_build();
}
static void ed_build(void)
{
    lv_obj_t *c = ui_begin();
    ui_on_rotate(ed_build, ed_keep);
    const int W = ui_w(); const bool pt = ui_portrait();
    button(c, LV_SYMBOL_LEFT "  Cancel", 0, 6, 168, 60, TH->surface, TH->text, ed_cancel_cb, NULL);
    bool rem = s_ed.kind == ORG_REMINDER;
    char head[32]; snprintf(head, sizeof(head), "%s %s", s_ed.id ? "Edit" : "New", rem ? "reminder" : "event");
    lv_obj_align(ui_text(c, head, TH->text, F28), LV_ALIGN_TOP_MID, 0, 18);
    button(c, "Save", W - 148, 6, 148, 60, TH->accent, 0xFFFFFF, ed_save_cb, NULL);
    if (s_ed.id) button(c, LV_SYMBOL_TRASH "  Delete", pt ? 0 : 928, pt ? 1000 : 6, pt ? W : 152, 60, TH->surface, RED, ed_delete_cb, NULL);

    s_ed_title = lv_textarea_create(c);
    lv_textarea_set_one_line(s_ed_title, true);
    lv_textarea_set_max_length(s_ed_title, ORG_TITLE_LEN - 1);
    lv_textarea_set_placeholder_text(s_ed_title, rem ? "What do you want to remember?" : "Title");
    skin(s_ed_title);
    lv_obj_set_style_text_font(s_ed_title, F28, 0);
    lv_obj_set_style_pad_all(s_ed_title, 16, 0);
    lv_obj_set_pos(s_ed_title, 0, 84); lv_obj_set_width(s_ed_title, W);
    lv_textarea_set_text(s_ed_title, s_ed.title);

    int y = 164;
    if (rem) {
        lv_obj_t *l = ui_text(c, "Date and time", TH->text, F20); lv_obj_set_pos(l, 16, y + 14);
        lv_obj_t *sw = lv_switch_create(c);
        lv_obj_set_pos(sw, 180, y + 6); lv_obj_set_size(sw, 76, 40);
        lv_obj_set_ext_click_area(sw, 14);
        lv_obj_set_style_bg_color(sw, lv_color_hex(TH->accent), LV_PART_INDICATOR | LV_STATE_CHECKED);
        if (s_ed.dated) lv_obj_add_state(sw, LV_STATE_CHECKED);
        lv_obj_add_event_cb(sw, ed_dated_cb, LV_EVENT_VALUE_CHANGED, NULL);
    }
    y += 64;
    s_ed_when = plain(c, 0, y, W, pt ? 670 : 330);
    if (!s_ed.dated) lv_obj_add_flag(s_ed_when, LV_OBJ_FLAG_HIDDEN);

    int yy, mm, dd; org_civil(s_ed.when / 1440, &yy, &mm, &dd);
    anastasia_datetime_t n; ui_now(&n);
    s_ed_year0 = yy < n.year ? yy : n.year;
    char days[100], years[80], hours[40], mins[200]; int p = 0;
    for (int i = 1; i <= 31; i++) p += snprintf(days + p, sizeof(days) - p, i > 1 ? "\n%d" : "%d", i);
    p = 0; for (int i = 0; i <= (yy > n.year + 10 ? yy : n.year + 10) - s_ed_year0 && p < 74; i++) p += snprintf(years + p, sizeof(years) - p, i ? "\n%d" : "%d", s_ed_year0 + i);
    p = 0; for (int i = 1; i <= 12; i++) p += snprintf(hours + p, sizeof(hours) - p, i > 1 ? "\n%d" : "%d", i);
    p = 0; for (int i = 0; i < 60; i++) p += snprintf(mins + p, sizeof(mins) - p, i ? "\n%02d" : "%02d", i);
    int h = s_ed.when % 1440 / 60;
    /* One row of rollers beside the dropdowns; in portrait, date over time over dropdowns. */
    const char *opts[6] = { "Jan\nFeb\nMar\nApr\nMay\nJun\nJul\nAug\nSep\nOct\nNov\nDec", days, years, hours, mins, "AM\nPM" };
    const int sel[6] = { mm - 1, dd - 1, yy - s_ed_year0, (h + 11) % 12, s_ed.when % 60, h >= 12 };
    static const int16_t WX[6] = { 0, 128, 232, 410, 514, 618 }, WW[6] = { 120, 96, 130, 96, 96, 110 };
    static const int16_t TX[6] = { 0, 232, 464, 0, 232, 464 };
    for (int i = 0; i < 6; i++)
        s_ed_roll[i] = pt ? ed_roller(s_ed_when, opts[i], sel[i], TX[i], i < 3 ? 0 : 280, 216)
                          : ed_roller(s_ed_when, opts[i], sel[i], WX[i], 0, WW[i]);
    s_ed_rep   = ed_dropdown(s_ed_when, "Repeat", REPEAT_OPTS, s_ed.repeat, pt ? 0 : 820, pt ? 566 : 0, pt ? 332 : 420);
    s_ed_alert = ed_dropdown(s_ed_when, "Alarm", ALERT_OPTS, s_ed.alert, pt ? 348 : 820, pt ? 566 : 120, pt ? 332 : 420);

    s_ed_msg = ui_text(c, "", TH->muted, F20); lv_obj_set_pos(s_ed_msg, 16, pt ? 912 : 590);
    lv_obj_set_width(s_ed_msg, W - 32);
    ed_status();
    keyboard_for(c, s_ed_title);
    if (s_ed_kb) { lv_obj_add_state(s_ed_title, LV_STATE_FOCUSED); kb_show(s_ed_title, true); }
}

static void new_item(int kind, int32_t day, void (*back)(void))
{
    int32_t now = now_min(), h = (now % 1440) / 60 + 1;             /* next full hour */
    org_item_t it; memset(&it, 0, sizeof(it));
    it.kind = (uint8_t)kind; it.dated = 1; it.alert = ORG_ALERT_0;
    it.when = (h > 23 && day == now / 1440) ? (day + 1) * 1440 : day * 1440 + (h % 24) * 60;
    show_editor(&it, back);
}

/* ---- Calendar ------------------------------------------------------------ */
static int s_cal_y, s_cal_m; static int32_t s_cal_sel;
static lv_obj_t *s_cal_cell[42], *s_cal_list, *s_cal_head;

static void cal_item_cb(lv_event_t *e) { org_item_t *it = org_find(ID_OF(e)); if (it) show_editor(it, show_calendar); }
static void cal_add_cb(lv_event_t *e)  { (void)e; new_item(ORG_EVENT, s_cal_sel, show_calendar); }
static void cal_draw(void);

static int32_t cal_first(void)
{
    int32_t f = org_day(s_cal_y, s_cal_m, 1);
    return f - org_weekday(f);
}
static void cal_style_cell(int i)
{
    int32_t day = cal_first() + i, today = now_min() / 1440; int y, m, d; org_civil(day, &y, &m, &d);
    bool sel = day == s_cal_sel, tod = day == today;
    lv_obj_t *c = s_cal_cell[i], *l = lv_obj_get_child(c, 0);
    lv_obj_set_style_bg_opa(c, sel ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
    lv_obj_set_style_bg_color(c, lv_color_hex(tod ? TH->accent : TH->surface), 0);
    lv_obj_set_style_text_color(l, lv_color_hex(sel && tod ? 0xFFFFFF : tod ? TH->accent : TH->text), 0);
    lv_obj_set_style_text_opa(l, m == s_cal_m ? LV_OPA_COVER : LV_OPA_30, 0);
}
static int cmp_tod(const void *a, const void *b)
{
    return org_at(*(const int *)a)->when % 1440 - org_at(*(const int *)b)->when % 1440;
}
static void cal_agenda(void)
{
    char b[48], t[16]; int y, m, d; org_civil(s_cal_sel, &y, &m, &d);
    snprintf(b, sizeof(b), "%s, %.3s %d", DOW[org_weekday(s_cal_sel)], MON[m - 1], d);
    lv_label_set_text(s_cal_head, b);
    lv_obj_clean(s_cal_list);
    static int idx[ORG_MAX_ITEMS]; int n = 0;
    for (int i = 0; i < org_count(); i++) if (org_occurs_on(org_at(i), s_cal_sel)) idx[n++] = i;
    qsort(idx, (size_t)n, sizeof(int), cmp_tod);
    for (int k = 0; k < n && k < 60; k++) {
        org_item_t *it = org_at(idx[k]);
        lv_obj_t *c = row_card(s_cal_list, 78, cal_item_cb, AS_ID(it->id));
        lv_obj_t *bar = plain(c, 0, 14, 6, 50);
        lv_obj_set_style_bg_opa(bar, LV_OPA_COVER, 0); lv_obj_set_style_radius(bar, 3, 0);
        lv_obj_set_style_bg_color(bar, lv_color_hex(it->kind == ORG_EVENT ? TH->accent : ORANGE), 0);
        line(c, it->title, 20, 14, ui_portrait() ? 640 : 370, it->done ? TH->muted : TH->text, F20);
        fmt_time(it->when, t, sizeof(t));
        snprintf(b, sizeof(b), "%s%s%s%s%s", it->done ? LV_SYMBOL_OK "  " : "", t, it->repeat ? "   " : "", REPEAT_TAG[it->repeat],
                 it->alert && !it->done ? "   " LV_SYMBOL_BELL : "");
        line(c, b, 20, 46, ui_portrait() ? 640 : 370, TH->muted, &lv_font_montserrat_14);
    }
    if (!n) { lv_obj_t *l = ui_text(s_cal_list, "Nothing planned", TH->muted, F20); lv_obj_set_style_pad_top(l, 12, 0); }
    lv_obj_scroll_to_y(s_cal_list, 0, LV_ANIM_OFF);
}
static void cal_day_cb(lv_event_t *e)
{
    int i = (int)(intptr_t)lv_event_get_user_data(e), old = s_cal_sel - cal_first();
    int32_t day = cal_first() + i; int y, m, d; org_civil(day, &y, &m, &d);
    s_cal_sel = day;
    if (m != s_cal_m) { s_cal_y = y; s_cal_m = m; cal_draw(); return; }
    if (old >= 0 && old < 42) cal_style_cell(old);
    cal_style_cell(i); cal_agenda();
}
static void cal_step(int by)
{
    s_cal_m += by;
    if (s_cal_m < 1)  { s_cal_m = 12; s_cal_y--; }
    if (s_cal_m > 12) { s_cal_m = 1;  s_cal_y++; }
    int y, m, d; org_civil(s_cal_sel, &y, &m, &d);
    int last = org_days_in_month(s_cal_y, s_cal_m);
    s_cal_sel = org_day(s_cal_y, s_cal_m, d < last ? d : last);
    cal_draw();
}
static void cal_step_cb(lv_event_t *e) { cal_step((int)(intptr_t)lv_event_get_user_data(e)); }
static void cal_today(void)
{
    int d; s_cal_sel = now_min() / 1440; org_civil(s_cal_sel, &s_cal_y, &s_cal_m, &d);
}
static void cal_today_cb(lv_event_t *e) { (void)e; cal_today(); cal_draw(); }

static void cal_draw(void)
{
    lv_obj_t *c = ui_begin();
    ui_on_rotate(cal_draw, NULL);
    s_refresh = cal_draw;
    ui_back_home(c);
    /* Landscape: month on the left, the day's plans on the right. Portrait: below. */
    const bool pt = ui_portrait(); const int W = ui_w();
    const int cw = pt ? 97 : 114, ch = pt ? 84 : 87, gy = pt ? 190 : 116, hy = pt ? 84 : 6;
    button(c, LV_SYMBOL_LEFT, pt ? 0 : 200, hy, 72, 60, TH->surface, TH->text, cal_step_cb, (void *)-1);
    button(c, LV_SYMBOL_RIGHT, pt ? W - 72 : 728, hy, 72, 60, TH->surface, TH->text, cal_step_cb, (void *)1);
    char b[32]; snprintf(b, sizeof(b), "%s %d", MON[s_cal_m - 1], s_cal_y);
    lv_obj_t *t = ui_text(c, b, TH->text, F28);
    lv_obj_set_pos(t, pt ? 80 : 280, hy + 14); lv_obj_set_width(t, pt ? W - 160 : 440); lv_obj_set_style_text_align(t, LV_TEXT_ALIGN_CENTER, 0);
    button(c, "Today", pt ? 340 : 832, 6, 128, 60, TH->surface, TH->text, cal_today_cb, NULL);
    button(c, LV_SYMBOL_PLUS "  New event", W - 200, 6, 200, 60, TH->accent, 0xFFFFFF, cal_add_cb, NULL);

    for (int i = 0; i < 7; i++) {
        lv_obj_t *l = line(c, "", i * cw, gy - 32, cw - 4, TH->muted, F20);
        lv_label_set_text_fmt(l, "%.3s", DOW[i]); lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
    }
    int32_t first = cal_first();
    for (int i = 0; i < 42; i++) {
        lv_obj_t *cell = lv_obj_create(c); s_cal_cell[i] = cell;
        lv_obj_remove_style_all(cell);
        lv_obj_set_pos(cell, (i % 7) * cw, gy + (i / 7) * ch); lv_obj_set_size(cell, cw - 4, ch - 4);
        lv_obj_set_style_radius(cell, 16, 0);
        lv_obj_remove_flag(cell, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_add_event_cb(cell, cal_day_cb, LV_EVENT_CLICKED, (void *)(intptr_t)i);
        int y, m, d; org_civil(first + i, &y, &m, &d);
        char nb[4]; snprintf(nb, sizeof(nb), "%d", d);
        lv_obj_align(ui_text(cell, nb, TH->text, F28), LV_ALIGN_TOP_MID, 0, 14);
        uint32_t dot[3]; int n = 0;
        for (int k = 0; k < org_count() && n < 3; k++)
            if (org_occurs_on(org_at(k), first + i)) dot[n++] = org_at(k)->kind == ORG_EVENT ? TH->accent : ORANGE;
        for (int k = 0; k < n; k++) {
            lv_obj_t *o = plain(cell, (cw - 4) / 2 - (n * 14 - 4) / 2 + k * 14, 58, 10, 10);
            lv_obj_set_style_radius(o, 5, 0); lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
            lv_obj_set_style_bg_color(o, lv_color_hex(dot[k]), 0);
            lv_obj_set_style_border_width(o, 1, 0); lv_obj_set_style_border_color(o, lv_color_hex(TH->bg), 0);
        }
        cal_style_cell(i);
    }
    s_cal_head = ui_text(c, "", TH->text, F20); lv_obj_set_pos(s_cal_head, pt ? 4 : 832, pt ? 712 : 84);
    s_cal_list = pt ? list_box(c, 0, 748, W, ui_h() - 748, 10) : list_box(c, 832, 118, 408, 518, 10);
    cal_agenda();
}
void show_calendar(void)
{
    if (!s_cal_y) cal_today();
    cal_draw();
}

/* ---- Reminders ----------------------------------------------------------- */
static int32_t s_sort_now;
static int cmp_rem(const void *a, const void *b)
{
    org_item_t *x = org_at(*(const int *)a), *y = org_at(*(const int *)b);
    if (x->done != y->done) return x->done - y->done;
    int32_t tx = org_shown_time(x, s_sort_now), ty = org_shown_time(y, s_sort_now);
    return tx != ty ? (tx > ty ? 1 : -1) : x->id > y->id ? 1 : -1;
}
static void rem_add_cb(lv_event_t *e)    { (void)e; new_item(ORG_REMINDER, now_min() / 1440, show_reminders); }
static void rem_open_cb(lv_event_t *e)   { org_item_t *it = org_find(ID_OF(e)); if (it) show_editor(it, show_reminders); }
static int32_t s_rem_scroll;
static lv_obj_t *s_rem_list;
static void rem_check_cb(lv_event_t *e)
{
    s_rem_scroll = lv_obj_get_scroll_y(s_rem_list);
    org_toggle_done(ID_OF(e), now_min());
    show_reminders();
}
void show_reminders(void)
{
    lv_obj_t *c = ui_begin();
    const int W = ui_w(), w = W < 1000 ? W : 1000;
    ui_on_rotate(show_reminders, NULL);
    s_refresh = show_reminders;
    ui_back_home(c);
    lv_obj_align(ui_text(c, "Reminders", TH->text, F28), LV_ALIGN_TOP_MID, 0, 18);
    button(c, LV_SYMBOL_PLUS "  New", W - 168, 6, 168, 60, TH->accent, 0xFFFFFF, rem_add_cb, NULL);

    static int idx[ORG_MAX_ITEMS]; int n = 0;
    for (int i = 0; i < org_count(); i++) if (org_at(i)->kind == ORG_REMINDER) idx[n++] = i;
    s_sort_now = now_min(); qsort(idx, (size_t)n, sizeof(int), cmp_rem);
    lv_obj_t *list = s_rem_list = list_box(c, (W - w) / 2, 84, w, ui_h() - 84, 10);
    for (int k = 0; k < n; k++) {
        org_item_t *it = org_at(idx[k]);
        lv_obj_t *row = row_card(list, 84, rem_open_cb, AS_ID(it->id));
        lv_obj_t *ck = lv_button_create(row);
        lv_obj_set_pos(ck, 20, 22); lv_obj_set_size(ck, 40, 40);
        lv_obj_set_style_radius(ck, 20, 0); lv_obj_set_style_shadow_width(ck, 0, 0);
        lv_obj_set_style_border_width(ck, 3, 0);
        lv_obj_set_style_border_color(ck, lv_color_hex(it->done ? TH->accent : TH->muted), 0);
        lv_obj_set_style_bg_color(ck, lv_color_hex(TH->accent), 0);
        lv_obj_set_style_bg_opa(ck, it->done ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
        lv_obj_set_ext_click_area(ck, 22);
        lv_obj_add_event_cb(ck, rem_check_cb, LV_EVENT_CLICKED, AS_ID(it->id));
        if (it->done) lv_obj_center(ui_text(ck, LV_SYMBOL_OK, 0xFFFFFF, F20));

        int32_t t = org_shown_time(it, s_sort_now);
        lv_obj_t *l = line(row, it->title, 88, t == ORG_NEVER ? 30 : 16, w - 120, it->done ? TH->muted : TH->text, F20);
        if (it->done) lv_obj_set_style_text_decor(l, LV_TEXT_DECOR_STRIKETHROUGH, 0);
        if (t != ORG_NEVER) {
            char d[32], tm[16], b[96]; bool late = !it->done && t < s_sort_now;
            fmt_day(t / 1440, s_sort_now / 1440, d, sizeof(d)); fmt_time(t, tm, sizeof(tm));
            snprintf(b, sizeof(b), "%s, %s%s%s%s%s", d, tm, it->repeat ? "   " : "", REPEAT_TAG[it->repeat],
                     late ? "   Overdue" : "", it->alert && !it->done && !late ? "   " LV_SYMBOL_BELL : "");
            line(row, b, 88, 50, w - 120, late ? RED : TH->muted, &lv_font_montserrat_14);
        }
    }
    if (!n) lv_obj_align(ui_text(c, "No reminders yet. Tap New to add one.", TH->muted, F20), LV_ALIGN_CENTER, 0, 0);
    else if (s_rem_scroll) { lv_obj_update_layout(list); lv_obj_scroll_to_y(list, s_rem_scroll, LV_ANIM_OFF); }
    s_rem_scroll = 0;
}

/* ---- Notes --------------------------------------------------------------- */
static lv_obj_t *s_note_ta, *s_note_list, *s_note_del;
static uint32_t s_note_id; static int s_note_idle = -1;      /* seconds since the last keystroke, -1 = saved */

static void note_list_fill(void);
static void note_commit(bool leaving)
{
    if (!s_note_ta || (s_note_idle < 0 && !leaving)) return;
    const char *t = lv_textarea_get_text(s_note_ta);
    s_note_idle = -1;
    if (!leaving && !t[strspn(t, " \n")]) return;            /* cleared mid-edit: decide when leaving */
    s_note_id = org_note_save(s_note_id, t, now_min());
}
static void note_changed_cb(lv_event_t *e) { (void)e; s_note_idle = 0; }
static void note_load(uint32_t id)
{
    org_note_t *n = org_note_find(id);
    s_note_id = n ? id : 0;
    lv_textarea_set_text(s_note_ta, n ? n->text : "");
    lv_textarea_set_cursor_pos(s_note_ta, 0);
    lv_obj_scroll_to_y(s_note_ta, 0, LV_ANIM_OFF);
    s_note_idle = -1;
}
static void note_open_cb(lv_event_t *e)
{
    uint32_t id = ID_OF(e);
    note_commit(true); note_load(id); note_list_fill();
}
static void note_new_cb(lv_event_t *e)
{
    (void)e;
    note_commit(true); note_load(0); note_list_fill();
    lv_obj_add_state(s_note_ta, LV_STATE_FOCUSED); kb_show(s_note_ta, true);
}
static void note_del_cb(lv_event_t *e)
{
    if (!confirm(e)) return;
    if (s_note_id) org_note_save(s_note_id, "", 0);
    s_note_ta = NULL;                                        /* nothing left to commit */
    s_note_id = org_note_count() ? org_note_at(0)->id : 0;
    show_notes();
}
static void note_kb(bool open)                         /* make room for the keyboard */
{
    if (!s_note_ta) return;
    const int top = ui_portrait() ? 360 : 84, h = ui_h() - top - (open ? 308 : 0);
    lv_obj_set_height(s_note_ta, h);
    if (!ui_portrait()) lv_obj_set_height(s_note_list, h);
    if (open) { lv_obj_update_layout(s_note_ta); lv_textarea_set_cursor_pos(s_note_ta, (int32_t)lv_textarea_get_cursor_pos(s_note_ta)); }
    else { note_commit(false); note_list_fill(); }
}
static void note_list_fill(void)
{
    lv_obj_clean(s_note_list);
    int32_t today = now_min() / 1440;
    for (int i = 0; i < org_note_count(); i++) {
        org_note_t *n = org_note_at(i);
        lv_obj_t *c = row_card(s_note_list, 76, note_open_cb, AS_ID(n->id));
        bool sel = n->id == s_note_id;
        if (sel) lv_obj_set_style_bg_color(c, lv_color_hex(TH->accent), 0);
        const char *s = n->text + strspn(n->text, " \n");
        char t[64]; snprintf(t, sizeof(t), "%.*s", (int)strcspn(s, "\n") < 60 ? (int)strcspn(s, "\n") : 60, s);
        line(c, t, 16, 14, ui_portrait() ? 640 : 316, sel ? 0xFFFFFF : TH->text, F20);
        fmt_day(n->updated / 1440, today, t, sizeof(t));
        line(c, t, 16, 46, ui_portrait() ? 640 : 316, sel ? 0xFFFFFF : TH->muted, &lv_font_montserrat_14);
    }
    if (!org_note_count()) lv_obj_set_style_pad_all(ui_text(s_note_list, "No notes yet", TH->muted, F20), 12, 0);
    if (s_note_id) lv_obj_remove_flag(s_note_del, LV_OBJ_FLAG_HIDDEN); else lv_obj_add_flag(s_note_del, LV_OBJ_FLAG_HIDDEN);
}
/* Turned mid-sentence: same note, same cursor, keyboard still up. */
static int32_t s_note_cur; static bool s_note_kbopen;
static void note_keep(void)
{
    s_note_cur = (int32_t)lv_textarea_get_cursor_pos(s_note_ta);
    s_note_kbopen = !lv_obj_has_flag(s_kb, LV_OBJ_FLAG_HIDDEN);
}
static void note_rebuild(void)
{
    bool blank = !*lv_textarea_get_text(s_note_ta);     /* a new note, nothing typed yet */
    show_notes();
    if (blank) { note_load(0); note_list_fill(); }
    lv_textarea_set_cursor_pos(s_note_ta, s_note_cur);
    if (s_note_kbopen) { lv_obj_add_state(s_note_ta, LV_STATE_FOCUSED); kb_show(s_note_ta, true); }
}
void show_notes(void)
{
    lv_obj_t *c = ui_begin();
    ui_on_rotate(note_rebuild, note_keep);
    const int W = ui_w(); const bool pt = ui_portrait();
    ui_back_home(c);
    lv_obj_t *head = ui_text(c, "Notes", TH->text, F28);
    lv_obj_align(head, pt ? LV_ALIGN_TOP_LEFT : LV_ALIGN_TOP_MID, pt ? 200 : 0, 18);
    s_note_del = button(c, LV_SYMBOL_TRASH "  Delete", W - 344, 6, 160, 60, TH->surface, RED, note_del_cb, NULL);
    button(c, LV_SYMBOL_PLUS "  New", W - 168, 6, 168, 60, TH->accent, 0xFFFFFF, note_new_cb, NULL);
    s_note_list = list_box(c, 0, 84, pt ? W : 348, pt ? 260 : 552, 8);

    s_note_ta = lv_textarea_create(c);
    lv_obj_set_pos(s_note_ta, pt ? 0 : 364, pt ? 360 : 84); lv_obj_set_size(s_note_ta, pt ? W : 876, ui_h() - (pt ? 360 : 84));
    lv_textarea_set_max_length(s_note_ta, ORG_NOTE_LEN);
    lv_textarea_set_placeholder_text(s_note_ta, "Tap here to write");
    skin(s_note_ta);
    lv_obj_set_style_text_font(s_note_ta, F20, 0); lv_obj_set_style_text_line_space(s_note_ta, 8, 0);
    lv_obj_set_style_pad_all(s_note_ta, 22, 0);
    lv_obj_add_event_cb(s_note_ta, note_changed_cb, LV_EVENT_VALUE_CHANGED, NULL);
    keyboard_for(c, s_note_ta);
    s_kb_changed = note_kb;
    if (!org_note_find(s_note_id)) s_note_id = org_note_count() ? org_note_at(0)->id : 0;
    note_load(s_note_id);
    note_list_fill();
}

/* ---- sound --------------------------------------------------------------- */
static int16_t *s_pcm; static int s_pcm_which = -1; static size_t s_pcm_n;
static void play(int which, bool loop, bool alarm)
{
    anastasia_host_sound_stop();                             /* before touching the buffer it plays from */
    if (!s_pcm) s_pcm = anastasia_host_alloc(CHIME_MAX * sizeof(int16_t));
    if (!s_pcm) return;
    if (s_pcm_which != which) { s_pcm_n = chime_render(which, s_pcm); s_pcm_which = which; }
    anastasia_host_sound_play(s_pcm, s_pcm_n, loop, alarm);
}

/* ---- alarm popup --------------------------------------------------------- */
static lv_obj_t *s_al; static uint32_t s_al_id; static uint32_t s_al_since; static bool s_al_loop;

static bool al_ready(void) { return lv_tick_elaps(s_al_since) > 600; }   /* ignore a tap already on its way down */
static void al_close(void)
{
    anastasia_host_sound_stop();
    lv_obj_delete_async(s_al); s_al = NULL;
    if (s_refresh) s_refresh();
}
static void al_snooze_cb(lv_event_t *e)  { (void)e; if (s_al && al_ready()) { org_snooze(s_al_id, now_min(), 10); al_close(); } }
static void al_dismiss_cb(lv_event_t *e) { if (s_al && al_ready()) { org_dismiss(s_al_id, now_min(), lv_event_get_user_data(e) != NULL); al_close(); } }

static bool s_al_missed; static int32_t s_al_occ;
static void al_build(org_item_t *it)
{
    bool missed = s_al_missed, rem = it->kind == ORG_REMINDER; int32_t occ = s_al_occ, now = now_min();
    const int cw = ui_portrait() ? 680 : 820, tw = cw - 60;

    s_al = lv_obj_create(lv_layer_top());
    lv_obj_remove_style_all(s_al);
    lv_obj_set_size(s_al, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_color(s_al, lv_color_hex(0), 0); lv_obj_set_style_bg_opa(s_al, LV_OPA_70, 0);
    lv_obj_remove_flag(s_al, LV_OBJ_FLAG_SCROLLABLE);        /* clickable: blocks everything behind it */

    lv_obj_t *c = ui_card(s_al);
    lv_obj_set_size(c, cw, 400); lv_obj_center(c);
    lv_obj_set_style_radius(c, 32, 0); lv_obj_set_style_pad_all(c, 0, 0);
    lv_obj_remove_flag(c, LV_OBJ_FLAG_SCROLLABLE);
    uint32_t col = rem ? ORANGE : TH->accent;
    char b[64], t[16], d[32];
    snprintf(b, sizeof(b), LV_SYMBOL_BELL "  %s%s", missed ? "Missed " : "", rem ? (missed ? "reminder" : "Reminder") : (missed ? "event" : "Event"));
    lv_obj_align(ui_text(c, b, col, F28), LV_ALIGN_TOP_MID, 0, 34);
    lv_point_t sz; lv_text_get_size(&sz, it->title, F48, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    bool big = sz.x <= tw;
    lv_obj_t *l = ui_text(c, it->title, TH->text, big ? F48 : F28);
    lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
    lv_obj_set_size(l, tw, big ? 58 : 100); lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(l, LV_ALIGN_TOP_MID, 0, 94);
    fmt_day(occ / 1440, now / 1440, d, sizeof(d)); fmt_time(occ, t, sizeof(t));
    snprintf(b, sizeof(b), "%s, %s", d, t);
    lv_obj_align(ui_text(c, b, TH->muted, F28), LV_ALIGN_TOP_MID, 0, 204);

    uint32_t grey = 0x48484A; int n = rem ? 3 : 2, w = (cw - 56 - 16 * (n - 1)) / n, x = 28;
    button(c, "Snooze 10 min", x, 286, w, 80, grey, 0xFFFFFF, al_snooze_cb, NULL);
    button(c, "Dismiss", x + w + 16, 286, w, 80, rem ? grey : col, 0xFFFFFF, al_dismiss_cb, NULL);
    if (rem) button(c, LV_SYMBOL_OK "  Mark done", x + 2 * (w + 16), 286, w, 80, col, 0xFFFFFF, al_dismiss_cb, (void *)1);
}
static void al_open(org_item_t *it, int32_t at, int32_t occ, int32_t now)
{
    ui_close_control_center();
    s_al_missed = now - at > 10; s_al_occ = occ;
    s_al_id = it->id; s_al_since = lv_tick_get(); s_al_loop = !s_al_missed;
    al_build(it);
    ui_music_tick();                                          /* music steps aside first */
    play(anastasia_host_alarm_tone_get(), s_al_loop, true);
}
void ui_org_rotated(void)
{
    org_item_t *it = s_al ? org_find(s_al_id) : NULL;
    if (it) { lv_obj_delete(s_al); al_build(it); }
}

/* ---- hooks from the shell ------------------------------------------------ */
void ui_org_init(void) { org_load(); }
void ui_org_leave(void)
{
    note_commit(true);
    s_note_ta = s_note_list = s_note_del = s_kb = NULL;
    s_kb_changed = NULL; s_refresh = NULL;
}
void ui_org_tick(const anastasia_datetime_t *n)
{
    if (s_note_ta && s_note_idle >= 0 && ++s_note_idle >= 3) note_commit(false);   /* autosave after a pause */
    if (s_al && s_al_loop && lv_tick_elaps(s_al_since) > 5 * 60 * 1000) {          /* nobody there: stop the noise, keep the popup */
        s_al_loop = false; anastasia_host_sound_stop();
    }
    if (n->year < 2024 || n->year > 2099 || n->month < 1 || n->month > 12 || n->day < 1 || n->day > 31) return;
    int32_t now = org_day(n->year, n->month, n->day) * 1440 + n->hour * 60 + n->minute, at, occ;
    if (s_al) return;
    org_item_t *it = org_due(now, &at, &occ);
    if (it) al_open(it, at, occ, now);
}
void ui_sound_preview(int which) { if (!s_al) play(which, false, false); }
bool ui_alarm_ringing(void) { return s_al && s_al_loop; }
