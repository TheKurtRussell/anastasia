/*
 * Anastasia UI — pure LVGL, no hardware dependencies.
 *
 * This header exposes the UI entry point so it can be driven by BOTH the Tab5
 * firmware (main.cpp) and the desktop LVGL simulator (sim/sim_main.c).
 * Everything in anastasia_ui.c uses only lvgl.h + libc, so it builds anywhere.
 *
 * The firmware provides real time (RX8130CE RTC) and persistent storage (NVS)
 * through the host hooks below; the simulator provides stubs.
 */
#ifndef ANASTASIA_UI_H
#define ANASTASIA_UI_H

#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Live device metrics for the dashboard app (firmware fills from M5.Power/ESP;
 * simulator stubs with sample values). */
typedef struct {
    int         batt_pct;      /* 0..100, or -1 if unknown */
    float       batt_volt;     /* volts                    */
    float       batt_curr_ma;  /* milliamps (+ = charging) */
    bool        charging;
    float       temp_c;        /* chip temperature         */
    uint32_t    heap_free, heap_total;    /* internal RAM, bytes */
    uint32_t    psram_free, psram_total;  /* PSRAM, bytes        */
    uint32_t    flash_size;    /* bytes                    */
    const char *chip;          /* e.g. "ESP32-P4"          */
    int         cpu_mhz;
    int         cores;
    uint32_t    uptime_s;
} anastasia_sysinfo_t;

void anastasia_host_sysinfo(anastasia_sysinfo_t *out);

/* Large buffer (PSRAM on the device); release with free(). NULL if none. */
void *anastasia_host_alloc(size_t bytes);

/* Wall-clock date/time passed between the UI and the host. */
typedef struct {
    int year;     /* e.g. 2026            */
    int month;    /* 1..12                */
    int day;      /* 1..31                */
    int weekday;  /* 0=Sunday .. 6=Saturday */
    int hour;     /* 0..23                */
    int minute;   /* 0..59                */
    int second;   /* 0..59                */
} anastasia_datetime_t;

/* --- Host hooks: implemented by the firmware, stubbed by the simulator. --- */

/* Fill *out with the current time. Return true if it's real (RTC); false means
 * no real clock is available and the UI should fall back to a demo time. */
bool anastasia_host_now(anastasia_datetime_t *out);

/* Persist the wall-clock time the user set (writes the RTC on hardware). */
void anastasia_host_set_time(const anastasia_datetime_t *t);

/* Load persisted settings; leave a value untouched if nothing is stored. */
void anastasia_host_load_settings(int *theme_idx, int *analog, int *tz_offset);

/* Persist settings. */
void anastasia_host_save_settings(int theme_idx, int analog, int tz_offset);

/* --- Wi-Fi / NTP (firmware: C6 over SDIO; simulator: stubs) --------------- */

/* Save Wi-Fi credentials (NVS). */
void anastasia_host_wifi_save(const char *ssid, const char *pass);

/* Copy the saved SSID into buf (empty string if none). */
void anastasia_host_wifi_get_ssid(char *buf, int buflen);

/* Start a background connect + SNTP sync that writes the RTC. Non-blocking. */
void anastasia_host_wifi_connect(void);

/* 0=idle 1=connecting 2=connected 3=synced 4=failed. */
int anastasia_host_wifi_status(void);

/* Short diagnostic line (MAC / scan count / IP / failure reason). */
void anastasia_host_wifi_detail(char *buf, int buflen);

/* Scan for networks (background). State: 0 idle, 1 scanning, 2 done. */
void anastasia_host_wifi_scan(void);
int  anastasia_host_wifi_scan_state(void);
int  anastasia_host_wifi_scan_count(void);
void anastasia_host_wifi_scan_get(int index, char *buf, int buflen);

/* --- Control Center: brightness + radio/flag toggles ---------------------- */
void anastasia_host_set_brightness(int b);     /* 20..255, applied + persisted */
int  anastasia_host_get_brightness(void);
bool anastasia_host_wifi_is_on(void);
void anastasia_host_wifi_set_on(bool on);      /* on: connect + stay; off: radio off */
bool anastasia_host_airplane_get(void);
void anastasia_host_airplane_set(bool on);     /* on: all radios off */
bool anastasia_host_rotlock_get(void);
void anastasia_host_rotlock_set(bool on);

/* --- Orientation ---------------------------------------------------------- *
 * Rotation r: the side of the device that is the bottom of the picture.
 * 3 = landscape, dock edge down (the default); 1 = landscape, other way up;
 * 0 = portrait, USB-C edge down; 2 = portrait, other way up. */
bool anastasia_host_display_rotate(int r);      /* resize LVGL's display + turn the output; false if it can't */
/* Which r matches how the device is held right now, or -1 if it can't tell
 * (lying flat, on a diagonal, or no sensor). */
int  anastasia_host_tilt(void);
int  anastasia_host_rotation_load(void);        /* the orientation saved with Rotate Lock */
void anastasia_host_rotation_save(int r);

/* True if the last run ended in a crash, with the details as text. */
bool anastasia_host_crash_report(char *out, int len);

/* --- Camera --------------------------------------------------------------- */
enum { CAMERA_OFF, CAMERA_STARTING, CAMERA_LIVE, CAMERA_FAILED };
void anastasia_host_camera_open(void);          /* in the background; the camera runs only between these two */
void anastasia_host_camera_close(void);
int  anastasia_host_camera_state(void);
void anastasia_host_camera_turn(int r);         /* how the device is held, as in display_rotate */
/* Newest preview frame, the size of the whole screen, RGB565. NULL if none yet.
 * It stays valid until the next call. seq changes with every new frame. */
void anastasia_host_camera_why(char *out, int len);      /* after CAMERA_FAILED: which step, and the library's words */
const uint16_t *anastasia_host_camera_frame(uint32_t *seq);
/* Recording ends up in the camera roll. It stops by itself when the camera closes, an alarm rings or the card is full. */
enum { VIDEO_IDLE, VIDEO_STARTING, VIDEO_ON, VIDEO_SAVING };
void anastasia_host_video_start(void);
void anastasia_host_video_stop(void);
int  anastasia_host_video_state(int *secs);
const char *anastasia_host_video_error(void);   /* why the last one failed or ended early; NULL if fine */
void anastasia_host_camera_shoot(void);         /* ends up in the camera roll (photos.h) */

/* --- Sound ----------------------------------------------------------------- */
/* 24 kHz mono; pcm must stay valid. An alarm also uses the speaker when headphones are plugged in. */
void anastasia_host_sound_play(const int16_t *pcm, size_t samples, bool loop, bool alarm);
void anastasia_host_sound_stop(void);
bool anastasia_host_sound_get(void);               /* master on/off */
void anastasia_host_sound_set(bool on);
int  anastasia_host_volume_get(void);              /* 0..100 */
void anastasia_host_volume_set(int pct, bool save);
int  anastasia_host_alarm_tone_get(void);
void anastasia_host_alarm_tone_set(int tone);

/* --- Saved files (notes, events). Survive power-off and reflashing. -------- */
void *anastasia_host_store_read(const char *name, size_t *len);      /* free() it; NULL if none */
bool  anastasia_host_store_write(const char *name, const void *data, size_t len);

/* --- UI entry points ----------------------------------------------------- */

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
