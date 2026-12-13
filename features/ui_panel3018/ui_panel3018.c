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
  uint16_t splash_ticks;    /* boot-splash beats elapsed (STATUS only)        */
  bool    splash_done;      /* splash auto-advance already fired (one-shot)   */
  bool    alarm_seen;       /* status.alarm at the last tick (edge tracker)   */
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

/* ---- MENU hub items ----
   Owner bench 2026-12-12 (round 3): the old "Back" hub item led to a dead-end
   splash page — MENU is the root now, so there is nothing to go back to. The
   sub-screens (JOG/PREPARE/SETTINGS) keep their own Back -> MENU. */
typedef enum {
  P_MENU_JOG = 0, P_MENU_PREPARE, P_MENU_SETTINGS,
#if UI_ENABLE_ATC
  P_MENU_TOOLS,
#endif
  P_MENU_COUNT
} p_menu_item_t;

/* Grid labels: a 2-across cell is 64 px = 10 glyphs at the 5x7 font's 6-px
   advance, so these fit with room to spare. Row-major placement matches the
   enum order. */
static const char *const k_menu_grid_labels[P_MENU_COUNT] = {
  "Jog", "Prep", "Set",
#if UI_ENABLE_ATC
  "Tool",
#endif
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

/* ---- integer-only fixed-point formatting ---------------------------------
   newlib-nano (our --specs=nano.specs) silently DROPS %f output unless
   _printf_float is force-linked (~10 KB flash — rejected by the lean
   budget; bench evidence 2026-12-12: settings values rendered invisible).
   Every numeric UI string goes through these helpers instead: decimal
   digits are built from integer arithmetic only. Never use %f/%e/%g in
   firmware-linked code. */

/* Plain fixed-point: "2000", "12.000", "-12.5". Round-half-away-from-zero;
   dec clamped to 6; absurd magnitudes clamp (display sanity). All division
   is 32-bit — the M3 has hardware SDIV; int64 division would pull in the
   libgcc helpers (~2 KB, measured on the bench build 2026-12-12). */
static void p_fmt_fixed(char *buf, size_t n, float v, uint8_t dec)
{
  if (buf == NULL || n == 0) { return; }
  if (dec > 6) { dec = 6; }
  int32_t scale = 1;
  for (uint8_t i = 0; i < dec; i++) { scale *= 10; }
  float av = (v < 0.0f) ? -v : v;
  float lim = 2000000000.0f / (float)scale;  /* keep s32 inside int32 */
  if (av > lim) { av = lim; }
  int32_t s32 = (int32_t)(av * (float)scale + 0.5f);
  if (s32 < 0) { s32 = 0; }                  /* NaN-safety; av >= 0 else */
  int32_t ip = s32 / scale;
  int32_t fp = s32 % scale;
  int len;
  if (v < 0.0f && s32 != 0) {
    len = snprintf(buf, n, "-%d", (int)ip);
  } else {
    len = snprintf(buf, n, "%d", (int)ip);
  }
  if (len <= 0 || (size_t)len + 1 >= n || dec == 0) { return; }
  buf[len++] = '.';
  int32_t div = scale / 10;
  for (uint8_t d = 0; d < dec; d++) {
    if ((size_t)len + 1 >= n) { break; }
    buf[len++] = (char)('0' + (fp / div) % 10);
    div /= 10;
  }
  buf[len] = '\0';
}

/* Decimals needed to represent `step` (0..2), integer-safe: integer step ->
   0; 0.1 step -> 1; 0.01 -> 2. Displayed precision is DERIVED from the X±
   step so it can never exceed what the keys can actually produce (owner
   2026-12-12: "why display 4 significant figures if I can only increment or
   decrement in steps of 1"). */
static uint8_t p_step_dec(float step)
{
  int32_t s100 = (int32_t)(step * 100.0f + 0.5f); /* step in hundredths */
  if (s100 % 100 == 0) { return 0; }
  if (s100 % 10  == 0) { return 1; }
  return 2;
}

/* DRO axis value: signed, 2 decimals, right-aligned in a 7-char field —
   the old "%+7.2f" layout ("  +0.00" / " -12.50" / "+123.46"). */
static void p_fmt_dro(char *buf, size_t n, float v)
{
  char num[16];
  int neg = (v < 0.0f);
  p_fmt_fixed(num, sizeof(num), neg ? -v : v, 2);
  char out[16];
  size_t k = 0;
  size_t len = strlen(num) + 1;               /* sign + digits */
  while (k + len < 7 && k + 1 < n) { out[k++] = ' '; }
  out[k++] = neg ? '-' : '+';
  for (size_t i = 0; num[i] != '\0' && k + 1 < n; i++) {
    out[k++] = num[i];
  }
  out[k] = '\0';
  snprintf(buf, n, "%s", out);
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
    case UI_MODE_STATUS:   return "Boot";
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

/* Red exclamation triangle (12x12, rect-composed — the render seam is
   rect+text only): a filled triangle in 2-row bands with the "!" punched in
   black afterwards. The status bar's alarm-state warning (owner 2026-12-12). */
static void p_draw_alarm_icon(ui_t *ui, int x, int y)
{
  static const struct { uint8_t dx, dy, w, h; } tri[6] = {
    { 5,  0,  2, 2 }, { 4,  2,  4, 2 }, { 3,  4,  6, 2 },
    { 2,  6,  8, 2 }, { 1,  8, 10, 2 }, { 0, 10, 12, 2 },
  };
  for (unsigned i = 0; i < sizeof(tri) / sizeof(tri[0]); i++) {
    /* ui_draw_rect takes CORNERS (x0,y0,x1,y1) — bench 2026-12-12: the first
       draft passed (dx,dy,w,h), so every rect came out degenerate (x1<x0)
       and the icon never appeared. */
    ui_draw_rect(ui, (uint16_t)(x + tri[i].dx),
                 (uint16_t)(y + tri[i].dy),
                 (uint16_t)(x + tri[i].dx + tri[i].w - 1),
                 (uint16_t)(y + tri[i].dy + tri[i].h - 1), UI_COLOR_RED);
  }
  ui_draw_rect(ui, (uint16_t)(x + 5), (uint16_t)(y + 3),
               (uint16_t)(x + 6), (uint16_t)(y + 7), UI_COLOR_BLACK); /* bar */
  ui_draw_rect(ui, (uint16_t)(x + 5), (uint16_t)(y + 9),
               (uint16_t)(x + 6), (uint16_t)(y + 10), UI_COLOR_BLACK); /* dot */
}

static void p_draw_statusbar(ui_t *ui)
{
  ui_draw_rect(ui, 0, 0, UI_PANEL_SCREEN_W - 1, UI_PANEL_STATUSBAR_H - 1,
               UI_COLOR_GREY);
  ui_draw_text(ui, 3, 4, p_page_label(ui->mode));
  /* Spec 19 §4 (stock banner, manual p.33): page + alarm/limit + SD, nothing
     more. LIM shows only while a limit pin is tripped (active-high, spec 04
     bench fact); x=81 clears the alarm triangle (54..65) and the SD text
     (100..). */
  if (ui->status.limit_pins) {
    ui_draw_text(ui, 81, 4, "LIM");
  }
  /* Red exclamation triangle: the alarm-state warning (owner 2026-12-12 —
     replaces the round-4 "ALRM" text; the icon is the universal fault symbol
     and frees the x=64..80 lane). Shown whenever status.alarm is up —
     INDEPENDENT of the ALARM banner being dismissed: dismissing the banner is
     not clearing the alarm, and the bar must keep warning while the fault is
     live. x=54 clears the page label (ends by 49). */
  if (ui->status.alarm) {
    p_draw_alarm_icon(ui, 54, 2);
  }
  if (ui->status.sd_inserted) {
    ui_draw_text(ui, 100, 4, "SD");
  }
}

/* ================= STATUS = boot splash (owner 2026-12-12: the old home page
   was a dead end — boot shows a centered splash for ~1 s, then drops into
   MENU; p_tick below auto-advances) ========================================= */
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
  /* Pure centered splash (owner 2026-12-12 round 3: the old "SELECT = menu"
     hint served the re-entered case, which no longer exists — STATUS is
     boot-only now). "open-genmitsu" = 13 glyphs -> 13*6-1 = 77 px wide;
     centered in the 128-px width (x = (128-77)/2 = 25). */
  ui_draw_text(ui, 25, 76, "open-genmitsu");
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

/* ---- MENU grid geometry (owner bench 2026-12-12 round 3: the 4-across row
   wasted the panel — the hub is a 2x2 grid of large cells instead). 2 columns
   x 2 rows of 64x72 cells fill the 128x144 content area (below the 16-px
   status bar) exactly; items placed row-major in enum order (Jog / Prep / Set,
   + Tool with the ATC gate fills the last cell). ---- */
#define P_GRID_COLS    2u

/* Blocky 24x24 icons composed from fill_rect (the render seam is rects +
   text only — no font/icon assets). Each reads as its function at a glance:
   crosshair = move, checklist = prepared ops, sliders = parameters,
   "T" = tool change. */
static void p_icon_jog(ui_t *ui, uint16_t ix, uint16_t iy, uint16_t c)
{
  ui_draw_rect(ui, ix + 11, iy + 3,  ix + 12, iy + 20, c);  /* |  */
  ui_draw_rect(ui, ix + 3,  iy + 11, ix + 20, iy + 12, c);  /* -- */
}

static void p_icon_prepare(ui_t *ui, uint16_t ix, uint16_t iy, uint16_t c)
{
  ui_draw_rect(ui, ix + 4, iy + 5,  ix + 19, iy + 6,  c);
  ui_draw_rect(ui, ix + 4, iy + 10, ix + 19, iy + 11, c);
  ui_draw_rect(ui, ix + 4, iy + 15, ix + 14, iy + 16, c);
}

static void p_icon_settings(ui_t *ui, uint16_t ix, uint16_t iy, uint16_t c)
{
  ui_draw_rect(ui, ix + 5,  iy + 4,  ix + 6,  iy + 19, c);   /* tracks  */
  ui_draw_rect(ui, ix + 11, iy + 4,  ix + 12, iy + 19, c);
  ui_draw_rect(ui, ix + 17, iy + 4,  ix + 18, iy + 19, c);
  ui_draw_rect(ui, ix + 3,  iy + 5,  ix + 8,  iy + 8,  UI_COLOR_YELLOW); /* knobs */
  ui_draw_rect(ui, ix + 9,  iy + 14, ix + 14, iy + 17, UI_COLOR_YELLOW);
  ui_draw_rect(ui, ix + 15, iy + 9,  ix + 20, iy + 12, UI_COLOR_YELLOW);
}

#if UI_ENABLE_ATC
static void p_icon_tools(ui_t *ui, uint16_t ix, uint16_t iy, uint16_t c)
{
  ui_draw_rect(ui, ix + 4,  iy + 7, ix + 19, iy + 8,  c);   /* T = tool */
  ui_draw_rect(ui, ix + 11, iy + 9, ix + 12, iy + 19, c);
}
#endif

static void menu_draw(ui_t *ui)
{
  ui_draw_rect(ui, 0, UI_PANEL_STATUSBAR_H, UI_PANEL_SCREEN_W - 1,
               UI_PANEL_SCREEN_H - 1, UI_COLOR_BLACK);

  const int16_t content_w = (int16_t)UI_PANEL_SCREEN_W;
  const int16_t content_h = (int16_t)(UI_PANEL_SCREEN_H - UI_PANEL_STATUSBAR_H);
  const int16_t rows      = (int16_t)((P_MENU_COUNT + P_GRID_COLS - 1) / P_GRID_COLS);
  const int16_t cell_w    = (int16_t)(content_w / P_GRID_COLS);
  const int16_t cell_h    = (int16_t)(content_h / rows);
  const int16_t y0        = (int16_t)(UI_PANEL_STATUSBAR_H +
                                (content_h - rows * cell_h) / 2);

  for (uint8_t i = 0; i < P_MENU_COUNT; i++) {
    const int16_t col = (int16_t)(i % P_GRID_COLS);
    const int16_t row = (int16_t)(i / P_GRID_COLS);
    const int16_t cx  = (int16_t)(col * cell_w);
    const int16_t cy  = (int16_t)(y0 + row * cell_h);

    if (i == g_panel.menu_cursor) {          /* whole-cell highlight */
      ui_draw_rect(ui, (uint16_t)cx, (uint16_t)cy,
                   (uint16_t)(cx + cell_w - 1), (uint16_t)(cy + cell_h - 1),
                   UI_COLOR_BLUE);
    }

    /* 24x24 icon centered in the cell (icon + 4-px gap + label block = 35 px,
       centered vertically); label centered under the icon. */
    const int16_t ix = (int16_t)(cx + (cell_w - 24) / 2);
    const int16_t iy = (int16_t)(cy + (cell_h - 35) / 2);
    switch (i) {
      case P_MENU_JOG:
        p_icon_jog(ui, (uint16_t)ix, (uint16_t)iy, UI_COLOR_CYAN);
        break;
      case P_MENU_PREPARE:
        p_icon_prepare(ui, (uint16_t)ix, (uint16_t)iy, UI_COLOR_CYAN);
        break;
      case P_MENU_SETTINGS:
        p_icon_settings(ui, (uint16_t)ix, (uint16_t)iy, UI_COLOR_CYAN);
        break;
#if UI_ENABLE_ATC
      case P_MENU_TOOLS:
        p_icon_tools(ui, (uint16_t)ix, (uint16_t)iy, UI_COLOR_CYAN);
        break;
#endif
      default:
        break;
    }

    const char *label = k_menu_grid_labels[i];
    int16_t n = 0;
    while (label[n] != '\0') { n++; }
    const int16_t tw = (int16_t)(n * 6 - 1);      /* 5x7 font: 6-px advance */
    const int16_t lx = (int16_t)(cx + (cell_w - tw) / 2);
    ui_draw_text(ui, lx, (int16_t)(iy + 28), label);
  }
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
    char v[16];
    p_fmt_dro(v, sizeof(v), ui->status.wpos[axis]);
    snprintf(buf, sizeof(buf), "%c %s", (char)('X' + axis), v);
    ui_draw_text(ui, 6, y, buf);
    y = (int16_t)(y + 16);
  }

  /* Step size + spindle state (compact). Displayed decimals follow the
     step itself (p_step_dec): "Step 0.1" / "Step 1" / "Step 10". */
  char sv[16];
  float step = p_current_step_mm();
  p_fmt_fixed(sv, sizeof(sv), step, p_step_dec(step));
  snprintf(buf, sizeof(buf), "Step %s", sv);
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
         required before any hardware use. Integer-only formatting —
         newlib-nano drops %f output (see p_fmt_fixed). */
      char zstr[16], fstr[16];
      p_fmt_fixed(zstr, sizeof(zstr),
                  g_panel.settings.probe_tool_height_mm, 1);
      p_fmt_fixed(fstr, sizeof(fstr),
                  g_panel.settings.probe_feed_mm_min, 0);
      snprintf(g_gcode, sizeof(g_gcode), "G38.2 Z-%s F%s", zstr, fstr);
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
    char val[16];
    /* "Label: value" — the stock screen shows each item's live value beside
       it (owner bench 2026-12-12). Displayed decimals follow the X± step
       (p_step_dec): a field that moves by 1 never shows decimals. Units
       ("mm/min"/"rpm") do not fit the 128 px / 6 px-per-glyph budget on the
       widest rows, so they are omitted; the label carries the meaning. */
    p_fmt_fixed(val, sizeof(val), p_get_setting(k_setting_desc[i].id),
                p_step_dec(k_setting_desc[i].step));
    snprintf(buf, sizeof(buf), "%s: %s", k_setting_desc[i].label, val);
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

/* ================= ALARM (spec 19 §3: cause + one-key ack, modal) ==========
   Real E-stop/alarm asserts come in via status.alarm (uitest's pin monitor on
   PB2 today; the grbl adapter's STATE_ALARM later). Owner round-4b semantics
   (the round-4 "refuse ack while held" design was intrusive — with the E-stop
   circuit unpowered on USB-only supply the pin reads pressed constantly and
   the screen became inescapable):
   - the screen APPEARS automatically on a new assertion and CLEARS itself
     automatically when the state drops (the normal press/release case needs
     no key at all);
   - ENTER = ack dismisses the screen and the dismissal HOLDS for the current
     assertion (no re-latch while the state stays up — this is what makes the
     USB-power stuck-pressed case usable with one keypress);
   - a fresh assertion after a clear re-arms and re-shows.
   Limits do NOT latch this screen in the bench harness (no motion to stop);
   the status bar's LIM indicator covers them (full-fw latch arrives with grbl). */
static void alarm_on_event(ui_t *ui, const ui_event_t *ev)
{
  if (ev->key == P_KEY_ENTER) {          /* BACK/ENTER = one-key ack */
    ui_action_t a;
    memset(&a, 0, sizeof(a));
    a.kind     = UI_ACTION_REALTIME;
    a.realtime = UI_RT_RESET;
    ui_emit_action(ui, &a);              /* backend alarm-clear (grbl $X later;
                                            logged-only in the bench harness) */
    ui->mode  = UI_MODE_MENU;
    ui->dirty = true;
  }
}

static void alarm_draw(ui_t *ui)
{
  ui_draw_rect(ui, 0, UI_PANEL_STATUSBAR_H, UI_PANEL_SCREEN_W - 1,
               UI_PANEL_SCREEN_H - 1, UI_COLOR_BLACK);
  ui_draw_text(ui, 30, 44, "!! ALARM !!");
  /* Cause: limits tripped vs the E-stop/reset latch (status.limit_pins is the
     only cause detail the status struct carries). */
  ui_draw_text(ui, 22, 68,
               ui->status.limit_pins ? "limit trip" : "e-stop / reset");
  ui_draw_text(ui, 32, 100, "ENTER = ack");
}

/* ================= BOOT-splash tick (owner 2026-12-12) ====================
   The firmware feeds ui_tick() at a fixed cadence (uitest: 50 ms). After
   UI_PANEL3018_SPLASH_TICKS beats on STATUS, auto-advance to MENU. One-shot:
   MENU "Back" re-enters STATUS without re-arming, so that screen stays put
   until a key press; only the boot pass drops through automatically. Any
   SELECT/ENTER skips the splash sooner (status_on_event). The tick sets
   dirty only on the transition — a static splash is never repainted. */
static void p_tick(ui_t *ui)
{
  /* Alarm mirror + ack (checked FIRST — safety overrides the splash and every
     mode). Edge-driven on status.alarm, owner round-4b semantics: a new
     assertion shows the ALARM screen from anywhere; the state dropping clears
     it automatically (no key needed); an ack dismissal simply holds because
     there is no further edge while the state stays up — and a fresh assertion
     after a clear re-shows. No re-latch flag: the edge tracker is the whole
     mechanism. */
  if (ui->status.alarm != g_panel.alarm_seen) {
    g_panel.alarm_seen = ui->status.alarm;
    if (ui->status.alarm) {
      ui->mode  = UI_MODE_ALARM;         /* appear automatically */
      ui->dirty = true;
    } else if (ui->mode == UI_MODE_ALARM) {
      ui->mode  = UI_MODE_MENU;          /* clear automatically */
      ui->dirty = true;
    }
  }

  if (ui->mode != UI_MODE_STATUS || g_panel.splash_done) {
    return;
  }
  if (++g_panel.splash_ticks < (uint16_t)UI_PANEL3018_SPLASH_TICKS) {
    return;
  }
  g_panel.splash_done = true;
  ui->mode            = UI_MODE_MENU;
  g_panel.menu_cursor = P_MENU_JOG;
  ui->dirty           = true;
}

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
    case UI_MODE_ALARM:    alarm_on_event(ui, ev);    break;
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
    case UI_MODE_ALARM:    alarm_draw(ui);    break;
#if UI_ENABLE_ATC
    case UI_MODE_TOOLS:    tools_draw(ui);    break;
#endif
    default: break;
  }
  p_draw_statusbar(ui);       /* persistent bar every frame (owner note 3) */
}

static const ui_board_ops_t k_panel_ops = {
  .on_event = p_on_event,
  .tick     = p_tick,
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
