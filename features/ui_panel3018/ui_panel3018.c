/*
  ui_panel3018.c — concrete offline-panel UI for the Genmitsu 3018-PROVer V2 /
  3020-PRO MAX V2 / 3020-PRO Ultra family (spec 19; owner notes 2/4/6 + answers,
  2026-12-12).

  Board-specific: keymap + mode state machine + screens + layout + board state.
  Shares only features/ui/ with the core. Written concretely for this panel's
  9-key ladder + 128x160 ST7735S — no generic widget/layout engine, so nothing
  is compiled in that this board does not use (owner size constraint).

  Keymap (owner answer 1 + 7): axis keys ALWAYS jog; SELECT advances the
  on-screen selection; BACK/ENTER activates / confirms the highlighted item;
  STEP cycles the jog step size (DRO). Behaviors are chosen from an on-screen
  menu, never by repurposing a key's labeled function.

  Part of open-genmitsu. GPLv3.
*/
#include "ui_panel3018.h"
#include <stdio.h>    /* snprintf — DRO / status number formatting */
#include <string.h>   /* memset */

/* ---- jog step-size ladder (owner note 2: STEP cycles 0.1 / 1 / 10 mm) ---- */
static const float k_steps_mm[UI_PANEL_STEP_COUNT] = { 0.1f, 1.0f, 10.0f };

/* ---- board state (this panel's cursors / step / zero / spindle / settings).
   File-scope static: there is exactly one offline panel, so a single instance
   is the lean choice (no allocation, no indirection). Reset by bind/reset. ---- */
typedef struct {
  uint8_t menu_cursor;      /* MENU hub cursor                                */
  uint8_t prepare_cursor;   /* PREPARE list cursor                            */
  uint8_t settings_cursor;  /* SETTINGS: 0..COUNT-1 = field, COUNT = Back     */
  uint8_t dro_cursor;       /* DRO action-menu cursor                         */
  uint8_t step_idx;         /* index into k_steps_mm                          */
  bool    zero_active;      /* a G92 work zero is set (enables Clear)         */
  bool    spindle_on;       /* UI-tracked spindle state                       */
  bool    spindle_cw;       /* spindle direction (reverse gate only)          */
  ui_settings_t settings;   /* the five machine settings                      */
} ui_panel_state_t;

static ui_panel_state_t g_panel;

/* Scratch for GCODE actions. The action seam documents that ui_action_t.gcode
   is only valid during the callback; the HAL adapter consumes it synchronously
   (copies if it must persist). Single-panel firmware => one scratch is fine. */
static char g_gcode[48];

/* ---- keymap (owner answer 1 + 7). Tunable: change here only. ----
   SELECT advances the selection; BACK/ENTER activates; STEP cycles the jog
   step. Axis keys (KEY_X_PLUS .. KEY_Z_MINUS) always jog, never repurposed. */
#define P_KEY_SELECT  KEY_SELECT   /* advance on-screen selection */
#define P_KEY_ENTER   KEY_BACK     /* activate / confirm (BACK/ENTER key) */
#define P_KEY_STEP    KEY_STEP     /* cycle jog step size (DRO) */

/* ---- MENU hub items ---- */
typedef enum {
  P_MENU_JOG = 0, P_MENU_PREPARE, P_MENU_SETTINGS,
#if UI_ENABLE_ATC
  P_MENU_TOOLS,
#endif
  P_MENU_BACK, P_MENU_COUNT
} p_menu_item_t;

static const char *const k_menu_labels[P_MENU_COUNT] = {
  "Jog", "Prepare", "Settings",
#if UI_ENABLE_ATC
  "Tools",
#endif
  "Back",
};

/* ---- DRO (JOG) action-menu items (owner note 2). Clear is offered only once a
   zero is set; Dir appears only with the spindle-reverse gate. ---- */
typedef enum {
  P_DRO_ZERO = 0, P_DRO_CLEAR, P_DRO_SPINDLE,
#if UI_ENABLE_SPINDLE_REVERSE
  P_DRO_DIR,
#endif
  P_DRO_BACK, P_DRO_COUNT
} p_dro_item_t;

static const char *const k_dro_labels[P_DRO_COUNT] = {
  "Zero", "Clear", "Spindle",
#if UI_ENABLE_SPINDLE_REVERSE
  "Dir",
#endif
  "Back",
};

/* ---- PREPARE items (owner note 6 + manual p.31) ---- */
typedef enum {
  P_PREP_SPINDLE = 0, P_PREP_PROBE, P_PREP_HOME, P_PREP_ZERO_XY, P_PREP_ZERO_XYZ,
  P_PREP_START, P_PREP_RESET, P_PREP_BACK, P_PREP_COUNT
} p_prepare_item_t;

static const char *const k_prepare_labels[P_PREP_COUNT] = {
  "Spindle", "Probe", "Home", "Zero>XY", "Zero>XYZ",
  "Start Project", "Reset", "Back",
};

/* ---- SETTINGS fields (owner note 4 + manual p.30). The trailing "Back" entry
   is settings_cursor == UI_SETTING_COUNT. ---- */
typedef struct {
  ui_setting_id_t id;
  const char *label;
  float min, max, step;
} p_setting_desc_t;

static const p_setting_desc_t k_setting_desc[UI_SETTING_COUNT] = {
  { UI_SETTING_JOG_FEED,          "Jog Feed",  100.0f,  5000.0f, 100.0f },
  { UI_SETTING_SPINDLE_RPM,       "Spindle",   0.0f,    10000.0f, 100.0f },
  { UI_SETTING_PROBE_FEED,        "Probe Feed", 10.0f,  500.0f,  10.0f },
  { UI_SETTING_PROBE_TOOL_HEIGHT, "Probe Ht",  0.0f,    100.0f,  1.0f },
  { UI_SETTING_Z_RISE_HEIGHT,     "Z-Rise Ht", 0.0f,    50.0f,   1.0f },
};

static float p_get_setting(ui_setting_id_t id)
{
  switch (id) {
    case UI_SETTING_JOG_FEED:          return g_panel.settings.jog_feed_mm_min;
    case UI_SETTING_SPINDLE_RPM:       return (float)g_panel.settings.spindle_rpm;
    case UI_SETTING_PROBE_FEED:        return g_panel.settings.probe_feed_mm_min;
    case UI_SETTING_PROBE_TOOL_HEIGHT: return g_panel.settings.probe_tool_height_mm;
    case UI_SETTING_Z_RISE_HEIGHT:     return g_panel.settings.z_rise_height_mm;
    default:                           return 0.0f;
  }
}

static void p_set_setting(ui_setting_id_t id, float v)
{
  switch (id) {
    case UI_SETTING_JOG_FEED:          g_panel.settings.jog_feed_mm_min = v; break;
    case UI_SETTING_SPINDLE_RPM:       g_panel.settings.spindle_rpm = (uint16_t)v; break;
    case UI_SETTING_PROBE_FEED:        g_panel.settings.probe_feed_mm_min = v; break;
    case UI_SETTING_PROBE_TOOL_HEIGHT: g_panel.settings.probe_tool_height_mm = v; break;
    case UI_SETTING_Z_RISE_HEIGHT:     g_panel.settings.z_rise_height_mm = v; break;
    default: break;
  }
}

/* ---- shared list renderer (MENU / PREPARE): cursor-highlighted rows ---- */
static void p_draw_list(ui_t *ui, uint8_t cursor, const char *const *labels,
                        uint8_t count, int16_t row_h)
{
  ui_draw_rect(ui, 0, UI_PANEL_STATUSBAR_H, UI_PANEL_SCREEN_W - 1,
               UI_PANEL_SCREEN_H - 1, UI_COLOR_BLACK);
  int16_t y = (int16_t)(UI_PANEL_STATUSBAR_H + 8);
  for (uint8_t i = 0; i < count; i++) {
    if (i == cursor) {
      ui_draw_rect(ui, 3, (uint16_t)(y - 2), UI_PANEL_SCREEN_W - 4,
                   (uint16_t)(y + row_h - 4), UI_COLOR_BLUE);
    }
    ui_draw_text(ui, 8, (int16_t)(y + 2), labels[i]);
    y = (int16_t)(y + row_h);
  }
}

/* ---- persistent status bar (owner note 3: page + SD + alarm, nothing more) ---- */
static const char *p_page_label(ui_mode_t mode)
{
  switch (mode) {
    case UI_MODE_STATUS:   return "Home";
    case UI_MODE_MENU:     return "Menu";
    case UI_MODE_JOG:      return "Jog";
    case UI_MODE_PREPARE:  return "Prepare";
    case UI_MODE_FILE:     return "File";
    case UI_MODE_RUN:      return "Run";
    case UI_MODE_SETTINGS: return "Settings";
    case UI_MODE_TOOLS:    return "Tools";
    case UI_MODE_ALARM:    return "Alarm";
    default:               return "";
  }
}

static void p_draw_statusbar(ui_t *ui)
{
  ui_draw_rect(ui, 0, 0, UI_PANEL_SCREEN_W - 1, UI_PANEL_STATUSBAR_H - 1,
               UI_COLOR_GREY);
  ui_draw_text(ui, 3, 4, p_page_label(ui->mode));
  if (ui->status.alarm) {
    ui_draw_text(ui, 64, 4, "ALRM");
  }
  if (ui->status.sd_inserted) {
    ui_draw_text(ui, 100, 4, "SD");
  }
}

/* ================= STATUS (home): SELECT / ENTER -> MENU ================= */
static void status_on_event(ui_t *ui, const ui_event_t *ev)
{
  if (ev->key == P_KEY_SELECT || ev->key == P_KEY_ENTER) {
    ui->mode           = UI_MODE_MENU;
    g_panel.menu_cursor = P_MENU_JOG;
    ui->dirty          = true;
  }
}

static void status_draw(ui_t *ui)
{
  ui_draw_rect(ui, 0, UI_PANEL_STATUSBAR_H, UI_PANEL_SCREEN_W - 1,
               UI_PANEL_SCREEN_H - 1, UI_COLOR_BLACK);
  ui_draw_text(ui, 6, (int16_t)(UI_PANEL_STATUSBAR_H + 12), "open-genmitsu");
  ui_draw_text(ui, 6, (int16_t)(UI_PANEL_STATUSBAR_H + 32), "SELECT = menu");
}

/* ================= MENU hub: SELECT advances, BACK/ENTER activates ========= */
static void menu_activate(ui_t *ui)
{
  switch (g_panel.menu_cursor) {
    case P_MENU_JOG:
      ui->mode           = UI_MODE_JOG;
      g_panel.dro_cursor = P_DRO_ZERO;
      ui->dirty          = true;
      break;
    case P_MENU_PREPARE:
      ui->mode             = UI_MODE_PREPARE;
      g_panel.prepare_cursor = P_PREP_SPINDLE;
      ui->dirty            = true;
      break;
    case P_MENU_SETTINGS:
      ui->mode             = UI_MODE_SETTINGS;
      g_panel.settings_cursor = 0;
      ui->dirty            = true;
      break;
#if UI_ENABLE_ATC
    case P_MENU_TOOLS:
      ui->mode  = UI_MODE_TOOLS;
      ui->dirty = true;
      break;
#endif
    case P_MENU_BACK:
      ui->mode  = UI_MODE_STATUS;
      ui->dirty = true;
      break;
    default:
      break;
  }
}

static void menu_on_event(ui_t *ui, const ui_event_t *ev)
{
  switch (ev->key) {
    case P_KEY_SELECT:
      g_panel.menu_cursor = (uint8_t)((g_panel.menu_cursor + 1) % P_MENU_COUNT);
      ui->dirty = true;
      break;
    case P_KEY_ENTER:
      menu_activate(ui);
      break;
    default:
      break;
  }
}

static void menu_draw(ui_t *ui)
{
  p_draw_list(ui, g_panel.menu_cursor, k_menu_labels, P_MENU_COUNT, 18);
}

/* ================= JOG / DRO console (owner note 2 + answer 7) =============
   Axis keys always jog. STEP cycles the step size. SELECT advances an on-screen
   action menu [Zero, Clear, Spindle, (Dir), Back]; BACK/ENTER activates it.
   Zero = temporary G92 (home preserved); Clear = G92.1 (back to global coords).
   Each press emits one action through the injected seam (step-jog in P1;
   hold-to-jog is a refinement driven by the HAL's release events). */
static float p_current_step_mm(void)
{
  return k_steps_mm[g_panel.step_idx % UI_PANEL_STEP_COUNT];
}

static void jog_axis(ui_t *ui, ui_axis_t axis, int sign)
{
  ui_action_t a;
  memset(&a, 0, sizeof(a));
  a.kind        = UI_ACTION_JOG;
  a.axis        = axis;
  a.sign        = sign;
  a.dist_mm     = p_current_step_mm();
  a.feed_mm_min = g_panel.settings.jog_feed_mm_min;
  ui_emit_action(ui, &a);
}

static void jog_zero(ui_t *ui, uint8_t axes)
{
  ui_action_t a;
  memset(&a, 0, sizeof(a));
  a.kind      = UI_ACTION_ZERO;
  a.zero_axes = axes;
  ui_emit_action(ui, &a);
  g_panel.zero_active = true;
  ui->dirty = true;
}

static void jog_zero_clear(ui_t *ui)
{
  ui_action_t a;
  memset(&a, 0, sizeof(a));
  a.kind = UI_ACTION_ZERO_CLEAR;
  ui_emit_action(ui, &a);
  g_panel.zero_active = false;
  ui->dirty = true;
}

static void jog_spindle_toggle(ui_t *ui)
{
  g_panel.spindle_on = !g_panel.spindle_on;
  ui_action_t a;
  memset(&a, 0, sizeof(a));
  a.kind        = UI_ACTION_SPINDLE;
  a.spindle_on  = g_panel.spindle_on;
  a.spindle_cw  = g_panel.spindle_cw;   /* reverse gate may set this */
  a.spindle_rpm = g_panel.settings.spindle_rpm;
  ui_emit_action(ui, &a);
  ui->dirty = true;
}

static bool p_dro_available(p_dro_item_t item)
{
  return (item != P_DRO_CLEAR) || g_panel.zero_active;
}

/* Advance the DRO cursor to the next *available* item (skips Clear when no
   zero is set). */
static void p_dro_advance(ui_t *ui)
{
  uint8_t next = g_panel.dro_cursor;
  for (uint8_t i = 0; i < P_DRO_COUNT; i++) {
    next = (uint8_t)((next + 1) % P_DRO_COUNT);
    if (p_dro_available(next)) {
      break;
    }
  }
  g_panel.dro_cursor = next;
  ui->dirty = true;
}

static void jog_activate(ui_t *ui)
{
  if (!p_dro_available((p_dro_item_t)g_panel.dro_cursor)) {
    return;                             /* defensive: never activate a hidden item */
  }
  switch (g_panel.dro_cursor) {
    case P_DRO_ZERO:
      jog_zero(ui, UI_ZERO_ALL);
      break;
    case P_DRO_CLEAR:
      jog_zero_clear(ui);
      g_panel.dro_cursor = P_DRO_ZERO;  /* Clear is gone now; land on Zero */
      break;
    case P_DRO_SPINDLE:
      jog_spindle_toggle(ui);
      break;
#if UI_ENABLE_SPINDLE_REVERSE
    case P_DRO_DIR:
      g_panel.spindle_cw = !g_panel.spindle_cw;
      ui->dirty = true;
      break;
#endif
    case P_DRO_BACK:
      ui->mode  = UI_MODE_MENU;
      ui->dirty = true;
      break;
    default:
      break;
  }
}

static void jog_on_event(ui_t *ui, const ui_event_t *ev)
{
  switch (ev->key) {
    case KEY_X_PLUS:  jog_axis(ui, UI_AXIS_X, +1); break;
    case KEY_X_MINUS: jog_axis(ui, UI_AXIS_X, -1); break;
    case KEY_Y_PLUS:  jog_axis(ui, UI_AXIS_Y, +1); break;
    case KEY_Y_MINUS: jog_axis(ui, UI_AXIS_Y, -1); break;
    case KEY_Z_PLUS:  jog_axis(ui, UI_AXIS_Z, +1); break;
    case KEY_Z_MINUS: jog_axis(ui, UI_AXIS_Z, -1); break;
    case P_KEY_STEP:
      g_panel.step_idx = (uint8_t)((g_panel.step_idx + 1) % UI_PANEL_STEP_COUNT);
      ui->dirty = true;
      break;
    case P_KEY_SELECT:
      p_dro_advance(ui);
      break;
    case P_KEY_ENTER:
      jog_activate(ui);
      break;
    default:
      break;
  }
}

static void jog_draw(ui_t *ui)
{
  ui_draw_rect(ui, 0, UI_PANEL_STATUSBAR_H, UI_PANEL_SCREEN_W - 1,
               UI_PANEL_SCREEN_H - 1, UI_COLOR_BLACK);

  /* Large X/Y/Z delta readout (the DRO) from the work position. Font sizing is
     a render-seam refinement; P1 emits the values as text. */
  char buf[24];
  int16_t y = (int16_t)(UI_PANEL_STATUSBAR_H + 10);
  for (int axis = 0; axis < UI_AXIS_COUNT; axis++) {
    snprintf(buf, sizeof(buf), "%c %+7.2f", (char)('X' + axis),
             (double)ui->status.wpos[axis]);
    ui_draw_text(ui, 6, y, buf);
    y = (int16_t)(y + 16);
  }

  /* Step size + spindle state (compact). */
  snprintf(buf, sizeof(buf), "Step %.1f", (double)p_current_step_mm());
  ui_draw_text(ui, 6, y, buf);
  ui_draw_text(ui, 64, y, g_panel.spindle_on ? "SPN ON" : "SPN --");
  y = (int16_t)(y + 14);

  /* On-screen action menu (SELECT moves the cursor, BACK/ENTER activates).
     Clear only appears once a zero is set. */
  for (uint8_t i = 0; i < P_DRO_COUNT; i++) {
    if (!p_dro_available((p_dro_item_t)i)) {
      continue;
    }
    if (i == g_panel.dro_cursor) {
      ui_draw_rect(ui, 3, (uint16_t)(y - 2), UI_PANEL_SCREEN_W - 4,
                   (uint16_t)(y + 10), UI_COLOR_BLUE);
    }
    ui_draw_text(ui, 8, y, k_dro_labels[i]);
    y = (int16_t)(y + 12);
  }
}

/* ================= PREPARE (owner note 6 + manual p.31) =================
   SELECT advances, BACK/ENTER activates. Spindle / Probe / Home / Zero>XY /
   Zero>XYZ / Start Project / Reset / Back. */
static void prepare_activate(ui_t *ui)
{
  switch (g_panel.prepare_cursor) {
    case P_PREP_SPINDLE:
      jog_spindle_toggle(ui);
      break;
    case P_PREP_PROBE: {
      /* Placeholder Z-probe move. The full automatic-tool-setting routine
         (probe down -> set Z -> rise) is a follow-up; MOTION-SAFETY review
         required before any hardware use. */
      snprintf(g_gcode, sizeof(g_gcode), "G38.2 Z-%.1f F%.0f",
               (double)g_panel.settings.probe_tool_height_mm,
               (double)g_panel.settings.probe_feed_mm_min);
      ui_action_t a;
      memset(&a, 0, sizeof(a));
      a.kind  = UI_ACTION_GCODE;
      a.gcode = g_gcode;
      ui_emit_action(ui, &a);
      break;
    }
    case P_PREP_HOME: {
      snprintf(g_gcode, sizeof(g_gcode), "$H");
      ui_action_t a;
      memset(&a, 0, sizeof(a));
      a.kind  = UI_ACTION_GCODE;
      a.gcode = g_gcode;
      ui_emit_action(ui, &a);
      break;
    }
    case P_PREP_ZERO_XY:
      jog_zero(ui, (uint8_t)(UI_ZERO_AXIS_X | UI_ZERO_AXIS_Y));
      break;
    case P_PREP_ZERO_XYZ:
      jog_zero(ui, UI_ZERO_ALL);
      break;
    case P_PREP_START:
      ui->mode  = UI_MODE_FILE;   /* SD browser (P3 stub) */
      ui->dirty = true;
      break;
    case P_PREP_RESET: {
      ui_action_t a;
      memset(&a, 0, sizeof(a));
      a.kind     = UI_ACTION_REALTIME;
      a.realtime = UI_RT_RESET;
      ui_emit_action(ui, &a);
      break;
    }
    case P_PREP_BACK:
      ui->mode  = UI_MODE_MENU;
      ui->dirty = true;
      break;
    default:
      break;
  }
}

static void prepare_on_event(ui_t *ui, const ui_event_t *ev)
{
  switch (ev->key) {
    case P_KEY_SELECT:
      g_panel.prepare_cursor =
        (uint8_t)((g_panel.prepare_cursor + 1) % P_PREP_COUNT);
      ui->dirty = true;
      break;
    case P_KEY_ENTER:
      prepare_activate(ui);
      break;
    default:
      break;
  }
}

static void prepare_draw(ui_t *ui)
{
  p_draw_list(ui, g_panel.prepare_cursor, k_prepare_labels, P_PREP_COUNT, 15);
}

/* ================= SETTINGS (owner note 4 + manual p.30) =================
   The five stock settings. SELECT advances the highlighted field; X+ / X-
   adjust it (manual: axis keys = "parameter modification"), clamped to range,
   emitting a SETTINGS action; BACK/ENTER on the trailing "Back" entry returns
   to MENU. A dedicated edit/confirm flow is a refinement. */
static void settings_emit(ui_t *ui, const p_setting_desc_t *d, float v)
{
  ui_action_t a;
  memset(&a, 0, sizeof(a));
  a.kind          = UI_ACTION_SETTINGS;
  a.setting_id    = d->id;
  a.setting_value = v;
  ui_emit_action(ui, &a);
}

static void settings_on_event(ui_t *ui, const ui_event_t *ev)
{
  if (ev->key == P_KEY_SELECT) {
    g_panel.settings_cursor =
      (uint8_t)((g_panel.settings_cursor + 1) % (UI_SETTING_COUNT + 1));
    ui->dirty = true;
    return;
  }
  if (ev->key == P_KEY_ENTER) {
    if (g_panel.settings_cursor == UI_SETTING_COUNT) {   /* Back entry */
      ui->mode  = UI_MODE_MENU;
      ui->dirty = true;
    }
    return;
  }
  /* X+ / X- adjust the highlighted field. */
  if (g_panel.settings_cursor < UI_SETTING_COUNT) {
    const p_setting_desc_t *d = &k_setting_desc[g_panel.settings_cursor];
    float v = p_get_setting(d->id);
    if (ev->key == KEY_X_PLUS) {
      v += d->step;
      if (v > d->max) { v = d->max; }
      p_set_setting(d->id, v);
      settings_emit(ui, d, v);
      ui->dirty = true;
    } else if (ev->key == KEY_X_MINUS) {
      v -= d->step;
      if (v < d->min) { v = d->min; }
      p_set_setting(d->id, v);
      settings_emit(ui, d, v);
      ui->dirty = true;
    }
  }
}

static void settings_draw(ui_t *ui)
{
  ui_draw_rect(ui, 0, UI_PANEL_STATUSBAR_H, UI_PANEL_SCREEN_W - 1,
               UI_PANEL_SCREEN_H - 1, UI_COLOR_BLACK);
  const int16_t row_h = 15;
  int16_t y = (int16_t)(UI_PANEL_STATUSBAR_H + 8);
  for (uint8_t i = 0; i < UI_SETTING_COUNT; i++) {
    char buf[32];
    snprintf(buf, sizeof(buf), "%s %.0f", k_setting_desc[i].label,
             (double)p_get_setting(k_setting_desc[i].id));
    if (i == g_panel.settings_cursor) {
      ui_draw_rect(ui, 3, (uint16_t)(y - 2), UI_PANEL_SCREEN_W - 4,
                   (uint16_t)(y + row_h - 4), UI_COLOR_BLUE);
    }
    ui_draw_text(ui, 8, (int16_t)(y + 2), buf);
    y = (int16_t)(y + row_h);
  }
  if (g_panel.settings_cursor == UI_SETTING_COUNT) {   /* Back entry */
    ui_draw_rect(ui, 3, (uint16_t)(y - 2), UI_PANEL_SCREEN_W - 4,
                 (uint16_t)(y + row_h - 4), UI_COLOR_BLUE);
  }
  ui_draw_text(ui, 8, (int16_t)(y + 2), "Back");
}

/* ================= FILE stub (SD browser is P3): any key -> MENU ========== */
static void file_on_event(ui_t *ui, const ui_event_t *ev)
{
  (void)ev;
  ui->mode  = UI_MODE_MENU;
  ui->dirty = true;
}

static void file_draw(ui_t *ui)
{
  ui_draw_rect(ui, 0, UI_PANEL_STATUSBAR_H, UI_PANEL_SCREEN_W - 1,
               UI_PANEL_SCREEN_H - 1, UI_COLOR_BLACK);
  ui_draw_text(ui, 6, (int16_t)(UI_PANEL_STATUSBAR_H + 12), "SD file browser");
  ui_draw_text(ui, 6, (int16_t)(UI_PANEL_STATUSBAR_H + 30), "(P3 - pending)");
}

/* ================= TOOLS stub (ATC, compile-gated) ======================= */
#if UI_ENABLE_ATC
static void tools_on_event(ui_t *ui, const ui_event_t *ev)
{
  (void)ev;
  ui->mode  = UI_MODE_MENU;
  ui->dirty = true;
}

static void tools_draw(ui_t *ui)
{
  ui_draw_rect(ui, 0, UI_PANEL_STATUSBAR_H, UI_PANEL_SCREEN_W - 1,
               UI_PANEL_SCREEN_H - 1, UI_COLOR_BLACK);
  ui_draw_text(ui, 6, (int16_t)(UI_PANEL_STATUSBAR_H + 12), "ATC tools");
  ui_draw_text(ui, 6, (int16_t)(UI_PANEL_STATUSBAR_H + 30), "(features/atc)");
}
#endif

/* ================= dispatch + board ops ================================= */
static void p_on_event(ui_t *ui, const ui_event_t *ev)
{
  switch (ui->mode) {
    case UI_MODE_STATUS:   status_on_event(ui, ev);   break;
    case UI_MODE_MENU:     menu_on_event(ui, ev);     break;
    case UI_MODE_JOG:      jog_on_event(ui, ev);      break;
    case UI_MODE_PREPARE:  prepare_on_event(ui, ev);  break;
    case UI_MODE_SETTINGS: settings_on_event(ui, ev); break;
    case UI_MODE_FILE:     file_on_event(ui, ev);     break;
#if UI_ENABLE_ATC
    case UI_MODE_TOOLS:    tools_on_event(ui, ev);    break;
#endif
    default: break;
  }
}

static void p_draw(ui_t *ui)
{
  switch (ui->mode) {
    case UI_MODE_STATUS:   status_draw(ui);   break;
    case UI_MODE_MENU:     menu_draw(ui);     break;
    case UI_MODE_JOG:      jog_draw(ui);      break;
    case UI_MODE_PREPARE:  prepare_draw(ui);  break;
    case UI_MODE_SETTINGS: settings_draw(ui); break;
    case UI_MODE_FILE:     file_draw(ui);     break;
#if UI_ENABLE_ATC
    case UI_MODE_TOOLS:    tools_draw(ui);    break;
#endif
    default: break;
  }
  p_draw_statusbar(ui);       /* persistent bar every frame (owner note 3) */
}

static const ui_board_ops_t k_panel_ops = {
  .on_event = p_on_event,
  .tick     = NULL,
  .draw     = p_draw,
};

void ui_panel3018_bind(ui_t *ui)
{
  ui_panel3018_reset();
  ui_bind(ui, &k_panel_ops);
}

void ui_panel3018_reset(void)
{
  memset(&g_panel, 0, sizeof(g_panel));
  g_panel.step_idx   = 1;      /* default 1 mm (k_steps_mm[1]) */
  g_panel.spindle_cw = true;   /* default CW */
  g_panel.settings.jog_feed_mm_min     = 1000.0f;
  g_panel.settings.spindle_rpm         = 1000;
  g_panel.settings.probe_feed_mm_min   = 50.0f;
  g_panel.settings.probe_tool_height_mm = 0.0f;
  g_panel.settings.z_rise_height_mm    = 5.0f;
}
