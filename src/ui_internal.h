/* Shared between the UI source files. */
#ifndef UI_INTERNAL_H
#define UI_INTERNAL_H
#include "lvgl.h"
#include "anastasia_ui.h"

typedef struct {
    const char *name;
    uint32_t bg, surface, text, muted, accent;
} theme_t;

/* anastasia_ui.c */
const theme_t *ui_theme(void);
lv_obj_t *ui_begin(void);                       /* clear the screen; returns the content area, ui_w() x ui_h() */
int       ui_w(void);                           /* 1240 landscape, 680 portrait */
int       ui_h(void);                           /* 636 landscape, 1196 portrait */
bool      ui_portrait(void);
/* How to rebuild the current screen after the device is turned. save (optional)
 * runs first, while the old widgets still exist, to keep unsaved state. Set it
 * after ui_begin(), which clears it. */
void      ui_on_rotate(void (*rebuild)(void), void (*save)(void));
lv_obj_t *ui_back_home(lv_obj_t *parent);
lv_obj_t *ui_card(lv_obj_t *parent);
lv_obj_t *ui_text(lv_obj_t *parent, const char *s, uint32_t color, const lv_font_t *font);
lv_obj_t *ui_volume_slider(lv_obj_t *parent);
void      ui_dark_keyboard(lv_obj_t *kb);
void      ui_now(anastasia_datetime_t *dt);
void      ui_close_control_center(void);

/* ui_organizer.c */
void show_calendar(void);
void show_notes(void);
void show_reminders(void);
void ui_org_init(void);
void ui_org_leave(void);                        /* called before any screen is torn down */
bool ui_alarm_ringing(void);
void ui_org_rotated(void);                      /* redo the alarm popup for the new shape */
void ui_org_tick(const anastasia_datetime_t *now);
void ui_sound_preview(int which);               /* alarm tone, or CHIME_COUNT for the volume blip */

/* ui_music.c */
void show_music(void);
void ui_music_leave(void);
void ui_music_tick(void);                       /* four times a second */
void ui_music_cc(lv_obj_t *panel);              /* adds the small player while a song is loaded */
void ui_music_cc_closed(void);
#endif
