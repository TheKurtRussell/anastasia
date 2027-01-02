/*
 * Music: library list + player, and the small player in Control Center.
 */
#include <stdio.h>
#include <string.h>
#include "ui_internal.h"
#include "music.h"

#define F14 (&lv_font_montserrat_14)
#define F20 (&lv_font_montserrat_20)
#define F28 (&lv_font_montserrat_28)
#define TH  ui_theme()
#define ROW_H 72
#define ROWS  24                                 /* pool; only visible rows exist as widgets */

static lv_obj_t *s_list, *s_msg, *s_info, *s_rowobj[ROWS]; static int s_rowidx[ROWS], s_nrows;
static lv_obj_t *s_artimg, *s_noart, *s_title, *s_artist, *s_bar, *s_tpos, *s_tdur, *s_note, *s_play, *s_shuf, *s_rep, *s_vol, *s_volicon;
static lv_obj_t *s_ccrow, *s_cctitle, *s_ccplay;
static lv_image_dsc_t s_img; static int s_artver, s_shown_cur, s_shown_lib, s_scroll;
static bool s_drag;

static void set(lv_obj_t *l, const char *t) { if (l && strcmp(lv_label_get_text(l), t)) lv_label_set_text(l, t); }
static void fmt(int s, char *o, size_t n) { snprintf(o, n, "%d:%02d", s / 60, s % 60); }
static lv_obj_t *box(lv_obj_t *p, int x, int y, int w, int h)
{
    lv_obj_t *o = lv_obj_create(p);
    lv_obj_remove_style_all(o);
    lv_obj_set_pos(o, x, y); lv_obj_set_size(o, w, h);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    return o;
}
static lv_obj_t *line(lv_obj_t *p, int x, int y, int w, uint32_t col, const lv_font_t *f, lv_text_align_t al)
{
    lv_obj_t *l = ui_text(p, "", col, f);
    lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
    lv_obj_set_pos(l, x, y); lv_obj_set_size(l, w, lv_font_get_line_height(f));
    lv_obj_set_style_text_align(l, al, 0);
    return l;
}
static lv_obj_t *round_btn(lv_obj_t *p, const char *icon, int cx, int cy, int d, bool solid, lv_event_cb_t cb)
{
    lv_obj_t *b = lv_button_create(p);
    lv_obj_set_pos(b, cx - d / 2, cy - d / 2); lv_obj_set_size(b, d, d);
    lv_obj_set_style_radius(b, LV_RADIUS_CIRCLE, 0); lv_obj_set_style_shadow_width(b, 0, 0);
    lv_obj_set_style_bg_color(b, lv_color_hex(solid ? TH->accent : TH->surface), 0);
    lv_obj_set_ext_click_area(b, 8);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, NULL);
    lv_obj_center(ui_text(b, icon, 0xFFFFFF, F28));
    return b;
}
static void tint(lv_obj_t *b, bool on)
{
    lv_obj_set_style_text_color(lv_obj_get_child(b, 0), lv_color_hex(on ? TH->accent : TH->muted), 0);
}

/* ---- controls ------------------------------------------------------------ */
static void play_cb(lv_event_t *e) { (void)e; music_toggle(); }
static void next_cb(lv_event_t *e) { (void)e; music_next(); }
static void prev_cb(lv_event_t *e) { (void)e; music_prev(); }
static void shuf_cb(lv_event_t *e) { (void)e; music_status_t m; music_status(&m); music_set_shuffle(!m.shuffle); ui_music_tick(); }
static void rep_cb(lv_event_t *e)  { (void)e; music_status_t m; music_status(&m); music_set_repeat((m.repeat + 1) % 3); ui_music_tick(); }
static void scan_cb(lv_event_t *e) { (void)e; music_scan(); ui_music_tick(); }
static void bar_cb(lv_event_t *e)
{
    lv_event_code_t c = lv_event_get_code(e);
    if (!s_bar) return;                          /* also called while the screen is torn down */
    int v = (int)lv_slider_get_value(s_bar); char b[16];
    if (c == LV_EVENT_PRESSED) s_drag = true;
    else if (c == LV_EVENT_VALUE_CHANGED) { fmt(v, b, sizeof(b)); set(s_tpos, b); }
    else if (c == LV_EVENT_RELEASED || c == LV_EVENT_PRESS_LOST) { if (s_drag) music_seek(v); s_drag = false; }
}

/* ---- list: a few row widgets, moved and refilled as it scrolls ------------ */
static void row_cb(lv_event_t *e)
{
    int i = s_rowidx[(intptr_t)lv_event_get_user_data(e)];
    if (i >= 0) music_play(i);
}
static void row_fill(int k, int i, int cur)
{
    const music_track_t *t = music_track(i);
    lv_obj_t *r = s_rowobj[k];
    s_rowidx[k] = t ? i : -1;
    if (!t) { lv_obj_add_flag(r, LV_OBJ_FLAG_HIDDEN); return; }
    lv_obj_remove_flag(r, LV_OBJ_FLAG_HIDDEN);
    lv_obj_set_y(r, i * ROW_H);
    char b[140]; snprintf(b, sizeof(b), "%s%s%s", t->artist, t->album[0] ? "  -  " : "", t->album);
    set(lv_obj_get_child(r, 0), t->title); set(lv_obj_get_child(r, 1), b);
    lv_obj_set_style_text_color(lv_obj_get_child(r, 0), lv_color_hex(i == cur ? TH->accent : TH->text), 0);
}
static void rows_update(bool all)
{
    if (!s_list) return;
    music_status_t m; music_status(&m);
    int n = m.library == MUSIC_READY ? m.count : 0;
    int first = lv_obj_get_scroll_y(s_list) / ROW_H;
    if (first < 0) first = 0;
    for (int i = first; i < first + s_nrows; i++) {
        int k = i % s_nrows;
        if (all || s_rowidx[k] != (i < n ? i : -1)) row_fill(k, i < n ? i : -1, m.current);
    }
}
static void scroll_cb(lv_event_t *e) { (void)e; rows_update(false); }

static void keep(void) { s_scroll = lv_obj_get_scroll_y(s_list); }
static void build(void)
{
    lv_obj_t *c = ui_begin();
    ui_on_rotate(build, keep);
    const bool pt = ui_portrait(); const int W = ui_w(), H = ui_h();
    ui_back_home(c);

    /* ---- player ---- */
    const int px = pt ? 0 : W - 560, pw = pt ? W : 560;              /* column holding bar and buttons */
    const int ax = pt ? 0 : px + (pw - MUSIC_ART) / 2, ay = pt ? 84 : 0;
    lv_obj_t *art = box(c, ax, ay, MUSIC_ART, MUSIC_ART);
    lv_obj_set_style_bg_color(art, lv_color_hex(TH->surface), 0); lv_obj_set_style_bg_opa(art, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(art, 20, 0); lv_obj_set_style_clip_corner(art, true, 0);
    s_noart = ui_text(art, LV_SYMBOL_AUDIO, TH->muted, &lv_font_montserrat_48); lv_obj_center(s_noart);
    s_artimg = lv_image_create(art); lv_obj_add_flag(s_artimg, LV_OBJ_FLAG_HIDDEN);

    const int tx = pt ? MUSIC_ART + 24 : px, ty = pt ? 180 : 314, tw = pt ? W - tx : pw;
    const lv_text_align_t al = pt ? LV_TEXT_ALIGN_LEFT : LV_TEXT_ALIGN_CENTER;
    s_title  = line(c, tx, ty, tw, TH->text, F28, al);
    s_artist = line(c, tx, ty + 42, tw, TH->muted, F20, al);

    const int by = pt ? 420 : 404;
    s_bar = lv_slider_create(c);
    lv_obj_set_pos(s_bar, px + 14, by); lv_obj_set_size(s_bar, pw - 28, 10);
    lv_obj_set_ext_click_area(s_bar, 16);
    lv_obj_set_style_bg_color(s_bar, lv_color_hex(TH->surface), LV_PART_MAIN); lv_obj_set_style_bg_opa(s_bar, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_bg_color(s_bar, lv_color_hex(TH->accent), LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(s_bar, lv_color_hex(TH->accent), LV_PART_KNOB);
    lv_obj_add_event_cb(s_bar, bar_cb, LV_EVENT_ALL, NULL);
    s_tpos = line(c, px + 4, by + 24, 80, TH->muted, F14, LV_TEXT_ALIGN_LEFT);
    s_tdur = line(c, px + pw - 84, by + 24, 80, TH->muted, F14, LV_TEXT_ALIGN_RIGHT);
    s_note = line(c, px + 90, by + 24, pw - 180, 0xFF9F0A, F14, LV_TEXT_ALIGN_CENTER);

    const int mx = px + pw / 2, cy = by + (pt ? 104 : 110);
    s_shuf = round_btn(c, LV_SYMBOL_SHUFFLE, mx - 212, cy, 64, false, shuf_cb);
    round_btn(c, LV_SYMBOL_PREV, mx - 112, cy, 76, false, prev_cb);
    s_play = round_btn(c, LV_SYMBOL_PLAY, mx, cy, 96, true, play_cb);
    round_btn(c, LV_SYMBOL_NEXT, mx + 112, cy, 76, false, next_cb);
    s_rep  = round_btn(c, LV_SYMBOL_LOOP, mx + 212, cy, 64, false, rep_cb);

    /* Same slider as Control Center's. */
    const int vy = pt ? 612 : 606;
    s_volicon = ui_text(c, LV_SYMBOL_VOLUME_MAX, TH->muted, F20);
    lv_obj_set_pos(s_volicon, px + 30, vy - 7);
    s_vol = ui_volume_slider(c);
    lv_obj_set_pos(s_vol, px + 84, vy); lv_obj_set_size(s_vol, pw - 84 - 44, 10);
    lv_obj_set_style_bg_color(s_vol, lv_color_hex(TH->surface), LV_PART_MAIN); lv_obj_set_style_bg_opa(s_vol, LV_OPA_COVER, LV_PART_MAIN);

    /* ---- library ---- */
    const int lw = pt ? W : W - 560 - 32, ly = pt ? 660 : 84, lh = H - ly;
    s_info = line(c, 184, 26, pt ? 400 : lw - 184 - 76, TH->muted, F20, LV_TEXT_ALIGN_LEFT);
    lv_obj_t *rf = lv_button_create(c);
    lv_obj_set_pos(rf, pt ? W - 64 : lw - 64, 6); lv_obj_set_size(rf, 64, 60);
    lv_obj_set_style_bg_color(rf, lv_color_hex(TH->surface), 0); lv_obj_set_style_shadow_width(rf, 0, 0); lv_obj_set_style_radius(rf, 14, 0);
    lv_obj_add_event_cb(rf, scan_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_center(ui_text(rf, LV_SYMBOL_REFRESH, TH->text, F20));

    s_list = box(c, 0, ly, lw, lh);
    lv_obj_add_flag(s_list, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_scroll_dir(s_list, LV_DIR_VER);
    lv_obj_add_event_cb(s_list, scroll_cb, LV_EVENT_SCROLL, NULL);
    s_nrows = lh / ROW_H + 2; if (s_nrows > ROWS) s_nrows = ROWS;
    for (int k = 0; k < s_nrows; k++) {
        lv_obj_t *r = s_rowobj[k] = box(s_list, 0, 0, lw - 10, ROW_H - 4);
        s_rowidx[k] = -1;
        lv_obj_add_flag(r, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_HIDDEN);
        lv_obj_set_style_radius(r, 12, 0);
        lv_obj_set_style_bg_color(r, lv_color_hex(TH->surface), LV_STATE_PRESSED);
        lv_obj_set_style_bg_opa(r, LV_OPA_COVER, LV_STATE_PRESSED);
        line(r, 14, 10, lw - 40, TH->text, F20, LV_TEXT_ALIGN_LEFT);
        line(r, 14, 40, lw - 40, TH->muted, F14, LV_TEXT_ALIGN_LEFT);
        lv_obj_add_event_cb(r, row_cb, LV_EVENT_CLICKED, (void *)(intptr_t)k);
    }
    box(s_list, 0, 0, 1, 1);                                          /* spacer: gives the list its full height */
    s_msg = ui_text(c, "", TH->muted, F20);
    lv_obj_set_pos(s_msg, 14, ly + 20); lv_obj_set_width(s_msg, lw - 28);

    s_artver = -1; s_shown_cur = -2; s_shown_lib = -1; s_drag = false;
    ui_music_tick();
}
void show_music(void)
{
    music_status_t m; music_status(&m);
    if (m.library == MUSIC_UNLOADED || m.library == MUSIC_NO_CARD || (music_stale() && !m.playing)) music_scan();
    s_scroll = m.current > 2 ? (m.current - 2) * ROW_H : 0;            /* open at the song that's playing */
    build();
}

/* ---- refresh ------------------------------------------------------------- */
void ui_music_leave(void) { s_list = s_msg = s_info = s_bar = NULL; s_drag = false; }

void ui_music_tick(void)
{
    /* An alarm takes over the speaker; turning Sound off pauses the music too. */
    music_hold(ui_alarm_ringing() || !anastasia_host_sound_get());

    music_status_t m; music_status(&m);
    const music_track_t *t = music_track(m.current);
    const char *icon = m.playing ? LV_SYMBOL_PAUSE : LV_SYMBOL_PLAY;
    if (s_ccrow) { set(s_cctitle, t ? t->title : ""); set(lv_obj_get_child(s_ccplay, 0), icon); }
    if (!s_list) return;

    int vol = anastasia_host_volume_get();                            /* may change in Control Center */
    if (!lv_slider_is_dragged(s_vol) && lv_slider_get_value(s_vol) != vol) lv_slider_set_value(s_vol, vol, LV_ANIM_OFF);
    set(s_volicon, vol && anastasia_host_sound_get() ? LV_SYMBOL_VOLUME_MAX : LV_SYMBOL_MUTE);

    char b[80];
    if (m.library != s_shown_lib || m.library == MUSIC_SCANNING) {
        bool fresh = m.library != s_shown_lib; s_shown_lib = m.library;
        bool ready = m.library == MUSIC_READY;
        if (m.library == MUSIC_SCANNING) snprintf(b, sizeof(b), "Finding music... %d", m.count);
        else if (ready) snprintf(b, sizeof(b), "%d %s", m.count, m.count == 1 ? "song" : "songs");
        else snprintf(b, sizeof(b), "Music");
        set(s_info, b);
        set(s_msg, m.library == MUSIC_NO_CARD ? "Can't read the microSD card. Check that it's pushed in and formatted as FAT32, then tap the refresh button."
                 : ready && !m.count ? "No MP3 files found. Put some in a folder called Music on the microSD card, then tap the refresh button." : "");
        if (fresh) {
            lv_obj_set_y(lv_obj_get_child(s_list, -1), ready && m.count ? m.count * ROW_H - 1 : 0);
            lv_obj_update_layout(s_list);
            lv_obj_scroll_to_y(s_list, ready ? s_scroll : 0, LV_ANIM_OFF);
            rows_update(true);
        }
    }
    if (m.current != s_shown_cur) {
        s_shown_cur = m.current;
        set(s_title, t ? t->title : "Nothing playing"); set(s_artist, t ? t->artist : "Pick a song to start");
        rows_update(true);
    }
    int v; const uint16_t *px = music_art(&v);
    if (v != s_artver) {
        s_artver = v;
        if (px) {
            memset(&s_img, 0, sizeof(s_img));
            s_img.header.magic = LV_IMAGE_HEADER_MAGIC; s_img.header.cf = LV_COLOR_FORMAT_RGB565;
            s_img.header.w = s_img.header.h = MUSIC_ART; s_img.header.stride = MUSIC_ART * 2;
            s_img.data_size = MUSIC_ART * MUSIC_ART * 2; s_img.data = (const uint8_t *)px;
            lv_image_set_src(s_artimg, &s_img); lv_obj_invalidate(s_artimg);
            lv_obj_remove_flag(s_artimg, LV_OBJ_FLAG_HIDDEN); lv_obj_add_flag(s_noart, LV_OBJ_FLAG_HIDDEN);
        } else { lv_obj_add_flag(s_artimg, LV_OBJ_FLAG_HIDDEN); lv_obj_remove_flag(s_noart, LV_OBJ_FLAG_HIDDEN); }
    }
    if (!s_drag) {
        int mx = m.dur > 0 ? m.dur : 1, val = m.pos > mx ? mx : m.pos;
        if (lv_slider_get_max_value(s_bar) != mx) lv_slider_set_range(s_bar, 0, mx);
        if (lv_slider_get_value(s_bar) != val) lv_slider_set_value(s_bar, val, LV_ANIM_OFF);
        fmt(m.pos, b, sizeof(b)); set(s_tpos, b);
    }
    if (m.dur > 0) fmt(m.dur, b, sizeof(b)); else b[0] = 0;
    set(s_tdur, b);
    set(s_note, m.failed ? "Couldn't play this file" : m.playing && !anastasia_host_sound_get() ? "Paused: Sound is off"
              : m.repeat == MUSIC_REPEAT_ONE ? "Repeating this song" : "");
    set(lv_obj_get_child(s_play, 0), icon);
    tint(s_shuf, m.shuffle); tint(s_rep, m.repeat != MUSIC_REPEAT_OFF);
}

/* ---- Control Center ------------------------------------------------------ */
void ui_music_cc(lv_obj_t *panel)
{
    music_status_t m; music_status(&m);
    s_ccrow = NULL;
    if (m.current < 0) return;
    const int w = ui_w() - 20;
    s_ccrow = box(panel, 0, 0, w, 64);
    lv_obj_set_style_bg_color(s_ccrow, lv_color_hex(TH->surface), 0); lv_obj_set_style_bg_opa(s_ccrow, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(s_ccrow, 16, 0);
    lv_obj_set_pos(ui_text(s_ccrow, LV_SYMBOL_AUDIO, TH->accent, F20), 18, 20);
    s_cctitle = line(s_ccrow, 52, 20, w - 52 - 220, TH->text, F20, LV_TEXT_ALIGN_LEFT);
    round_btn(s_ccrow, LV_SYMBOL_PREV, w - 178, 32, 56, false, prev_cb);
    s_ccplay = round_btn(s_ccrow, LV_SYMBOL_PLAY, w - 108, 32, 56, false, play_cb);
    round_btn(s_ccrow, LV_SYMBOL_NEXT, w - 38, 32, 56, false, next_cb);
    ui_music_tick();
}
void ui_music_cc_closed(void) { s_ccrow = NULL; }
