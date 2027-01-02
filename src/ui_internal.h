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
lv_obj_t *ui_begin(void);                       /* clear the screen; returns the 1240x636 content area */
lv_obj_t *ui_back_home(lv_obj_t *parent);
lv_obj_t *ui_card(lv_obj_t *parent);
lv_obj_t *ui_text(lv_obj_t *parent, const char *s, uint32_t color, const lv_font_t *font);
void      ui_dark_keyboard(lv_obj_t *kb);
void      ui_now(anastasia_datetime_t *dt);
void      ui_close_control_center(void);

/* ui_organizer.c */
void show_calendar(void);
void show_notes(void);
void show_reminders(void);
void ui_org_init(void);
void ui_org_leave(void);                        /* called before any screen is torn down */
void ui_org_tick(const anastasia_datetime_t *now);
void ui_sound_preview(int which);               /* alarm tone, or CHIME_COUNT for the volume blip */
#endif
