# Anastasia — Tab5 Launcher OS (Phase 0)

A polished, extensible launcher OS for the **M5Stack Tab5 (ESP32-P4)**. This repo is **Phase 0**: the shell spine plus a Clock app and a Settings screen, built on ESP-IDF + LVGL via the official Tab5 BSP, installable from a browser web-flasher and safe to update thanks to dual-slot OTA with rollback.

Placeholder project name. MIT licensed.

## What Phase 0 does

- **Shell** — a status bar (with a live clock) and a home launcher with app tiles.
- **Clock app** — digital time, date, and an **analog** face; switch between them in Settings.
- **Settings** — theme picker, analog/digital clock toggle, and timezone.
- **Themes** — Cobalt Blue (default), Teal, Magenta. Dark-first.
- **Safe updates** — dual-slot OTA; the firmware marks itself valid on a good boot, and a bad image rolls back automatically.

## How it's built

- **Target:** ESP32-P4 (Tab5 ships pre-v3.0 silicon → `CONFIG_ESP32P4_SELECTS_REV_LESS_V3`).
- **Display/touch/LVGL:** the official `espressif/m5stack_tab5` BSP (handles all three panel revisions + tear-free double buffering), pulled via the component manager.
- **Flash layout:** `partitions.csv` — two 4 MB app slots + otadata on the 16 MB flash.
- **CI:** GitHub Actions builds with ESP-IDF, merges the image, and publishes a web-flasher to GitHub Pages (`docs/` → Pages).

## Install

1. In this repo: **Settings → Pages → Source: GitHub Actions** (one-time).
2. Push to `main` (or run the workflow). When it goes green, open the Pages URL.
3. Plug in the Tab5 over USB-C in Chrome/Edge and click **Flash Anastasia**.

## Roadmap

Phase 0 (this) → Phase 1 core apps + live theming + OTA → Phase 2 app framework + MicroPython runtime → Phase 3 ecosystem (wardriver console, Claude client, games as apps). See the project scope doc for the full plan.
