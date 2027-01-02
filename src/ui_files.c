/*
 * Files: browse and manage the microSD card.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include "ui_internal.h"
#include "files.h"
#include "music.h"
#include "organizer.h"

#define F14 (&lv_font_montserrat_14)
#define F20 (&lv_font_montserrat_20)
#define F28 (&lv_font_montserrat_28)
#define TH  ui_theme()
#define ORANGE 0xFF9F0A
#define RED    0xFF453A
#define ROW_H  68
#define ROWS   24
#define BAR_H  76

enum { M_NONE, M_NEW, M_NAME, M_DELETE, M_VIEW };
enum { NAME_FOLDER, NAME_TEXT, NAME_RENAME };

static lv_obj_t *s_root, *s_list, *s_rowo[ROWS], *s_pathl, *s_info, *s_empty, *s_up, *s_bar, *s_prog, *s_progl, *s_selbtn, *s_modal, *s_ta, *s_mmsg, *s_savebtn;
static int  s_rowi[ROWS], s_nrows, s_ver, s_res, s_barkey, s_shownview;
static bool s_selmode; static uint8_t s_sel[FILES_MAX]; static int s_nsel;
static int  s_mkind, s_nkind; static char s_target[256];          /* item being renamed or viewed */
static char *s_keep; static bool s_keepkb;                        /* typed text and keyboard, across a turn */
static int  s_scroll[16], s_depth, s_wantscroll; static uint32_t s_msgat;
static lv_image_dsc_t s_img;

static void bar_draw(void);
static void modal_draw(void);

static void set(lv_obj_t *l, const char *t) { if (strcmp(lv_label_get_text(l), t)) lv_label_set_text(l, t); }
static const char *ext(const char *n) { const char *d = strrchr(n, '.'); return d && d != n ? d + 1 : ""; }
static bool any_ext(const char *n, const char *list)              /* list: " jpg png " */
{
    char k[16]; if (strlen(ext(n)) > 10 || !*ext(n)) return false;
    snprintf(k, sizeof(k), " %s ", ext(n)); for (char *p = k; *p; p++) if (*p >= 'A' && *p <= 'Z') *p += 32;
    return strstr(list, k) != NULL;
}
static bool is_text(const char *n)  { return any_ext(n, " txt md log csv json xml ini cfg conf yml yaml html css js c h cpp hpp ino py sh gpx nmea srt "); }
static bool is_image(const char *n) { return any_ext(n, " jpg jpeg png "); }
static bool is_song(const char *n)  { return any_ext(n, " mp3 "); }
static void fmt_size(uint64_t b, char *o, size_t n)
{
    if (b < 1000) snprintf(o, n, "%d bytes", (int)b);
    else if (b < 1000000) snprintf(o, n, "%d KB", (int)((b + 500) / 1000));
    else if (b < 1000000000) snprintf(o, n, "%.1f MB", b / 1e6);
    else snprintf(o, n, "%.1f GB", b / 1e9);
}
static void fmt_date(int32_t t, char *o, size_t n)
{
    static const char *M = "JanFebMarAprMayJunJulAugSepOctNovDec"; int y, m, d;
    org_civil(t / 1440, &y, &m, &d);
    if (t <= 0 || y < 1990) o[0] = 0; else snprintf(o, n, "%.3s %d, %d", M + (m - 1) * 3, d, y);
}
static void toast(const char *t, bool ok)
{
    set(s_info, t); lv_obj_set_style_text_color(s_info, lv_color_hex(ok ? TH->muted : ORANGE), 0);
    s_msgat = lv_tick_get(); if (!s_msgat) s_msgat = 1;
}

/* ---- list ---------------------------------------------------------------- */
static void row_fill(int k, int i)
{
    const files_entry_t *e = files_entry(i); lv_obj_t *r = s_rowo[k];
    s_rowi[k] = e ? i : -1;
    if (!e) { lv_obj_add_flag(r, LV_OBJ_FLAG_HIDDEN); return; }
    lv_obj_remove_flag(r, LV_OBJ_FLAG_HIDDEN); lv_obj_set_y(r, i * ROW_H);
    lv_obj_t *ic = lv_obj_get_child(r, 0), *ck = lv_obj_get_child(r, 3);
    set(ic, e->dir ? LV_SYMBOL_DIRECTORY : is_song(e->name) ? LV_SYMBOL_AUDIO : is_image(e->name) ? LV_SYMBOL_IMAGE : LV_SYMBOL_FILE);
    lv_obj_set_style_text_color(ic, lv_color_hex(e->dir ? TH->accent : TH->muted), 0);
    set(lv_obj_get_child(r, 1), e->name);
    char b[64], s[24], d[24]; fmt_date(e->when, d, sizeof(d)); fmt_size(e->size, s, sizeof(s));
    if (e->dir) snprintf(b, sizeof(b), "%s%s%s", "Folder", d[0] ? "   " : "", d); else snprintf(b, sizeof(b), "%s%s%s", s, d[0] ? "   " : "", d);
    set(lv_obj_get_child(r, 2), b);
    bool on = s_selmode && s_sel[i];
    set(ck, !s_selmode ? (e->dir ? LV_SYMBOL_RIGHT : "") : on ? LV_SYMBOL_OK : "");
    lv_obj_set_style_text_color(ck, lv_color_hex(on ? TH->accent : TH->muted), 0);
    lv_obj_set_style_bg_opa(r, on ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
}
static void rows(bool all)
{
    files_status_t f; files_status(&f);
    int first = lv_obj_get_scroll_y(s_list) / ROW_H; if (first < 0) first = 0;
    for (int i = first; i < first + s_nrows; i++) {
        int k = i % s_nrows, want = i < f.count ? i : -1;
        if (all || s_rowi[k] != want) row_fill(k, want);
    }
}
static void scroll_cb(lv_event_t *e) { (void)e; if (s_list) rows(false); }
static void select_clear(void) { memset(s_sel, 0, sizeof(s_sel)); s_nsel = 0; }
static void select_mode(bool on)
{
    s_selmode = on; select_clear();
    set(lv_obj_get_child(s_selbtn, 0), on ? "Done" : "Select");
    rows(true); bar_draw();
}
static void toggle(int i) { s_sel[i] = !s_sel[i]; s_nsel += s_sel[i] ? 1 : -1; rows(true); bar_draw(); }

static void go(const char *name)
{
    if (!strcmp(name, "..")) { if (s_depth > 0) s_depth--; s_wantscroll = s_depth < 16 ? s_scroll[s_depth] : 0; }
    else { if (s_depth < 16) s_scroll[s_depth] = lv_obj_get_scroll_y(s_list); s_depth++; s_wantscroll = 0; }
    files_open(name);
}
static void view(const char *name)
{
    snprintf(s_target, sizeof(s_target), "%s", name);
    bool ok = is_image(name) ? files_view_image(name, ui_w(), ui_h() - 84) : is_text(name) ? files_view_text(name) : true;
    if (!ok) { toast("Wait for the current job to finish first.", false); return; }
    s_mkind = M_VIEW; modal_draw();
}
static void row_cb(lv_event_t *e)
{
    int i = s_rowi[(intptr_t)lv_event_get_user_data(e)]; const files_entry_t *f = files_entry(i);
    if (!f) return;
    if (lv_event_get_code(e) == LV_EVENT_LONG_PRESSED) { if (!s_selmode) select_mode(true); if (!s_sel[i]) toggle(i); return; }
    if (s_selmode) { toggle(i); return; }
    if (f->dir) { go(f->name); return; }
    if (is_song(f->name)) { char p[FILES_PATH]; files_full_path(f->name, p); music_play_path(p); show_music(); return; }
    view(f->name);
}

/* ---- bottom bar: selection tools, clipboard, or progress ------------------ */
static const char **picked(int *n)                                /* names of the selected rows; free() it */
{
    const char **v = malloc(sizeof(char *) * (size_t)(s_nsel + 1)); int k = 0; files_status_t f; files_status(&f);
    for (int i = 0; v && i < f.count && k < s_nsel; i++) if (s_sel[i]) v[k++] = files_entry(i)->name;
    *n = k; return v;
}
static void clip(bool cut)
{
    int n; const char **v = picked(&n);
    if (v && n && files_clip_set(v, n, cut)) select_mode(false);
    free(v);
}
static void copy_cb(lv_event_t *e)   { (void)e; clip(false); }
static void cut_cb(lv_event_t *e)    { (void)e; clip(true); }
static void delete_cb(lv_event_t *e) { (void)e; s_mkind = M_DELETE; modal_draw(); }
static void all_cb(lv_event_t *e)
{
    (void)e; files_status_t f; files_status(&f); bool on = s_nsel < f.count;
    select_clear(); for (int i = 0; on && i < f.count; i++) s_sel[i] = 1;
    s_nsel = on ? f.count : 0; rows(true); bar_draw();
}
static void rename_cb(lv_event_t *e)
{
    (void)e; int n; const char **v = picked(&n);
    if (v && n == 1) { snprintf(s_target, sizeof(s_target), "%s", v[0]); s_mkind = M_NAME; s_nkind = NAME_RENAME; free(s_keep); s_keep = NULL; modal_draw(); }
    free(v);
}
static void paste_cb(lv_event_t *e)  { (void)e; files_paste(); bar_draw(); }
static void clear_cb(lv_event_t *e)  { (void)e; files_clip_clear(); bar_draw(); }
static void cancel_cb(lv_event_t *e) { (void)e; files_cancel(); }

static lv_obj_t *tool(const char *icon, const char *label, int x, int w, uint32_t col, bool on, lv_event_cb_t cb)
{
    char t[40]; snprintf(t, sizeof(t), "%s%s%s", icon, *icon && *label ? "  " : "", label);
    lv_obj_t *b = ui_button(s_bar, t, x, 8, w, 60, TH->surface, col, cb, NULL);
    if (!on) { lv_obj_add_state(b, LV_STATE_DISABLED); lv_obj_set_style_opa(b, LV_OPA_40, 0); }
    return b;
}
static void bar_draw(void)
{
    files_status_t f; files_status(&f);
    const int W = ui_w(); const bool pt = ui_portrait(); char b[80];
    lv_obj_clean(s_bar); s_prog = s_progl = NULL;
    bool job = f.busy && s_mkind != M_VIEW, show = job || s_selmode || f.clip;
    s_barkey = job ? 1 : s_selmode ? 2 : f.clip ? 3 : 0;
    if (show) lv_obj_remove_flag(s_bar, LV_OBJ_FLAG_HIDDEN); else lv_obj_add_flag(s_bar, LV_OBJ_FLAG_HIDDEN);
    lv_obj_set_height(s_list, ui_h() - 146 - (show ? BAR_H : 0));
    if (job) {
        s_progl = ui_line(s_bar, "", 8, 10, W - 160, TH->text, F20);
        s_prog = lv_bar_create(s_bar); lv_obj_set_pos(s_prog, 8, 46); lv_obj_set_size(s_prog, W - 164, 10);
        lv_obj_set_style_bg_color(s_prog, lv_color_hex(TH->surface), 0); lv_obj_set_style_bg_opa(s_prog, LV_OPA_COVER, 0);
        lv_obj_set_style_bg_color(s_prog, lv_color_hex(TH->accent), LV_PART_INDICATOR);
        tool("", "Cancel", W - 132, 132, TH->text, true, cancel_cb);
    } else if (s_selmode) {
        const int g = 10, w = (W - 4 * g) / 5; bool any = s_nsel > 0;
        tool(LV_SYMBOL_COPY,  "Copy",   0,           w, TH->text, any, copy_cb);
        tool(LV_SYMBOL_CUT,   "Cut",    (w + g),     w, TH->text, any, cut_cb);
        tool(pt ? "" : LV_SYMBOL_EDIT,  "Rename", (w + g) * 2, w, TH->text, s_nsel == 1, rename_cb);
        tool(pt ? "" : LV_SYMBOL_TRASH, "Delete", (w + g) * 3, w, RED, any, delete_cb);
        tool("", "All", (w + g) * 4, w, TH->text, f.count > 0, all_cb);
    } else if (f.clip) {
        snprintf(b, sizeof(b), "%d %s %s", f.clip, f.clip == 1 ? "item" : "items", f.clip_cut ? "to move" : "copied");
        ui_line(s_bar, b, 8, 26, W - 360, TH->muted, F20);
        tool("", "Clear", W - 332, 110, TH->text, true, clear_cb);
        lv_obj_t *p = tool(LV_SYMBOL_PASTE, f.clip_cut ? "Move here" : "Paste here", W - 210, 210, 0xFFFFFF, true, paste_cb);
        lv_obj_set_style_bg_color(p, lv_color_hex(TH->accent), 0);
    }
}

/* ---- dialogs and viewer --------------------------------------------------- */
static void modal_close(void)
{
    if (s_mkind == M_VIEW) files_view_close();
    s_mkind = M_NONE; free(s_keep); s_keep = NULL;
    modal_draw();
}
static void close_cb(lv_event_t *e)
{
    /* Unsaved changes: the first tap asks. */
    if (s_mkind == M_VIEW && s_ta && s_savebtn && !lv_obj_has_flag(s_savebtn, LV_OBJ_FLAG_HIDDEN)) {
        lv_obj_t *b = lv_event_get_target(e);
        if (!lv_obj_has_state(b, LV_STATE_USER_1)) {
            lv_obj_add_state(b, LV_STATE_USER_1); lv_obj_set_style_bg_color(b, lv_color_hex(RED), 0);
            set(lv_obj_get_child(b, 0), "Discard?"); return;
        }
    }
    modal_close();
}
static void pick_new_cb(lv_event_t *e)
{
    s_nkind = (int)(intptr_t)lv_event_get_user_data(e); s_mkind = M_NAME; free(s_keep); s_keep = NULL; modal_draw();
}
static void name_ok_cb(lv_event_t *e)
{
    (void)e; char n[256]; snprintf(n, sizeof(n) - 8, "%s", lv_textarea_get_text(s_ta));
    const char *why = files_bad_name(n);
    if (!why && s_nkind == NAME_TEXT && !*ext(n)) strcat(n, ".txt");
    if (why) { set(s_mmsg, why); return; }
    bool ok = s_nkind == NAME_FOLDER ? files_mkdir(n) : s_nkind == NAME_TEXT ? files_new_text(n) : !strcmp(n, s_target) || files_rename(s_target, n);
    if (!ok) { set(s_mmsg, "Wait for the current job to finish first."); return; }
    if (s_selmode) select_mode(false);
    modal_close();
}
static void del_ok_cb(lv_event_t *e)
{
    (void)e; int n; const char **v = picked(&n); bool ok = v && n && files_delete(v, n); free(v);
    modal_close();
    if (ok) select_mode(false); else toast("Wait for the current job to finish first.", false);
}
static void text_changed_cb(lv_event_t *e) { (void)e; if (s_savebtn) lv_obj_remove_flag(s_savebtn, LV_OBJ_FLAG_HIDDEN); }
static void text_save_cb(lv_event_t *e)
{
    (void)e; if (files_save_text(s_target, lv_textarea_get_text(s_ta))) modal_close();
}
static void view_kb(bool open) { if (s_mkind == M_VIEW && s_ta) lv_obj_set_height(s_ta, ui_h() - 84 - (open ? 308 : 0)); }

static lv_obj_t *dialog(const char *title, int h)                 /* dimmed backdrop + card */
{
    lv_obj_set_style_bg_opa(s_modal, LV_OPA_80, 0);
    const int w = ui_w() < 720 ? ui_w() : 720;
    lv_obj_t *c = ui_card(s_modal);
    lv_obj_set_size(c, w, h); lv_obj_set_pos(c, 20 + (ui_w() - w) / 2, 40); lv_obj_set_style_pad_all(c, 0, 0); lv_obj_remove_flag(c, LV_OBJ_FLAG_SCROLLABLE);
    ui_line(c, title, 24, 22, w - 48, TH->text, F28);
    return c;
}
static void view_fill(void)                                       /* the loaded file, or why it didn't load */
{
    files_status_t f; files_status(&f); s_shownview = f.view;
    const int W = ui_w(), H = ui_h() - 84;
    if (f.view == VIEW_TEXT) {
        set(s_mmsg, f.view_readonly ? "Read only" : "");
        s_ta = lv_textarea_create(s_modal);
        lv_obj_set_pos(s_ta, 20, 104); lv_obj_set_size(s_ta, W, H);
        ui_skin(s_ta); lv_obj_set_style_text_font(s_ta, F20, 0); lv_obj_set_style_pad_all(s_ta, 20, 0); lv_obj_set_style_text_line_space(s_ta, 6, 0);
        lv_textarea_set_text(s_ta, s_keep ? s_keep : files_text());
        lv_textarea_set_cursor_pos(s_ta, 0); lv_obj_scroll_to_y(s_ta, 0, LV_ANIM_OFF);
        if (f.view_readonly) lv_obj_remove_flag(s_ta, LV_OBJ_FLAG_CLICKABLE);
        else {
            lv_textarea_set_max_length(s_ta, FILES_TEXT - 1);
            if (s_keep && strcmp(s_keep, files_text())) lv_obj_remove_flag(s_savebtn, LV_OBJ_FLAG_HIDDEN);
            lv_obj_add_event_cb(s_ta, text_changed_cb, LV_EVENT_VALUE_CHANGED, NULL);
            ui_keyboard_for(s_modal, s_ta, view_kb);
            if (s_keep && s_keepkb) ui_keyboard_open(s_ta);
            s_keepkb = false;
        }
    } else if (f.view == VIEW_IMAGE) {
        memset(&s_img, 0, sizeof(s_img));
        s_img.header.magic = LV_IMAGE_HEADER_MAGIC; s_img.header.cf = LV_COLOR_FORMAT_RGB565;
        s_img.header.w = (uint32_t)W; s_img.header.h = (uint32_t)H; s_img.header.stride = (uint32_t)W * 2;
        s_img.data_size = (uint32_t)(W * H * 2); s_img.data = (const uint8_t *)files_image();
        lv_obj_t *i = lv_image_create(s_modal); lv_image_set_src(i, &s_img); lv_obj_set_pos(i, 20, 104); set(s_mmsg, "");
    } else set(s_mmsg, f.view == VIEW_FAILED ? "Couldn't open this file" : "Opening...");
}
static void modal_draw(void)
{
    ui_keyboard_gone(); s_ta = s_mmsg = s_savebtn = NULL;
    if (s_modal) { lv_obj_delete_async(s_modal); lv_obj_add_flag(s_modal, LV_OBJ_FLAG_HIDDEN); s_modal = NULL; }
    if (s_mkind == M_NONE) { if (s_bar) bar_draw(); return; }
    s_modal = ui_plain(s_root, -20, -20, ui_w() + 40, ui_h() + 40);
    lv_obj_add_flag(s_modal, LV_OBJ_FLAG_CLICKABLE);              /* blocks the list behind it */
    lv_obj_set_style_bg_color(s_modal, lv_color_hex(TH->bg), 0); lv_obj_set_style_bg_opa(s_modal, LV_OPA_COVER, 0);
    char b[120];
    if (s_mkind == M_NEW) {
        lv_obj_t *c = dialog("Create", 250); const int w = lv_obj_get_style_width(c, 0);
        ui_button(c, LV_SYMBOL_DIRECTORY "  Folder", 24, 78, (w - 60) / 2, 72, TH->accent, 0xFFFFFF, pick_new_cb, (void *)NAME_FOLDER);
        ui_button(c, LV_SYMBOL_FILE "  Text file", 36 + (w - 60) / 2, 78, (w - 60) / 2, 72, TH->accent, 0xFFFFFF, pick_new_cb, (void *)NAME_TEXT);
        ui_button(c, "Cancel", 24, 166, w - 48, 60, 0x48484A, 0xFFFFFF, close_cb, NULL);
    } else if (s_mkind == M_NAME) {
        lv_obj_t *c = dialog(s_nkind == NAME_FOLDER ? "New folder" : s_nkind == NAME_TEXT ? "New text file" : "Rename", 260); const int w = lv_obj_get_style_width(c, 0);
        s_ta = lv_textarea_create(c); lv_textarea_set_one_line(s_ta, true); lv_textarea_set_max_length(s_ta, 200);
        ui_skin(s_ta); lv_obj_set_style_bg_color(s_ta, lv_color_hex(TH->bg), 0); lv_obj_set_style_text_font(s_ta, F20, 0); lv_obj_set_style_pad_all(s_ta, 16, 0);
        lv_obj_set_pos(s_ta, 24, 70); lv_obj_set_width(s_ta, w - 48);
        lv_textarea_set_placeholder_text(s_ta, "Name");
        lv_textarea_set_text(s_ta, s_keep ? s_keep : s_nkind == NAME_RENAME ? s_target : "");
        if (!s_keep && s_nkind == NAME_RENAME && *ext(s_target)) {     /* cursor before ".txt"; counted in characters */
            int k = 0; for (const char *p = s_target; p < ext(s_target) - 1; p++) k += (*p & 0xC0) != 0x80;
            const files_entry_t *e = NULL; files_status_t f; files_status(&f);
            for (int i = 0; i < f.count && !e; i++) if (!strcmp(files_entry(i)->name, s_target)) e = files_entry(i);
            if (e && !e->dir) lv_textarea_set_cursor_pos(s_ta, k);
        }
        s_mmsg = ui_line(c, "", 24, 140, w - 48, ORANGE, F14);
        ui_button(c, "Cancel", 24, 172, (w - 60) / 2, 64, 0x48484A, 0xFFFFFF, close_cb, NULL);
        ui_button(c, s_nkind == NAME_RENAME ? "Rename" : "Create", 36 + (w - 60) / 2, 172, (w - 60) / 2, 64, TH->accent, 0xFFFFFF, name_ok_cb, NULL);
        ui_keyboard_for(s_modal, s_ta, NULL); ui_keyboard_open(s_ta);
    } else if (s_mkind == M_DELETE) {
        int n; const char **v = picked(&n); bool dir = false; files_status_t f; files_status(&f);
        for (int i = 0; i < f.count; i++) if (s_sel[i] && files_entry(i)->dir) dir = true;
        if (n == 1) snprintf(b, sizeof(b), "Delete %.60s?", v[0]); else snprintf(b, sizeof(b), "Delete %d items?", n);
        free(v);
        lv_obj_t *c = dialog(b, 230); const int w = lv_obj_get_style_width(c, 0);
        ui_line(c, dir ? "Folders are deleted with everything inside them." : "This can't be undone.", 24, 72, w - 48, TH->muted, F20);
        if (dir) ui_line(c, "This can't be undone.", 24, 102, w - 48, TH->muted, F20);
        ui_button(c, "Cancel", 24, 142, (w - 60) / 2, 64, 0x48484A, 0xFFFFFF, close_cb, NULL);
        ui_button(c, "Delete", 36 + (w - 60) / 2, 142, (w - 60) / 2, 64, RED, 0xFFFFFF, del_ok_cb, NULL);
    } else {
        ui_button(s_modal, LV_SYMBOL_LEFT "  Files", 20, 26, 168, 60, TH->surface, TH->text, close_cb, NULL);
        ui_line(s_modal, s_target, 208, 32, ui_w() - 340, TH->text, F20);
        s_mmsg = ui_line(s_modal, "", 208, 62, ui_w() - 340, TH->muted, F14);
        s_savebtn = ui_button(s_modal, "Save", ui_w() + 20 - 120, 26, 120, 60, TH->accent, 0xFFFFFF, text_save_cb, NULL);
        lv_obj_add_flag(s_savebtn, LV_OBJ_FLAG_HIDDEN);
        if (is_image(s_target) || is_text(s_target)) view_fill();
        else {
            s_shownview = -1; set(s_mmsg, "There's no preview for this kind of file");
            lv_obj_center(ui_text(s_modal, LV_SYMBOL_FILE, TH->muted, &lv_font_montserrat_48));
        }
    }
}

/* ---- screen -------------------------------------------------------------- */
static void up_cb(lv_event_t *e)     { (void)e; go(".."); }
static void new_cb(lv_event_t *e)    { (void)e; files_status_t f; files_status(&f); if (f.state == FILES_READY) { s_mkind = M_NEW; modal_draw(); } }
static void select_cb(lv_event_t *e) { (void)e; select_mode(!s_selmode); }
static void reload_cb(lv_event_t *e) { (void)e; s_wantscroll = lv_obj_get_scroll_y(s_list); files_open(""); }

static void keep(void)
{
    s_wantscroll = lv_obj_get_scroll_y(s_list);
    free(s_keep); s_keep = s_ta ? strdup(lv_textarea_get_text(s_ta)) : NULL;
    s_keepkb = s_ta && ui_keyboard_up();
}
static void build(void)
{
    lv_obj_t *c = s_root = ui_begin();
    ui_on_rotate(build, keep);
    const int W = ui_w(); const bool pt = ui_portrait();
    ui_back_home(c);
    if (!pt) lv_obj_set_pos(ui_text(c, "Files", TH->text, F28), 196, 20);
    ui_button(c, LV_SYMBOL_REFRESH, W - 64, 6, 64, 60, TH->surface, TH->text, reload_cb, NULL);
    s_selbtn = ui_button(c, s_selmode ? "Done" : "Select", W - 196, 6, 120, 60, TH->surface, TH->text, select_cb, NULL);
    ui_button(c, LV_SYMBOL_PLUS "  New", W - 348, 6, 140, 60, TH->accent, 0xFFFFFF, new_cb, NULL);

    s_up = ui_button(c, LV_SYMBOL_UP, 0, 78, 64, 56, TH->surface, TH->text, up_cb, NULL);
    lv_obj_set_ext_click_area(s_up, 6);
    s_pathl = ui_line(c, "", 80, 82, W - 88, TH->text, F20);
    s_info  = ui_line(c, "", 80, 112, W - 88, TH->muted, F14);

    s_list = ui_plain(c, 0, 146, W, ui_h() - 146);
    lv_obj_add_flag(s_list, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE); lv_obj_set_scroll_dir(s_list, LV_DIR_VER);
    lv_obj_add_event_cb(s_list, scroll_cb, LV_EVENT_SCROLL, NULL);
    s_nrows = (ui_h() - 146) / ROW_H + 2; if (s_nrows > ROWS) s_nrows = ROWS;
    for (int k = 0; k < s_nrows; k++) {
        lv_obj_t *r = s_rowo[k] = ui_plain(s_list, 0, 0, W - 10, ROW_H - 4); s_rowi[k] = -1;
        lv_obj_add_flag(r, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_HIDDEN);
        lv_obj_set_style_radius(r, 12, 0); lv_obj_set_style_bg_color(r, lv_color_hex(TH->surface), 0);
        lv_obj_set_style_bg_opa(r, LV_OPA_COVER, LV_STATE_PRESSED);
        lv_obj_set_pos(ui_text(r, "", TH->muted, F28), 14, 16);
        ui_line(r, "", 68, 9, W - 150, TH->text, F20); ui_line(r, "", 68, 38, W - 150, TH->muted, F14);
        lv_obj_set_pos(ui_text(r, "", TH->muted, F20), W - 50, 21);
        lv_obj_add_event_cb(r, row_cb, LV_EVENT_SHORT_CLICKED, (void *)(intptr_t)k);
        lv_obj_add_event_cb(r, row_cb, LV_EVENT_LONG_PRESSED, (void *)(intptr_t)k);
    }
    ui_plain(s_list, 0, 0, 1, 1);                                 /* spacer: the list's full height */
    s_empty = ui_text(c, "", TH->muted, F20); lv_obj_set_pos(s_empty, 80, 170); lv_obj_set_width(s_empty, W - 100);
    s_bar = ui_plain(c, 0, ui_h() - BAR_H + 4, W, BAR_H);
    s_modal = NULL; s_ver = -1; s_shownview = -1;
    /* A picture is redrawn at the new size; everything else is redrawn from what was kept. */
    if (s_mkind == M_VIEW && is_image(s_target)) files_view_image(s_target, W, ui_h() - 84);
    bar_draw();
    bool sel = s_selmode; ui_files_tick(); s_selmode = sel;
    modal_draw();
}
void show_files(void)
{
    files_status_t f; files_status(&f);
    s_mkind = M_NONE; s_selmode = false; select_clear(); free(s_keep); s_keep = NULL;
    files_view_close(); s_res = f.result; s_msgat = 0; s_wantscroll = 0;
    files_open("");                                               /* same folder as last time, freshly read */
    build();
}
void ui_files_leave(void) { s_list = s_bar = s_modal = s_ta = s_mmsg = s_savebtn = s_prog = s_progl = NULL; }

void ui_files_tick(void)
{
    if (!s_list) return;
    files_status_t f; files_status(&f); char b[160], t[24], u[24];
    if (f.version != s_ver) {                                     /* a new listing */
        bool turned = s_ver == -1; s_ver = f.version;
        if (!turned) { bool was = s_selmode && s_mkind == M_NONE; if (was) select_mode(false); }
        set(s_pathl, f.root ? "microSD card" : f.dir + 1);
        if (f.root) { s_depth = 0; lv_obj_add_flag(s_up, LV_OBJ_FLAG_HIDDEN); } else lv_obj_remove_flag(s_up, LV_OBJ_FLAG_HIDDEN);
        set(s_empty, f.state == FILES_NO_CARD ? "Can't read the microSD card. Check that it's pushed in and formatted as FAT32, then tap the refresh button."
                   : f.state == FILES_READY && !f.count ? "This folder is empty." : "");
        lv_obj_set_y(lv_obj_get_child(s_list, -1), f.count ? f.count * ROW_H - 1 : 0);
        lv_obj_update_layout(s_list); lv_obj_scroll_to_y(s_list, s_wantscroll, LV_ANIM_OFF);
        rows(true);
    }
    if (f.result != s_res) {
        s_res = f.result;
        if (f.message[0]) toast(f.message, f.result_ok);
    }
    if (!s_msgat || lv_tick_elaps(s_msgat) > (f.result_ok ? 4000u : 9000u)) {
        s_msgat = 0;
        if (f.state == FILES_READY) {
            int n = snprintf(b, sizeof(b), f.truncated ? "First %d items" : f.count == 1 ? "%d item" : "%d items", f.count);
            if (f.total) { fmt_size(f.free, t, sizeof(t)); fmt_size(f.total, u, sizeof(u)); snprintf(b + n, sizeof(b) - (size_t)n, "   %s free of %s", t, u); }
        } else snprintf(b, sizeof(b), "%s", f.state == FILES_LOADING ? "Reading the card..." : "");
        set(s_info, b); lv_obj_set_style_text_color(s_info, lv_color_hex(TH->muted), 0);
    }
    int key = f.busy && s_mkind != M_VIEW ? 1 : s_selmode ? 2 : f.clip ? 3 : 0;
    if (key != s_barkey) bar_draw();
    if (s_prog) {
        snprintf(b, sizeof(b), "%s   %d%%   %s", f.doing, f.percent, f.item); set(s_progl, b);
        if (lv_bar_get_value(s_prog) != f.percent) lv_bar_set_value(s_prog, f.percent, LV_ANIM_OFF);
    }
    if (s_mkind == M_VIEW && s_shownview == VIEW_LOADING && f.view != VIEW_LOADING) view_fill();
}
