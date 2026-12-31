/*
 * Anastasia UI — pure LVGL, no hardware dependencies.
 *
 * This header exposes the UI entry point so it can be driven by BOTH the Tab5
 * firmware (anastasia_main.c) and the desktop LVGL simulator (sim/sim_main.c).
 * Everything in anastasia_ui.c uses only lvgl.h + libc, so it builds anywhere.
 */
#ifndef ANASTASIA_UI_H
#define ANASTASIA_UI_H

#ifdef __cplusplus
extern "C" {
#endif

/* Build the whole UI on the active LVGL screen. Call once, with the LVGL
 * display already created (and, on hardware, the display lock held). */
void anastasia_build_ui(void);

/* Preview/test helper: jump straight to a screen (0=home, 1=clock, 2=settings).
 * Used by the desktop simulator; harmless on device. */
void anastasia_sim_goto(int which);

#ifdef __cplusplus
}
#endif

#endif /* ANASTASIA_UI_H */
