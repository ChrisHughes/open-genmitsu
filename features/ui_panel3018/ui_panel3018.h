/*
  ui_panel3018.h — concrete offline-panel UI for the Genmitsu 3018-PROVer V2 /
  3020-PRO MAX V2 / 3020-PRO Ultra family (spec 19; owner note 5, 2026-12-12).

  This folder is the board-specific UI: keymap + mode state machine + screens +
  layout + board state. It shares ONLY features/ui/ui_types.h (+ the thin ui.h
  runtime) with the core — no generic engine is imposed on it. A future board
  with a different button layout / screen size / touch would be a sibling folder
  sharing the same types, never forced to populate a generic framework.

  Compile gates for DIY / optional features (owner answers 2 + 5, 2026-12-12):
  OFF by default, and #if-gated at the point the code lives so the shipped
  binary carries NO dead conditional or routine when a gate is off.

  Part of open-genmitsu. GPLv3.
*/
#ifndef UI_PANEL3018_H
#define UI_PANEL3018_H

#include "ui.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ---- compile gates (DIY / optional; default OFF) ---- */

/* ATC tool-changer: a DIY mod. When on, adds a "Tools" menu item + a tool-
   change page. The change moves are encapsulated G-code (features/atc), so
   others can invent different ATC schemes without touching this UI. */
#ifndef UI_ENABLE_ATC
#define UI_ENABLE_ATC 0
#endif

/* Spindle direction (reverse / M4): a DIY mod on this machine. When on, the
   DRO gains a direction (CW/CCW) option under the spindle toggle; when off it
   is a plain CW on/off. */
#ifndef UI_ENABLE_SPINDLE_REVERSE
#define UI_ENABLE_SPINDLE_REVERSE 0
#endif

/* ---- panel layout (this board family: 128x160 ST7735S + 9-key ladder) ---- */
#define UI_PANEL_SCREEN_W     128
#define UI_PANEL_SCREEN_H     160
#define UI_PANEL_STATUSBAR_H  16

/* Jog step-size ladder size (STEP cycles through this many sizes; the ladder
   values live in ui_panel3018.c). */
#define UI_PANEL_STEP_COUNT   3

/* Maximum number of SD files the browser displays. The firmware glue should
   size its buffer to match this cap. */
#define UI_PANEL_SD_MAX       8

/* Boot-splash length in ui_tick() beats: STATUS (the boot screen) auto-
   advances to MENU after this many ticks (~1 s at a 50 ms tick cadence). A
   key press skips the splash sooner. One-shot: re-entering STATUS (MENU
   "Back") does not re-arm the auto-advance. */
#define UI_PANEL3018_SPLASH_TICKS  20u

/* Firmware version string shown on the boot splash (owner 2026-12-12 QoL:
   "which open-genmitsu build is running?"). Single source of truth for the
   on-panel version; the #ifndef guard makes it overridable at build time
   (-DFW_VERSION=\"...\") so a release/CI build can inject it without editing
   this header. If a serial-banner version is ever added, keep it in step. */
#ifndef FW_VERSION
#define FW_VERSION "v0.1.0"
#endif

/* Bind the panel UI to an already ui_init()'d context: resets board state and
   attaches the board ops. Call once after ui_init. */
void ui_panel3018_bind(ui_t *ui);

/* Reset board-only state (cursors / step / zero / spindle / settings). */
void ui_panel3018_reset(void);

/* Inject the current SD file list for the browser screen. Names are copied into
   internal static buffers (up to UI_PANEL_SD_MAX entries, each truncated to 11
   characters + NUL). `count` is clamped to UI_PANEL_SD_MAX. Resets the browser
   cursor to 0 and marks the UI dirty. Call from the glue whenever the file list
   changes (e.g. after a mount or directory scan). */
void ui_panel3018_set_files(ui_t *ui, const char *const *names, uint8_t count);

#ifdef __cplusplus
}
#endif

#endif /* UI_PANEL3018_H */