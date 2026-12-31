# Anastasia — Tab5 Launcher OS (Phase 0)

A polished, extensible launcher OS for the **M5Stack Tab5 (ESP32-P4)**. This repo is **Phase 0**: the shell spine plus a Clock app and a Settings screen, built on **M5GFX + LVGL** (Arduino/PlatformIO), installable from a browser web-flasher and safe to update thanks to dual-slot OTA with rollback.

Placeholder project name. MIT licensed.

## What Phase 0 does

- **Shell** — a status bar (with a live clock) and a home launcher with app tiles.
- **Clock app** — digital time, date, and an **analog** face; switch between them in Settings.
- **Settings** — theme picker, analog/digital clock toggle, and timezone.
- **Themes** — Cobalt Blue (default), Teal, Magenta. Dark-first.
- **Safe updates** — dual-slot OTA; the firmware marks itself valid on a good boot, and a bad image rolls back automatically.

## How it's built

- **Target:** ESP32-P4 (M5Stack Tab5).
- **Foundation:** **M5GFX** for display, touch, and board power (its `lcd.init()` keeps the charger on, and `lcd.getTouch()` drives the GT911 correctly). M5GFX owns rotation, so **LVGL** runs purely in 1280×720 landscape with no coordinate transform — this is the proven-smooth touch path from a working Tab5 project.
- **UI:** `src/anastasia_ui.c` is pure LVGL and is shared byte-for-byte with the desktop simulator in `sim/` (no-flash UI preview).
- **Flash layout:** `partitions.csv` — two 4 MB app slots + otadata on the 16 MB flash.
- **CI:** GitHub Actions builds with PlatformIO, merges a single image, and publishes a web-flasher to GitHub Pages (`docs/` → Pages).

## Layout

- `src/main.cpp` — hardware bring-up (M5GFX + LVGL glue) only.
- `src/anastasia_ui.{c,h}` — the whole UI, pure LVGL.
- `include/lv_conf.h` — LVGL config, shared by firmware and simulator.
- `sim/` — desktop LVGL simulator; `bash sim/build.sh` renders each screen to PNG.
- `platformio.ini` — ESP32-P4 / Arduino / M5GFX + LVGL build.

## Install

1. In this repo: **Settings → Pages → Source: GitHub Actions** (one-time).
2. Push to `main` (or run the workflow). When it goes green, open the Pages URL.
3. Plug in the Tab5 over USB-C in Chrome/Edge and click **Flash Anastasia**.

## Roadmap

Phase 0 (this) → Phase 1 core apps + live theming + OTA → Phase 2 app framework + MicroPython runtime → Phase 3 ecosystem (wardriver console, Claude client, games as apps). See the project scope doc for the full plan.
