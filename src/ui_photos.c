/*
 * Camera, and the camera roll: a grid of everything on the card, and a
 * full-screen viewer (swipe, double-tap to zoom, slideshow, delete).
 */
#include <stdio.h>
#include <string.h>
#include "ui_internal.h"
#include "chime.h"
#include "photos.h"
#include "organizer.h"

#define F14 (&lv_font_montserrat_14)
#define F20 (&lv_font_montserrat_20)
#define F28 (&lv_font_montserrat_28)
#define TH  ui_theme()
#define RED 0xFF453A
#define GLASS 0x2C2C2E
#define FW  (ui_w() + 40)
#define FH  (ui_h() + 84)
#define CELLS 64

enum { PG_NONE, PG_CAMERA, PG_GRID, PG_VIEW };
static int s_page; static lv_timer_t *s_timer; static lv_obj_t *s_full;

static void show_view(void);
static void set(lv_obj_t *l, const char *t) { if (strcmp(lv_label_get_text(l), t)) lv_label_set_text(l, t); }
static void show(lv_obj_t *o, bool on) { if (on) lv_obj_remove_flag(o, LV_OBJ_FLAG_HIDDEN); else lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN); }
/* Point an image at pixels. Only redraws if they changed, unless told to. */
static void picture(lv_obj_t *o, lv_image_dsc_t *d, const uint16_t *px, int w, int h, bool again)
{
    if (!px) { show(o, false); return; }
    show(o, true);
    if (d->data == (const uint8_t *)px && d->header.w == w && !again) return;
    memset(d, 0, sizeof(*d));
    d->header.magic = LV_IMAGE_HEADER_MAGIC; d->header.cf = LV_COLOR_FORMAT_RGB565;
    d->header.w = w; d->header.h = h; d->header.stride = w * 2; d->data_size = (uint32_t)w * h * 2; d->data = (const uint8_t *)px;
    lv_image_set_src(o, d);
}
static lv_obj_t *glass(lv_obj_t *p, const char *t, int x, int y, int w, int h, lv_event_cb_t cb)
{
    lv_obj_t *b = ui_button(p, t, x, y, w, h, GLASS, 0xFFFFFF, cb, NULL);
    lv_obj_set_style_radius(b, h / 2, 0);
    return b;
}

/* ---- camera -------------------------------------------------------------- */
static lv_obj_t *s_live, *s_msg, *s_why, *s_retry, *s_shutter, *s_roll, *s_flash, *s_count, *s_timerb, *s_modeb, *s_homeb, *s_rollb, *s_rec;
static lv_image_dsc_t s_live_d, s_roll_d; static uint32_t s_seq, s_flash_at, s_fire_at;
static bool s_open, s_video; static int s_delay, s_seen_saved, s_built;

static void fire(void)
{
    if (s_video) { anastasia_host_video_start(); return; }
    anastasia_host_camera_shoot(); ui_sound_preview(CHIME_COUNT);
    show(s_flash, true); s_flash_at = lv_tick_get();
}
static void shutter_cb(lv_event_t *e)
{
    (void)e;
    if (anastasia_host_camera_state() != CAMERA_LIVE) return;
    int v = anastasia_host_video_state(NULL);
    if (v == VIDEO_ON) { anastasia_host_video_stop(); return; }
    if (v != VIDEO_IDLE) return;
    if (s_fire_at) { s_fire_at = 0; show(s_count, false); return; }       /* second tap calls it off */
    if (!s_delay) { fire(); return; }
    s_fire_at = lv_tick_get() + (uint32_t)s_delay * 1000; if (!s_fire_at) s_fire_at = 1;
}
static const char *timer_name(void) { return s_delay == 0 ? "Timer off" : s_delay == 3 ? "Timer 3s" : "Timer 10s"; }
static void timer_cb(lv_event_t *e) { (void)e; s_delay = s_delay == 0 ? 3 : s_delay == 3 ? 10 : 0; lv_label_set_text(lv_obj_get_child(s_timerb, 0), timer_name()); }
static void mode_cb(lv_event_t *e)
{
    (void)e; if (s_fire_at || anastasia_host_video_state(NULL) != VIDEO_IDLE) return;
    s_video = !s_video; lv_label_set_text(lv_obj_get_child(s_modeb, 0), s_video ? "Video" : "Photo");
}
bool ui_recording(void) { return anastasia_host_video_state(NULL) != VIDEO_IDLE; }
static void retry_cb(lv_event_t *e) { (void)e; anastasia_host_camera_close(); anastasia_host_camera_open(); }
static int s_i;                                                           /* picture in the viewer */
static void roll_cb(lv_event_t *e) { (void)e; photos_status_t st; photos_status(&st); if (st.count) { s_i = 0; show_view(); } else show_photos(); }

void show_camera(void);
static void camera_tick(void)
{
    if (ui_rotation() != s_built) { show_camera(); return; }              /* upside down: same shape, but the lens moved */
    uint32_t seq; int st = anastasia_host_camera_state(); photos_status_t ph; photos_status(&ph);
    anastasia_host_camera_turn(ui_rotation());
    const uint16_t *f = st == CAMERA_LIVE ? anastasia_host_camera_frame(&seq) : NULL;
    if (f && seq != s_seq) { s_seq = seq; picture(s_live, &s_live_d, f, FW, FH, true); }
    if (st != CAMERA_LIVE) show(s_live, false);
    if (ph.saved != s_seen_saved) { s_seen_saved = ph.saved; }
    int secs, v = anastasia_host_video_state(&secs); const bool busy = v != VIDEO_IDLE; char vt[24] = ""; static int vwas; static uint32_t verr_at;
    lv_obj_set_style_bg_color(s_shutter, lv_color_hex(s_video || busy ? RED : 0xFFFFFF), 0); lv_obj_set_style_radius(s_shutter, v == VIDEO_ON ? 24 : LV_RADIUS_CIRCLE, 0);
    show(s_homeb, !busy); show(s_timerb, !busy); show(s_modeb, !busy); show(s_rollb, !busy); show(s_rec, busy);
    if (v == VIDEO_ON) snprintf(vt, sizeof(vt), "%d:%02d", secs / 60, secs % 60); else if (busy) strcpy(vt, v == VIDEO_SAVING ? "Saving" : "Starting");
    if (busy) set(lv_obj_get_child(s_rec, 0), vt);
    if (vwas != VIDEO_IDLE && !busy) { verr_at = anastasia_host_video_error() ? lv_tick_get() - 1 : 0; }     /* say why for 6 seconds */
    vwas = v; if (busy || (verr_at && lv_tick_elaps(verr_at) > 6000)) verr_at = 0;
    if (verr_at) set(s_msg, anastasia_host_video_error());
    else if (ph.save_failed && !ph.saving) set(s_msg, ph.state == PHOTOS_NO_CARD ? "Not saved: no microSD card" : "Not saved: the card is full or can't be written");
    else if (st == CAMERA_FAILED) set(s_msg, "The camera didn't start");
    else if (st != CAMERA_LIVE) set(s_msg, "Starting camera...");
    else if (ph.state == PHOTOS_NO_CARD) set(s_msg, "Insert a microSD card to save photos");
    else set(s_msg, "");
    lv_obj_set_style_bg_opa(s_msg, *lv_label_get_text(s_msg) && st == CAMERA_LIVE ? LV_OPA_COVER : LV_OPA_TRANSP, 0);      /* readable over any picture */
    if (st == CAMERA_FAILED && lv_obj_has_flag(s_why, LV_OBJ_FLAG_HIDDEN)) { char b[480]; anastasia_host_camera_why(b, sizeof(b)); set(s_why, b); }
    show(s_why, st == CAMERA_FAILED); show(s_retry, st == CAMERA_FAILED);
    picture(s_roll, &s_roll_d, photos_thumb(0), PHOTO_THUMB, PHOTO_THUMB, false);
    if (s_flash_at && lv_tick_elaps(s_flash_at) > 90) { s_flash_at = 0; show(s_flash, false); }
    if (s_fire_at) {
        int32_t left = (int32_t)(s_fire_at - lv_tick_get());
        if (left <= 0) { s_fire_at = 0; show(s_count, false); fire(); }
        else { char b[8]; snprintf(b, sizeof(b), "%d", (int)(left + 999) / 1000); set(s_count, b); show(s_count, true); }
    }
}
static void home_cb(lv_event_t *e) { (void)e; ui_go_home(); }
static void page_timer(lv_timer_t *t);

void show_camera(void)
{
    ui_begin(); ui_on_rotate(show_camera, NULL);
    s_full = ui_full(); s_page = PG_CAMERA;
    const int w = FW, h = FH, r = s_built = ui_rotation(); const bool p = ui_portrait();
    s_live = lv_image_create(s_full); lv_obj_remove_flag(s_live, LV_OBJ_FLAG_CLICKABLE); show(s_live, false); memset(&s_live_d, 0, sizeof(s_live_d));
    s_flash = ui_plain(s_full, 0, 0, w, h); lv_obj_set_style_bg_color(s_flash, lv_color_white(), 0); lv_obj_set_style_bg_opa(s_flash, LV_OPA_COVER, 0); show(s_flash, false);
    s_msg = ui_line(s_full, "", w / 2 - 270, h / 2 - 24, 540, 0xFFFFFF, F20); lv_obj_set_style_text_align(s_msg, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_height(s_msg, 48); lv_obj_set_style_pad_top(s_msg, 12, 0); lv_obj_set_style_radius(s_msg, 24, 0); lv_obj_set_style_bg_color(s_msg, lv_color_hex(GLASS), 0);
    s_retry = glass(s_full, "Try again", w / 2 - 90, h / 2 + 40, 180, 60, retry_cb); show(s_retry, false);
    s_why = ui_line(s_full, "", 40, h / 2 + 120, w - 80 - (p ? 0 : 200), 0xC0C0C0, F14); lv_label_set_long_mode(s_why, LV_LABEL_LONG_WRAP); lv_obj_set_height(s_why, LV_SIZE_CONTENT); show(s_why, false);
    s_count = ui_line(s_full, "", 0, h / 4, w, 0xFFFFFF, &lv_font_montserrat_48); lv_obj_set_style_text_align(s_count, LV_TEXT_ALIGN_CENTER, 0); show(s_count, false);
    /* The lens is in the middle of the battery's edge: right (rotation 3), left (1),
     * top (0) or bottom (2). The shutter goes to the opposite edge, so that the
     * hand pressing it stays out of the picture, with the album next to it. */
    const int cx = p ? w / 2 : r == 3 ? 84 : w - 84, cy = !p ? h / 2 : r == 0 ? h - 96 : 130;
    s_homeb = glass(s_full, LV_SYMBOL_LEFT "  Home", 20, 56, 140, 56, home_cb);
    s_modeb = glass(s_full, s_video ? "Video" : "Photo", !p ? (r != 3 ? 190 : w - 300) : r == 0 ? w - 170 : 20, !p ? h - 76 : r == 0 ? h - 124 : 132, p ? 150 : 110, 56, mode_cb);
    s_rec = ui_plain(s_full, w / 2 - 65, p && r != 0 ? 210 : 56, 130, 48); lv_obj_set_style_radius(s_rec, 24, 0); lv_obj_set_style_bg_color(s_rec, lv_color_hex(RED), 0); lv_obj_set_style_bg_opa(s_rec, LV_OPA_COVER, 0);
    lv_obj_center(ui_text(s_rec, "", 0xFFFFFF, F20)); show(s_rec, false);
    s_timerb = glass(s_full, timer_name(), !p && r != 3 ? 20 : w - 170, p ? 56 : h - 76, 150, 56, timer_cb);
    s_shutter = lv_button_create(s_full); lv_obj_set_size(s_shutter, 100, 100); lv_obj_set_pos(s_shutter, cx - 50, cy - 50);
    lv_obj_set_style_radius(s_shutter, LV_RADIUS_CIRCLE, 0); lv_obj_set_style_shadow_width(s_shutter, 0, 0);
    lv_obj_set_style_bg_color(s_shutter, lv_color_white(), 0); lv_obj_set_style_bg_color(s_shutter, lv_color_hex(0xB0B0B0), LV_STATE_PRESSED);
    lv_obj_set_style_outline_width(s_shutter, 5, 0); lv_obj_set_style_outline_pad(s_shutter, 6, 0); lv_obj_set_style_outline_color(s_shutter, lv_color_white(), 0);
    lv_obj_add_event_cb(s_shutter, shutter_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *rb = s_rollb = lv_button_create(s_full); lv_obj_set_size(rb, 84, 84); lv_obj_set_pos(rb, p ? (r == 0 ? 40 : w - 126) : r == 3 ? 42 : w - 126, p && r != 0 ? 132 : h - (p ? 138 : 124));
    lv_obj_set_style_radius(rb, 16, 0); lv_obj_set_style_clip_corner(rb, true, 0); lv_obj_set_style_pad_all(rb, 0, 0); lv_obj_set_style_shadow_width(rb, 0, 0);
    lv_obj_set_style_bg_color(rb, lv_color_hex(GLASS), 0); lv_obj_add_event_cb(rb, roll_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_center(ui_text(rb, LV_SYMBOL_IMAGE, 0xFFFFFF, F28));
    s_roll = lv_image_create(rb); lv_obj_center(s_roll); lv_obj_remove_flag(s_roll, LV_OBJ_FLAG_CLICKABLE); memset(&s_roll_d, 0, sizeof(s_roll_d)); show(s_roll, false);
    photos_status_t ph; photos_status(&ph); s_seen_saved = ph.saved;
    photos_load(); photos_want_thumbs(0, 0);
    anastasia_host_camera_turn(ui_rotation());
    if (!s_open) { s_open = true; anastasia_host_camera_open(); }
    s_timer = lv_timer_create(page_timer, 16, NULL);
    camera_tick();
}

/* ---- grid ---------------------------------------------------------------- */
static lv_obj_t *s_grid, *s_size, *s_cell[CELLS], *s_info, *s_empty; static lv_image_dsc_t s_cell_d[CELLS];
static int s_cells, s_ver, s_scroll;

static int cols(void) { return ui_portrait() ? 4 : 7; }
static int pitch(void) { return ui_w() / cols(); }
static void grid_fill(void)
{
    const int C = cols(), P = pitch(); int first = lv_obj_get_scroll_y(s_grid) / P; if (first < 0) first = 0;
    photos_status_t st; photos_status(&st); first *= C;
    for (int k = 0; k < s_cells; k++) {
        const int i = first + (k - first % s_cells + s_cells) % s_cells;          /* a picture keeps its cell while on screen */
        lv_obj_t *o = s_cell[k];
        if (i >= st.count) { show(o, false); continue; }
        show(o, true); lv_obj_set_user_data(o, (void *)(intptr_t)i); lv_obj_set_pos(o, i % C * P, i / C * P);
        picture(lv_obj_get_child(o, 1), &s_cell_d[k], photos_thumb(i), PHOTO_THUMB, PHOTO_THUMB, false);
        lv_obj_t *tag = lv_obj_get_child(o, 2); const bool vid = photos_is_video(i); show(tag, vid);
        if (vid) { char b[24]; int sec = photos_secs(i); if (sec < 0) strcpy(b, LV_SYMBOL_PLAY); else snprintf(b, sizeof(b), LV_SYMBOL_PLAY " %d:%02d", sec / 60, sec % 60); set(tag, b); }
    }
    photos_want_thumbs(first, first + s_cells - 1);
}
static void grid_scroll_cb(lv_event_t *e) { (void)e; if (s_page == PG_GRID) grid_fill(); }
static void cell_cb(lv_event_t *e) { s_i = (int)(intptr_t)lv_obj_get_user_data(lv_event_get_current_target(e)); s_scroll = lv_obj_get_scroll_y(s_grid); show_view(); }
static void grid_list(void)
{
    photos_status_t st; photos_status(&st); s_ver = st.version; char b[40] = "";
    if (st.count) snprintf(b, sizeof(b), "%d photo%s", st.count, st.count == 1 ? "" : "s");
    set(s_info, b);
    set(s_empty, st.count ? "" : st.state == PHOTOS_NO_CARD ? "Insert a microSD card (FAT32) to see photos" : st.state == PHOTOS_READY ? "No photos yet. Take one with Camera, or copy\nsome into a Photos folder on the card." : "Looking for photos...");
    for (int k = 0; k < CELLS; k++) s_cell_d[k].data = NULL;
    lv_obj_set_height(s_size, (st.count + cols() - 1) / cols() * pitch());
    lv_obj_update_layout(s_grid);
    grid_fill();
}
static void grid_keep(void) { s_scroll = 0; }
static void to_camera_cb(lv_event_t *e) { (void)e; show_camera(); }
static void grid_build(void)
{
    lv_obj_t *r = ui_begin(); ui_on_rotate(grid_build, grid_keep); s_page = PG_GRID;
    ui_back_home(r);
    ui_line(r, "Photos", 190, 20, 110, TH->text, F28);
    s_info = ui_line(r, "", 305, 27, 190, TH->muted, F20);
    ui_button(r, "Camera", ui_w() - 140, 6, 140, 60, TH->surface, TH->text, to_camera_cb, NULL);
    s_grid = ui_plain(r, 0, 82, ui_w(), ui_h() - 82);
    lv_obj_add_flag(s_grid, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE); lv_obj_set_scroll_dir(s_grid, LV_DIR_VER);
    s_size = ui_plain(s_grid, 0, 0, 1, 1);
    s_cells = (((ui_h() - 82) / pitch()) + 2) * cols(); if (s_cells > CELLS) s_cells = CELLS / cols() * cols();
    for (int k = 0; k < s_cells; k++) {
        lv_obj_t *o = s_cell[k] = ui_plain(s_grid, 0, 0, PHOTO_THUMB, PHOTO_THUMB); lv_obj_add_flag(o, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_style_bg_color(o, lv_color_hex(TH->surface), 0); lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
        lv_obj_add_event_cb(o, cell_cb, LV_EVENT_CLICKED, NULL);
        lv_obj_center(ui_text(o, LV_SYMBOL_IMAGE, TH->muted, F28));       /* until the picture is ready, or if it's damaged */
        lv_obj_t *im = lv_image_create(o); lv_obj_remove_flag(im, LV_OBJ_FLAG_CLICKABLE); show(im, false);
        lv_obj_t *tag = ui_text(o, "", 0xFFFFFF, F14); lv_obj_align(tag, LV_ALIGN_BOTTOM_LEFT, 6, -6); lv_obj_set_style_bg_color(tag, lv_color_black(), 0); lv_obj_set_style_bg_opa(tag, LV_OPA_COVER, 0); lv_obj_set_style_pad_all(tag, 4, 0); lv_obj_set_style_radius(tag, 6, 0); show(tag, false);
    }
    s_empty = ui_line(r, "", 0, ui_h() / 2 - 40, ui_w(), TH->muted, F20); lv_label_set_long_mode(s_empty, LV_LABEL_LONG_WRAP); lv_obj_set_height(s_empty, LV_SIZE_CONTENT); lv_obj_set_style_text_align(s_empty, LV_TEXT_ALIGN_CENTER, 0);
    grid_list();
    lv_obj_scroll_to_y(s_grid, s_scroll, LV_ANIM_OFF);
    lv_obj_add_event_cb(s_grid, grid_scroll_cb, LV_EVENT_SCROLL, NULL); grid_fill();
    s_timer = lv_timer_create(page_timer, 60, NULL);
}
void show_photos(void) { s_scroll = 0; photos_load(); grid_build(); }

/* ---- viewer -------------------------------------------------------------- */
static lv_obj_t *s_im[3], *s_zoom, *s_bars, *s_title, *s_play, *s_note, *s_ask; static lv_image_dsc_t s_im_d[3], s_zoom_d;
static uint32_t s_id, s_tap_at, s_next_at; static int s_dx, s_from, s_zx, s_zy, s_moved; static uint32_t s_anim_at;
static bool s_zoomed, s_slide;

static void view_want(void) { photos_want_view(s_i, FW, FH); const photo_t *p = photos_at(s_i); s_id = p ? p->id : 0; }
static void zoom_off(void) { s_zoomed = false; show(s_zoom, false); s_zoom_d.data = NULL; photos_want_zoom(-1); }
static void view_draw(void)
{
    bool bad[3]; char b[64] = "";
    for (int k = 0; k < 3; k++) {
        const int i = s_i + k - 1, x = s_dx + (k - 1) * (FW + 20); const uint16_t *px = photos_view(i, &bad[k]);
        bool on = x > -FW && x < FW && !(s_zoomed && s_zoom_d.data);
        lv_obj_set_x(s_im[k], x);
        if (!on || !px) show(s_im[k], false); else picture(s_im[k], &s_im_d[k], px, FW, FH, false);
    }
    if (s_zoomed) { picture(s_zoom, &s_zoom_d, photos_zoom(s_i), FW * 2, FH * 2, false); lv_obj_set_pos(s_zoom, s_zx, s_zy); }
    bool f; const bool ready = photos_view(s_i, &f) != NULL;
    set(s_note, s_dx ? "" : photos_is_video(s_i) && (ready || bad[1]) ? LV_SYMBOL_PLAY "  Video: play it on a phone or computer" : bad[1] ? "This picture can't be shown" : !ready ? "Loading..." : s_zoomed && !s_zoom_d.data ? "Zooming in..." : "");
    const photo_t *p = photos_at(s_i); photos_status_t st; photos_status(&st);
    if (p) {
        int y, m, d, t = p->when % 1440; org_civil(p->when / 1440, &y, &m, &d); static const char *M = "JanFebMarAprMayJunJulAugSepOctNovDec";
        if (y >= 1990) snprintf(b, sizeof(b), "%.3s %d, %d  %d:%02d %s     %d of %d", M + (m - 1) * 3, d, y, (t / 60 + 11) % 12 + 1, t % 60, t < 720 ? "AM" : "PM", s_i + 1, st.count);
        else snprintf(b, sizeof(b), "%d of %d", s_i + 1, st.count);
    }
    set(s_title, b);
}
static void go(int dir)                                                   /* slides over from wherever the finger left it */
{
    if (!photos_at(s_i + dir)) dir = 0;
    if (dir) { zoom_off(); s_i += dir; view_want(); s_dx += dir * (FW + 20); for (int k = 0; k < 3; k++) s_im_d[k].data = NULL; }
    s_from = s_dx; s_anim_at = lv_tick_get(); if (!s_anim_at) s_anim_at = 1;
    view_draw();
}
static void clamp_zoom(void)
{
    s_zx = LV_CLAMP(-FW, s_zx, 0); s_zy = LV_CLAMP(-FH, s_zy, 0);
}
static void slide_stop(void) { if (s_slide) { s_slide = false; lv_label_set_text(lv_obj_get_child(s_play, 0), LV_SYMBOL_PLAY "  Slideshow"); } }
static void pad_cb(lv_event_t *e)
{
    lv_event_code_t c = lv_event_get_code(e); lv_indev_t *in = lv_indev_active(); lv_point_t v;
    if (s_page != PG_VIEW || !in) return;
    if (c == LV_EVENT_PRESSED) { s_moved = 0; s_anim_at = 0; }
    else if (c == LV_EVENT_PRESSING) {
        lv_indev_get_vect(in, &v); if (!v.x && !v.y) return;
        s_moved += LV_ABS(v.x) + LV_ABS(v.y);
        if (s_zoomed) { s_zx += v.x; s_zy += v.y; clamp_zoom(); }
        else if (s_moved > 12) { slide_stop(); bool end = s_dx + v.x > 0 ? !photos_at(s_i - 1) : !photos_at(s_i + 1); s_dx += end ? v.x / 3 : v.x; }
        view_draw();
    } else if (c == LV_EVENT_RELEASED || c == LV_EVENT_PRESS_LOST) {
        if (s_zoomed || s_moved <= 12) { if (s_dx) go(0); } else go(s_dx < -FW / 8 ? 1 : s_dx > FW / 8 ? -1 : 0);
    } else if (c == LV_EVENT_SHORT_CLICKED && s_moved <= 12) {
        if (s_tap_at && lv_tick_elaps(s_tap_at) < 350) {                  /* double tap: zoom at the finger, or back out */
            s_tap_at = 0; lv_indev_get_point(in, &v);
            if (photos_is_video(s_i)) ; else if (s_zoomed) zoom_off(); else { slide_stop(); s_zoomed = true; s_zx = -v.x; s_zy = -v.y; clamp_zoom(); photos_want_zoom(s_i); }
            view_draw();
        } else if (!(s_tap_at = lv_tick_get())) s_tap_at = 1;
    }
}
static void to_grid_cb(lv_event_t *e) { (void)e; grid_build(); }
static void slide_cb(lv_event_t *e)
{
    (void)e;
    if (s_slide) { slide_stop(); return; }
    zoom_off(); s_slide = true; s_next_at = lv_tick_get(); show(s_bars, false); lv_label_set_text(lv_obj_get_child(s_play, 0), LV_SYMBOL_PAUSE "  Stop"); view_draw();
}
static void ask_cb(lv_event_t *e) { (void)e; slide_stop(); show(s_ask, true); }
static void no_cb(lv_event_t *e) { (void)e; show(s_ask, false); }
static void yes_cb(lv_event_t *e) { (void)e; show(s_ask, false); zoom_off(); photos_delete(s_i); }

static void view_tick(void)
{
    photos_status_t st; photos_status(&st);
    if (st.version != s_ver) {                                            /* something was deleted or added: find our place again */
        s_ver = st.version; if (!st.count) { grid_build(); return; }
        int i = 0; while (i < st.count && photos_at(i)->id != s_id) i++;
        if (i < st.count) s_i = i; else if (s_i >= st.count) s_i = st.count - 1;
        for (int k = 0; k < 3; k++) s_im_d[k].data = NULL;
        view_want();
    }
    if (s_tap_at && lv_tick_elaps(s_tap_at) >= 350) { s_tap_at = 0; show(s_bars, lv_obj_has_flag(s_bars, LV_OBJ_FLAG_HIDDEN)); }
    if (s_anim_at) {
        int t = (int)lv_tick_elaps(s_anim_at); const int T = 220;
        if (t >= T) { s_dx = 0; s_anim_at = 0; } else { int q = T - t; s_dx = (int)((long long)s_from * q * q / (T * T)); }
    }
    bool f;
    if (s_slide && !s_anim_at && lv_tick_elaps(s_next_at) > 4000 && (photos_view((s_i + 1) % st.count, &f) || f || s_i + 1 >= st.count)) {
        s_next_at = lv_tick_get();
        if (s_i + 1 < st.count) go(1); else { s_i = 0; for (int k = 0; k < 3; k++) s_im_d[k].data = NULL; view_want(); }
    }
    view_draw();
}
static void show_view(void)
{
    ui_begin(); ui_on_rotate(show_view, NULL);
    photos_status_t st; photos_status(&st); s_ver = st.version; if (s_i >= st.count) s_i = st.count ? st.count - 1 : 0;
    s_full = ui_full(); s_page = PG_VIEW; const int w = FW, h = FH;
    lv_obj_t *pad = ui_plain(s_full, 0, 0, w, h); lv_obj_add_flag(pad, LV_OBJ_FLAG_CLICKABLE); lv_obj_add_event_cb(pad, pad_cb, LV_EVENT_ALL, NULL);
    for (int k = 0; k < 3; k++) { s_im[k] = lv_image_create(pad); lv_obj_remove_flag(s_im[k], LV_OBJ_FLAG_CLICKABLE); show(s_im[k], false); s_im_d[k].data = NULL; }
    s_zoom = lv_image_create(pad); lv_obj_remove_flag(s_zoom, LV_OBJ_FLAG_CLICKABLE); show(s_zoom, false); s_zoom_d.data = NULL;
    s_note = ui_line(s_full, "", 40, h - 130, w - 80, 0xFFFFFF, F20); lv_obj_set_style_text_align(s_note, LV_TEXT_ALIGN_CENTER, 0);
    s_bars = ui_plain(s_full, 0, 0, w, h);
    glass(s_bars, LV_SYMBOL_LEFT "  Photos", 20, 56, 150, 56, to_grid_cb);
    lv_obj_t *tb = ui_plain(s_bars, w - 470, 56, 450, 56); lv_obj_set_style_radius(tb, 28, 0); lv_obj_set_style_bg_color(tb, lv_color_hex(GLASS), 0); lv_obj_set_style_bg_opa(tb, LV_OPA_COVER, 0);
    s_title = ui_line(tb, "", 15, 16, 420, 0xFFFFFF, F20); lv_obj_set_style_text_align(s_title, LV_TEXT_ALIGN_CENTER, 0);
    s_play = glass(s_bars, s_slide ? LV_SYMBOL_PAUSE "  Stop" : LV_SYMBOL_PLAY "  Slideshow", 20, h - 76, 200, 56, slide_cb);
    lv_obj_t *del = glass(s_bars, LV_SYMBOL_TRASH "  Delete", w - 180, h - 76, 160, 56, ask_cb); lv_obj_set_style_text_color(lv_obj_get_child(del, 0), lv_color_hex(0xFF6961), 0);
    if (s_slide) show(s_bars, false);
    s_ask = ui_plain(s_full, 0, 0, w, h); lv_obj_add_flag(s_ask, LV_OBJ_FLAG_CLICKABLE); lv_obj_set_style_bg_color(s_ask, lv_color_black(), 0); lv_obj_set_style_bg_opa(s_ask, LV_OPA_60, 0);
    lv_obj_t *c = ui_card(s_ask); lv_obj_set_size(c, 480, 200); lv_obj_center(c); lv_obj_set_style_pad_all(c, 0, 0);
    lv_obj_t *q = ui_line(c, "Delete this from the card?", 20, 36, 440, TH->text, F20); lv_obj_set_style_text_align(q, LV_TEXT_ALIGN_CENTER, 0);
    ui_button(c, "Cancel", 24, 110, 204, 64, TH->bg, TH->text, no_cb, NULL); ui_button(c, "Delete it", 250, 110, 204, 64, RED, 0xFFFFFF, yes_cb, NULL); show(s_ask, false);
    s_zoomed = false; s_dx = 0; s_anim_at = s_tap_at = 0; s_next_at = lv_tick_get(); photos_want_zoom(-1);
    view_want(); view_draw();
    s_timer = lv_timer_create(page_timer, 16, NULL);
}

/* ---- shared -------------------------------------------------------------- */
static void page_timer(lv_timer_t *t)
{
    (void)t;
    if (s_page == PG_CAMERA) camera_tick();
    else if (s_page == PG_VIEW) view_tick();
    else if (s_page == PG_GRID) {
        photos_status_t st; photos_status(&st); static int was;
        if (st.version != s_ver || st.state != was) { was = st.state; grid_list(); } else grid_fill();
    }
}
void ui_photos_leave(void)
{
    if (s_page == PG_VIEW) { photos_want_zoom(-1); photos_want_view(-1, 0, 0); }
    if (s_page != PG_NONE) photos_want_thumbs(0, -1);
    if (s_timer) { lv_timer_delete(s_timer); s_timer = NULL; }
    s_page = PG_NONE; s_full = NULL; s_fire_at = s_flash_at = 0;
}
/* The camera is switched off here rather than on leaving, so turning the
 * device, which rebuilds the page, doesn't restart it. */
void ui_photos_tick(void)
{
    if (s_open && s_page != PG_CAMERA) { s_open = false; anastasia_host_camera_close(); }
    if (s_page != PG_VIEW) s_slide = false;
}
