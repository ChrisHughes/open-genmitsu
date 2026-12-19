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

/* SD filename storage size: 11 chars + NUL (8.3 names are <=12 chars). */
#define P_SD_NAME_LEN 12

typedef struct {
  uint8_t menu_cursor;      /* MENU hub cursor                                */
  uint8_t prepare_cursor;   /* PREPARE list cursor                            */
  uint8_t settings_cursor;  /* SETTINGS: 0..COUNT-1 = field, COUNT = Back     */
  uint8_t dro_cursor;       /* DRO action-menu cursor                         */
  uint8_t file_cursor;      /* SD file-browser cursor                         */
  uint8_t step_idx;         /* index into k_steps_mm                          */
  uint16_t splash_ticks;    /* boot-splash beats elapsed (STATUS only)        */
  bool    splash_done;      /* splash auto-advance already fired (one-shot)   */
  bool    alarm_seen;       /* status.alarm at the last tick (edge tracker)   */
  bool    zero_active;      /* a G92 work zero is set (enables Clear)         */
  bool    spindle_on;       /* UI-tracked spindle state                       */
  bool    spindle_cw;       /* spindle direction (reverse gate only)          */
  uint8_t run_state;        /* mirrored ui->status.sd_run_state for RUN screen */
  uint8_t run_percent;      /* mirrored ui->status.sd_run_percent for RUN screen */
  uint8_t confirm_cursor;   /* CONFIRM screen: 0=Start, 1=Back                 */
  uint8_t done_cursor;      /* DONE screen: 0=Repeat, 1=Exit                   */
  char    run_name[P_SD_NAME_LEN]; /* filename of the active SD job */
  ui_settings_t settings;   /* the five machine settings                      */
} ui_panel_state_t;

static ui_panel_state_t g_panel;

/* ---- Dirty-rect DRO fast-path state (spec 19 §10b-1, owner bench 2026-12-12)
   A full JOG redraw costs ~80-100 ms of polled SPI2 (body fill ~65 ms + every
   widget + the status bar; spec 19 §10a). During MPG jogging the DRO is the
   ONLY thing that moves, so repainting just the changed axis-field rects (~1-3 ms
   each) instead of the full frame is what keeps the jog path responsive — the
   old "full frame on every WPos change" saturated the idle hook. The partial
   path runs ONLY while every other element the JOG screen + status bar render is
   unchanged; p_jog_signature() packs exactly those inputs and any mismatch (or a
   stale baseline) forces a full repaint — never a stale screen. ---- */
static bool     p_jog_base_valid;              /* a full JOG frame is on-screen */
static uint32_t p_jog_sig;                     /* its packed non-DRO inputs     */
static char     p_jog_wpos[UI_AXIS_COUNT][16]; /* its DRO strings               */

/* Non-JOG repaint-skip baseline (owner 2026-12-14 — MPG on every page). Only
   the JOG page renders WPos, so on every other page a jog (WPos/mpos moving)
   changes nothing on screen. After a full frame we snapshot the mode + the
   status inputs those pages render (p_nonjog_sig); if a later draw finds them
   unchanged, the screen is already correct and the ~80-100 ms full repaint is
   skipped — that repaint used to block the idle hook and starve MPG polling.
   g_panel is NOT in the signature: it only changes in key handlers, and
   p_on_event invalidates this baseline on every key. */
static bool      p_other_base_valid;   /* a full non-JOG frame is on-screen     */
static ui_mode_t p_other_mode;         /* the mode that frame was drawn in      */
static uint32_t  p_other_sig;          /* its packed render inputs (non-WPos)   */

/* Scratch for GCODE actions. The action seam documents that ui_action_t.gcode
   is only valid during the callback; the HAL adapter consumes it synchronously
   (copies if it must persist). Single-panel firmware => one scratch is fine.
   Sizing: the longest emitted line is the probe descent "G21 G91 G38.2 Z-<travel>
   F<feed>" — 64 B keeps every snprintf provably truncation-free even under the
   compiler's conservative worst case (GCC -Wformat-truncation computes 49 B max
   from the literal + the two char[16] %s args; the actual output is ~24 B). */
static char g_gcode[64];

/* ---- SD file list (injected via ui_panel3018_set_files) ---- */
static char     g_sd_files[UI_PANEL_SD_MAX][P_SD_NAME_LEN];
static uint8_t  g_sd_count;   /* number of valid entries (clamped to UI_PANEL_SD_MAX) */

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
  /* Dynamic 4th tile (owner 2026-12-13): shows the machine's most likely next
     action — Unlock (locked) / Home (not homed) / Start (homed + SD). Replaces
     the old fixed "Home" + the conditional "Unlock" recovery item, so the hub
     is always a clean 2x2 grid and the most probable action is always on
     screen. See p_menu_context(). */
  P_MENU_CONTEXT,
#if UI_ENABLE_ATC
  P_MENU_TOOLS,
#endif
  P_MENU_COUNT
} p_menu_item_t;

/* Grid labels: a 2-across cell is 64 px = 10 glyphs at the 5x7 font's 6-px
   advance, so these fit with room to spare. Row-major placement matches the
   enum order. */
static const char *const k_menu_grid_labels[P_MENU_COUNT] = {
  "Jog", "Prep", "Set", "",   /* "" = the dynamic context tile (p_ctx_label) */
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

/* PREPARE probe descent travel — STOCK PARITY (spec 18 §3.2): the stock
   firmware's PREPARE-menu probe line is "G21 G91 G38.2 Z-50 F<feed>" — a
   FIXED relative descent, NOT the Probe Ht setting. (Owner 2026-12-14: the
   earlier "Probe Ht = travel cap" was an undocumented inference, not stock
   behavior, and it caused a false EXEC_ALARM_PROBE_FAIL_CONTACT when the pad
   sat 30+ mm down.) Probe Ht is a post-probe MATH offset only (ui_types.h) —
   it does not limit motion. This fixed travel is also the only backstop if
   the probe never triggers (stock behavior). */
#define P_PROBE_TRAVEL_MM 50.0f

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
    case UI_MODE_CONFIRM:  return "Confirm";
    case UI_MODE_DONE:     return "Done";
    case UI_MODE_SETTINGS: return "Settings";
    case UI_MODE_TOOLS:    return "Tools";
    case UI_MODE_ALARM:    return "Alarm";
    default:               return "";
  }
}

/* Warning triangle (exclamation mark), rect-composed — the render seam is
   rect+text only. Base shape is the proven 12x12 band table (owner
   2026-12-12, status bar) scaled by integer `s`: `tri` fills the triangle and
   `bang` punches the "!" (bar + dot) so the field shows through — the classic
   warning-sign look. (x,y) is the bounding-box top-left; the icon spans
   12*s x 12*s. ui_draw_rect takes CORNERS (x0,y0,x1,y1) — bench 2026-12-12:
   an early draft passed (dx,dy,w,h), so every rect came out degenerate (x1<x0)
   and the icon never appeared. */
static void p_warn_icon(ui_t *ui, int x, int y, int s,
                        uint16_t tri, uint16_t bang)
{
  static const struct { uint8_t dx, dy, w, h; } band[6] = {
    { 5,  0,  2, 2 }, { 4,  2,  4, 2 }, { 3,  4,  6, 2 },
    { 2,  6,  8, 2 }, { 1,  8, 10, 2 }, { 0, 10, 12, 2 },
  };
  for (unsigned i = 0; i < sizeof(band) / sizeof(band[0]); i++) {
    ui_draw_rect(ui, (uint16_t)(x + band[i].dx * s),
                 (uint16_t)(y + band[i].dy * s),
                 (uint16_t)(x + (band[i].dx + band[i].w) * s - 1),
                 (uint16_t)(y + (band[i].dy + band[i].h) * s - 1), tri);
  }
  ui_draw_rect(ui, (uint16_t)(x + 5 * s), (uint16_t)(y + 3 * s),
               (uint16_t)(x + 7 * s - 1), (uint16_t)(y + 8 * s - 1),
               bang);                                       /* "!" bar  */
  ui_draw_rect(ui, (uint16_t)(x + 5 * s), (uint16_t)(y + 9 * s),
               (uint16_t)(x + 7 * s - 1), (uint16_t)(y + 11 * s - 1),
               bang);                                       /* "!" dot  */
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
    p_warn_icon(ui, 54, 2, 1, UI_COLOR_RED, UI_COLOR_BLACK);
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
  /* Firmware version under the title (owner 2026-12-12 QoL). Centred with the
     same 6 px/char advance the title uses: width = len*6-1, x = (128-w)/2, so
     it stays centred for any FW_VERSION length. */
  {
    uint16_t vw = (uint16_t)(strlen(FW_VERSION) * 6u - 1u);
    ui_draw_text(ui, (int16_t)((UI_PANEL_SCREEN_W - vw) / 2), 90, FW_VERSION);
  }
}

/* ---- the dynamic 4th hub tile (owner 2026-12-15 priority spec) -----------
   The most useful next action is always on screen. Priority (owner, exact):
     locked / alarm (status.alarm)  -> Unlock ($X ack; e-stop + limits
                                       auto-clear, so Unlock is the recovery)
     not homed                      -> Home   ($H homing cycle)
     homed + no alarm + SD present  -> Start  (SD card browse)
     else (homed, no card)          -> Home   (re-home is the useful action;
                                       SD browse needs a card)
   The SD branch gates on status.sd_inserted (the glue feeds the real card
   state, ui_machine_gd32 refresh_status: m.sd_inserted = g_sd_mounted). */
typedef enum { P_CTX_UNLOCK = 0, P_CTX_HOME, P_CTX_START } p_ctx_action_t;

static p_ctx_action_t p_menu_context(const ui_t *ui)
{
  if (ui->status.alarm)  return P_CTX_UNLOCK;
  if (!ui->status.homed) return P_CTX_HOME;
  if (ui->status.sd_inserted) return P_CTX_START;
  return P_CTX_HOME;
}

static const char *p_ctx_label(p_ctx_action_t ctx)
{
  switch (ctx) {
    case P_CTX_UNLOCK: return "Unlock";
    case P_CTX_START:  return "Start";   /* the 64-px cell fits 10 glyphs; the
                                            SD icon carries the "card" meaning */
    case P_CTX_HOME:
    default:           return "Home";
  }
}

/* The hub is now a fixed-size grid: the dynamic context tile (index 3) keeps
   the visible-item count constant, so there is no conditional item to clamp
   the cursor against any more. */
static uint8_t p_menu_visible_count(const ui_t *ui)
{
  (void)ui;
  return (uint8_t)P_MENU_COUNT;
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
    case P_MENU_CONTEXT: {
      /* The dynamic 4th tile (owner 2026-12-13): dispatch on the context
         action. UNLOCK ($X) and HOME ($H) are emitted through ui_emit_action —
         both are deliberately NOT alarm-gated (they ARE the recovery paths;
         ui.c's gate drops only JOG/SPINDLE/GCODE). The glue still drops HOME
         while the physical E-stop pin is held (no motion against a depressed
         E-stop — owner invariant). START opens the SD browser (P3). */
      const p_ctx_action_t ctx = p_menu_context(ui);
      ui_action_t a;
      memset(&a, 0, sizeof(a));
      switch (ctx) {
        case P_CTX_UNLOCK:
          a.kind = UI_ACTION_UNLOCK;
          ui_emit_action(ui, &a);
          break;
        case P_CTX_START:
          ui->mode  = UI_MODE_FILE;   /* SD browser (P3 stub) */
          ui->dirty = true;
          break;
        case P_CTX_HOME:
        default:
          a.kind = UI_ACTION_HOME;
          ui_emit_action(ui, &a);
          break;
      }
      break;   /* stay on MENU (UNLOCK/HOME) or navigate (START) */
    }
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
  const uint8_t vis = p_menu_visible_count(ui);   /* Unlock hidden when unlocked */
  switch (ev->key) {
    case P_KEY_SELECT:
      g_panel.menu_cursor = (uint8_t)((g_panel.menu_cursor + 1) % vis);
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

/* House = home/homing (owner 2026-12-12). Blocky roof (3 widening tiers) +
   body + a black door cutout — reads as "home" at a glance, same idiom as the
   other hub icons. */
static void p_icon_home(ui_t *ui, uint16_t ix, uint16_t iy, uint16_t c)
{
  ui_draw_rect(ui, ix + 11, iy + 3,  ix + 12, iy + 4,  c);   /* roof apex   */
  ui_draw_rect(ui, ix + 9,  iy + 5,  ix + 14, iy + 6,  c);   /* roof mid    */
  ui_draw_rect(ui, ix + 7,  iy + 7,  ix + 16, iy + 8,  c);   /* roof base   */
  ui_draw_rect(ui, ix + 8,  iy + 10, ix + 15, iy + 20, c);   /* body        */
  ui_draw_rect(ui, ix + 10, iy + 15, ix + 12, iy + 20, UI_COLOR_BLACK); /* door */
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

/* Open padlock = recovery/unlock (owner 2026-12-12). Drawn in yellow so it
   reads as "attention / recovery" against the cyan hub icons; only shown while
   the machine is locked. Body + a shackle whose right leg is lifted clear of
   the body (the "open" tell). */
static void p_icon_unlock(ui_t *ui, uint16_t ix, uint16_t iy, uint16_t c)
{
  ui_draw_rect(ui, ix + 6,  iy + 12, ix + 18, iy + 20, c);  /* body        */
  ui_draw_rect(ui, ix + 7,  iy + 5,  ix + 8,  iy + 13, c);  /* shackle L   */
  ui_draw_rect(ui, ix + 7,  iy + 4,  ix + 14, iy + 5,  c);  /* shackle top */
  ui_draw_rect(ui, ix + 13, iy + 3,  ix + 14, iy + 8,  c);  /* shackle R (open: lifted) */
}

/* SD card = the Start-Project context tile's icon (owner 2026-12-13). Portrait
   card body, clipped top-right corner (the orientation key), + contact
   stripes — same fill_rect idiom as the other hub icons. */
static void p_icon_sd(ui_t *ui, uint16_t ix, uint16_t iy, uint16_t c)
{
  ui_draw_rect(ui, ix + 5,  iy + 3, ix + 18, iy + 20, c);             /* body         */
  ui_draw_rect(ui, ix + 16, iy + 3, ix + 18, iy + 6, UI_COLOR_BLACK); /* corner clip  */
  ui_draw_rect(ui, ix + 8,  iy + 5, ix + 9,  iy + 10, UI_COLOR_BLACK);/* contact 1    */
  ui_draw_rect(ui, ix + 11, iy + 5, ix + 12, iy + 10, UI_COLOR_BLACK);/* contact 2    */
  ui_draw_rect(ui, ix + 14, iy + 7, ix + 15, iy + 10, UI_COLOR_BLACK);/* contact 3    */
}

static void menu_draw(ui_t *ui)
{
  ui_draw_rect(ui, 0, UI_PANEL_STATUSBAR_H, UI_PANEL_SCREEN_W - 1,
               UI_PANEL_SCREEN_H - 1, UI_COLOR_BLACK);

  /* Fixed-size grid: the dynamic context tile (index 3) keeps the visible-item
     count constant, so the cursor is always in range (clamp = defensive). */
  const uint8_t vis = p_menu_visible_count(ui);
  if (g_panel.menu_cursor >= vis) {
    g_panel.menu_cursor = (uint8_t)(vis - 1);
  }

  const int16_t content_w = (int16_t)UI_PANEL_SCREEN_W;
  const int16_t content_h = (int16_t)(UI_PANEL_SCREEN_H - UI_PANEL_STATUSBAR_H);
  const int16_t rows      = (int16_t)((vis + P_GRID_COLS - 1) / P_GRID_COLS);
  const int16_t cell_w    = (int16_t)(content_w / P_GRID_COLS);
  const int16_t cell_h    = (int16_t)(content_h / rows);
  const int16_t y0        = (int16_t)(UI_PANEL_STATUSBAR_H +
                                (content_h - rows * cell_h) / 2);

  for (uint8_t i = 0; i < vis; i++) {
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
      case P_MENU_CONTEXT: {
        const p_ctx_action_t ctx = p_menu_context(ui);
        if (ctx == P_CTX_UNLOCK) {
          p_icon_unlock(ui, (uint16_t)ix, (uint16_t)iy, UI_COLOR_YELLOW);
        } else if (ctx == P_CTX_START) {
          p_icon_sd(ui, (uint16_t)ix, (uint16_t)iy, UI_COLOR_CYAN);
        } else {
          p_icon_home(ui, (uint16_t)ix, (uint16_t)iy, UI_COLOR_CYAN);
        }
        break;
      }
#if UI_ENABLE_ATC
      case P_MENU_TOOLS:
        p_icon_tools(ui, (uint16_t)ix, (uint16_t)iy, UI_COLOR_CYAN);
        break;
#endif
      default:
        break;
    }

    const char *label = (i == P_MENU_CONTEXT)
        ? p_ctx_label(p_menu_context(ui))
        : k_menu_grid_labels[i];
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
      /* Real Z-probe cycle (owner bench 2026-12-13, finding 3 — replaces the
         placeholder): G38.2 descends Z at the probe feed until the probe pin
         (PB3, $6-inverted per vendor settings) triggers — grbl's stepper-ISRs
         probe monitor stops the motion at contact and records the probe
         position — then a 1 mm retreat at the jog feed backs the Z off the
         workpiece: the stock mechanism (owner: "detect the probe PB3 and back
         off the Z axis from the workpiece by 1mm").
         DIRECTION CONTRACT (source-verified limits.c:244-250 + owner bench
         2026-12-13): on this machine grbl Z POSITIVE = UP (the standard G-code
         convention; spec 11 Q2 "Z-=down"). $23 Z-bit CLEAR homes Z positive =
         up to the top limit — bench-confirmed correct ("Home is correct for Z
         movement"). The first probe flip to Z+ was bench-rejected ("probe
         moves the Z axis the wrong way") and reverted: probe DOWN = Z
         NEGATIVE (G38.2 Z-<travel>), back-off UP = Z POSITIVE (G91 Z1.00).
         ($23 bit semantics: bit SET = home NEGATIVE — the local max_travel in
         limits_go_home is (-HOMING_AXIS_SEARCH_SCALAR 1.5) x the negative $13x
         setting = positive, so a set-bit approach targets -max_travel.)
         Probe Ht is a post-probe MATH offset ONLY — it does NOT limit the
         descent. The stock probe line is a fixed relative travel (spec 18
         §3.2 "G21 G91 G38.2 Z-50 F<feed>"), so the emission uses
         P_PROBE_TRAVEL_MM, not Probe Ht. (The earlier build capped travel at
         Probe Ht — an undocumented inference, not stock behavior — which
         caused a false probe-fail alarm when the pad sat 30+ mm down.)
         On probe failure grbl raises
         EXEC_ALARM_PROBE_FAIL_CONTACT and the STATE_ALARM lockout drops the
         retreat line — no retreat on a failed probe. The retreat leaves the
         parser in G91 (incremental); every panel motion word is self-contained
         ($J=G91 / explicit G91), so no drift. Integer-only formatting —
         newlib-nano drops %f output (see p_fmt_fixed). */
      /* SPINDLE LOCKOUT (owner bench 2026-12-13, finding 4): never start a
         probe with the spindle turning — a spinning cutter and a descending
         probe are a collision waiting to happen. g_panel.spindle_on is the
         commanded state (v1: the panel is the only spindle command source);
         the PREPARE page shows it on the Spindle row ("Spindle ON") so the
         refusal is self-explanatory. */
      if (g_panel.spindle_on) {
        break;
      }
      {
        char zstr[16], fstr[16], rstr[16];
        p_fmt_fixed(zstr, sizeof(zstr), P_PROBE_TRAVEL_MM, 0);
        p_fmt_fixed(fstr, sizeof(fstr), g_panel.settings.probe_feed_mm_min, 0);
        p_fmt_fixed(rstr, sizeof(rstr), g_panel.settings.jog_feed_mm_min, 0);
        ui_action_t a;
        /* line 1: probe DOWN — stock parity "G21 G91 G38.2 Z-50 F<feed>"
           (spec 18 §3.2). G91 = relative: descend exactly the fixed travel
           from the current Z regardless of the active distance mode / work
           offset (the earlier line omitted G91 — in G90 absolute it would
           target absolute Z, a latent direction bug). Fixed travel, NOT
           Probe Ht. */
        memset(&a, 0, sizeof(a));
        snprintf(g_gcode, sizeof(g_gcode), "G21 G91 G38.2 Z-%s F%s", zstr, fstr);
        a.kind  = UI_ACTION_GCODE;
        a.gcode = g_gcode;
        ui_emit_action(ui, &a);
        /* line 2: the 1 mm back-off UP (+Z, off the workpiece). Queued behind
           line 1 (both emit through the same alarm gate, open now — the probe
           has not run yet); grbl's STATE_ALARM lockout drops it automatically
           if the probe failed. */
        memset(&a, 0, sizeof(a));
        snprintf(g_gcode, sizeof(g_gcode), "G91 G1 Z1.00 F%s", rstr);
        a.kind  = UI_ACTION_GCODE;
        a.gcode = g_gcode;
        ui_emit_action(ui, &a);
      }
      break;
    }
    case P_PREP_HOME: {
      /* Context-aware (mirrors the MENU hub's context tile, owner 2026-12-15
         priority spec): homed + SD present -> "SD Card" opens the SD browser
         (the job-start path); otherwise (not homed, or homed but no card) ->
         "Home" runs the $H homing cycle. The SD branch gates on sd_inserted
         (the glue feeds the real card state). */
      if (ui->status.homed && ui->status.sd_inserted) {
        ui->mode  = UI_MODE_FILE;
        ui->dirty = true;
        break;
      }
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
  /* The Spindle item carries its live state ("Spindle ON" / "Spindle --") so
     the PREPARE->Probe spindle lockout (P_PREP_PROBE) is self-explanatory:
     if Probe does nothing, the Spindle row shows why. */
  const char *labels[P_PREP_COUNT];
  for (uint8_t i = 0; i < P_PREP_COUNT; i++) { labels[i] = k_prepare_labels[i]; }
  labels[P_PREP_SPINDLE] = g_panel.spindle_on ? "Spindle ON" : "Spindle --";
  /* The Home item is context-aware (mirrors the MENU hub's context tile,
     owner 2026-12-15 priority spec): not homed OR (homed but no card) -> "Home"
     ($H); homed + SD present -> "SD Card" (opens the SD browser, the job-start
     path). The SD branch gates on sd_inserted (real card state). */
  labels[P_PREP_HOME] = (ui->status.homed && ui->status.sd_inserted) ? "SD Card" : "Home";
  p_draw_list(ui, g_panel.prepare_cursor, labels, P_PREP_COUNT, 15);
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

/* ================= FILE (SD browser, M5) ====================================
   SELECT advances file_cursor through the injected list (wrap). BACK/ENTER
   activates: if sd_mounted && !alarm && a file is selected, emit SD_OPEN with
   the 8.3 name and navigate to RUN. Otherwise stay on the browser. */
static void file_on_event(ui_t *ui, const ui_event_t *ev)
{
  switch (ev->key) {
    case P_KEY_SELECT:
      if (g_sd_count > 0) {
        g_panel.file_cursor = (uint8_t)((g_panel.file_cursor + 1) % g_sd_count);
      }
      ui->dirty = true;
      break;
    case P_KEY_ENTER:
      /* Gate: need sd_mounted, no alarm, and at least one file */
      if (!ui->status.sd_mounted || ui->status.alarm || g_sd_count == 0) {
        break;   /* stay on the browser */
      }
      if (g_panel.file_cursor >= g_sd_count) {
        g_panel.file_cursor = 0;   /* defensive */
      }
      {
        /* Capture the selection for the CONFIRM screen (name + size + start
           coords come from the status snapshot the glue fills). */
        strncpy(g_panel.run_name, g_sd_files[g_panel.file_cursor],
                sizeof(g_panel.run_name) - 1);
        g_panel.run_name[sizeof(g_panel.run_name) - 1] = '\0';
        g_panel.confirm_cursor = 0;    /* default to Start */
        ui->mode  = UI_MODE_CONFIRM;
        ui->dirty = true;
      }
      break;
    default:
      break;
  }
}

static void file_draw(ui_t *ui)
{
  ui_draw_rect(ui, 0, UI_PANEL_STATUSBAR_H, UI_PANEL_SCREEN_W - 1,
               UI_PANEL_SCREEN_H - 1, UI_COLOR_BLACK);

  if (!ui->status.sd_mounted) {
    /* "No SD card" centered (10 chars * 6 = 59 px; x = (128-59)/2 = 34) */
    ui_draw_text(ui, 34, (int16_t)(UI_PANEL_STATUSBAR_H + 60), "No SD card");
    return;
  }
  if (g_sd_count == 0) {
    /* "No files" centered (8 chars * 6 = 47 px; x = (128-47)/2 = 40) */
    ui_draw_text(ui, 40, (int16_t)(UI_PANEL_STATUSBAR_H + 60), "No files");
    return;
  }

  /* Build label pointers for p_draw_list */
  const char *labels[UI_PANEL_SD_MAX];
  for (uint8_t i = 0; i < g_sd_count; i++) {
    labels[i] = g_sd_files[i];
  }
  /* Row height 16 px fits UI_PANEL_SD_MAX=8 rows in 144 px content area:
     8 rows * 16 = 128 px, plus 8 px top margin + 8 px bottom = 144. */
  p_draw_list(ui, g_panel.file_cursor, labels, g_sd_count, 16);

  /* Footer hint */
  ui_draw_text(ui, 6, (int16_t)(UI_PANEL_SCREEN_H - 10), "ENTER run");
}

/* ================= SD helpers (M5 job flow) ==============================
   Human-readable size ("1.2K" / "3.4M") and elapsed time ("M:SS"). Integer
   only (newlib-nano drops %f). Coordinates use p_fmt_fixed (2 decimals). */
static void p_fmt_size(char *buf, size_t n, uint32_t bytes)
{
  if (buf == NULL || n == 0) { return; }
  if (bytes < 1024u) {
    snprintf(buf, n, "%uB", (unsigned)bytes);
  } else if (bytes < 1024u * 1024u) {
    unsigned kb10 = (unsigned)((bytes + 51u) / 102u);   /* KB * 10, rounded */
    snprintf(buf, n, "%u.%uK", kb10 / 10u, kb10 % 10u);
  } else {
    unsigned mb10 = (unsigned)((bytes / 1024u / 102u + 5u) / 10u); /* MB * 10 */
    snprintf(buf, n, "%u.%uM", mb10 / 10u, mb10 % 10u);
  }
}

static void p_fmt_elapsed(char *buf, size_t n, uint32_t sec)
{
  if (buf == NULL || n == 0) { return; }
  snprintf(buf, n, "%u:%02u", (unsigned)(sec / 60u), (unsigned)(sec % 60u));
}

static void p_fmt_axis(char *buf, size_t n, char axis_letter, float v)
{
  char num[16];
  p_fmt_fixed(num, sizeof(num), v, 2);
  snprintf(buf, n, "%c %s", axis_letter, num);
}

/* ================= CONFIRM (job selected, M5) =============================
   Shows the selected file's name, size, and the machine's starting coordinates,
   with [Start | Back]. SELECT toggles; ENTER activates: Start emits SD_START
   (glue opens + runs the job) and goes to RUN; Back returns to the browser. */
#define P_CONFIRM_COUNT 2
static const char *const k_confirm_labels[P_CONFIRM_COUNT] = { "Start", "Back" };

static void confirm_on_event(ui_t *ui, const ui_event_t *ev)
{
  switch (ev->key) {
    case P_KEY_SELECT:
      g_panel.confirm_cursor =
        (uint8_t)((g_panel.confirm_cursor + 1) % P_CONFIRM_COUNT);
      ui->dirty = true;
      break;
    case P_KEY_ENTER:
      if (g_panel.confirm_cursor == 0) {          /* Start */
        ui_action_t a;
        memset(&a, 0, sizeof(a));
        a.kind    = UI_ACTION_SD_START;
        a.sd_name = g_panel.run_name;
        ui_emit_action(ui, &a);
        ui->mode  = UI_MODE_RUN;
        ui->dirty = true;
      } else {                                     /* Back */
        ui->mode  = UI_MODE_FILE;
        ui->dirty = true;
      }
      break;
    default:
      break;
  }
}

static void confirm_draw(ui_t *ui)
{
  ui_draw_rect(ui, 0, UI_PANEL_STATUSBAR_H, UI_PANEL_SCREEN_W - 1,
               UI_PANEL_SCREEN_H - 1, UI_COLOR_BLACK);
  int16_t y = (int16_t)(UI_PANEL_STATUSBAR_H + 10);

  ui_draw_text(ui, 6, y, g_panel.run_name);          /* file name */
  y = (int16_t)(y + 15);
  {
    char sz[12], buf[24];
    p_fmt_size(sz, sizeof(sz), ui->status.sd_file_size);
    snprintf(buf, sizeof(buf), "Size: %s", sz);
    ui_draw_text(ui, 6, y, buf);
  }
  y = (int16_t)(y + 15);
  {
    char ax[20];
    for (uint8_t a = 0; a < UI_AXIS_COUNT; a++) {
      p_fmt_axis(ax, sizeof(ax), (char)('X' + a), ui->status.sd_start_pos[a]);
      ui_draw_text(ui, 6, y, ax);
      y = (int16_t)(y + 14);
    }
  }
  y = (int16_t)(y + 4);
  p_draw_list(ui, g_panel.confirm_cursor, k_confirm_labels, P_CONFIRM_COUNT, 15);
}
/* ================= RUN (SD job progress screen, M5) =======================
   Shows: file name, file size, processing time (counts up), current machine
   coordinates, a progress bar, and the machine status (RUN/IDLE/ERROR). ENTER
   emits SD_STOP and returns to the browser. The glue updates the status fields
   (elapsed / coords / percent / state) every poll, so this redraws live. */
static void run_on_event(ui_t *ui, const ui_event_t *ev)
{
  if (ev->key == P_KEY_ENTER) {
    ui_action_t a;
    memset(&a, 0, sizeof(a));
    a.kind = UI_ACTION_SD_STOP;
    ui_emit_action(ui, &a);
    ui->mode  = UI_MODE_FILE;
    ui->dirty = true;
  }
}

/* Machine-status word for the RUN screen (owner spec: RUN / IDLE / ERROR). */
static const char *p_run_machine_status(uint8_t run_state)
{
  switch (run_state) {
    case 1:  return "RUN";    /* SD_RUN_RUNNING */
    case 2:  return "IDLE";   /* SD_RUN_DONE    */
    case 3:  return "IDLE";   /* SD_RUN_STOPPED */
    case 4:  return "ERROR";  /* SD_RUN_ERROR   */
    case 5:  return "IDLE";   /* SD_RUN_PAUSED  */
    default: return "IDLE";
  }
}

static void run_draw(ui_t *ui)
{
  ui_draw_rect(ui, 0, UI_PANEL_STATUSBAR_H, UI_PANEL_SCREEN_W - 1,
               UI_PANEL_SCREEN_H - 1, UI_COLOR_BLACK);

  g_panel.run_state   = ui->status.sd_run_state;
  g_panel.run_percent = ui->status.sd_run_percent;

  int16_t y = (int16_t)(UI_PANEL_STATUSBAR_H + 8);
  ui_draw_text(ui, 6, y, g_panel.run_name);          /* file name */
  y = (int16_t)(y + 14);
  {
    char sz[12], buf[24];
    p_fmt_size(sz, sizeof(sz), ui->status.sd_file_size);
    snprintf(buf, sizeof(buf), "Size: %s", sz);
    ui_draw_text(ui, 6, y, buf);
  }
  y = (int16_t)(y + 14);
  {
    char t[12], buf[24];
    p_fmt_elapsed(t, sizeof(t), ui->status.sd_elapsed_s);
    snprintf(buf, sizeof(buf), "Time: %s", t);
    ui_draw_text(ui, 6, y, buf);
  }
  y = (int16_t)(y + 14);
  {
    char ax[20];
    for (uint8_t a = 0; a < UI_AXIS_COUNT; a++) {
      p_fmt_axis(ax, sizeof(ax), (char)('X' + a), ui->status.sd_cur_pos[a]);
      ui_draw_text(ui, 6, y, ax);
      y = (int16_t)(y + 13);
    }
  }
  ui_draw_text(ui, 6, y, p_run_machine_status(g_panel.run_state)); /* status */
  y = (int16_t)(y + 15);
  {
    const int16_t bar_x0 = 6, bar_w = 116, bar_y0 = y, bar_h = 8;
    uint8_t pct = g_panel.run_percent;
    if (pct > 100) { pct = 100; }
    ui_draw_rect(ui, (uint16_t)bar_x0, (uint16_t)bar_y0,
                 (uint16_t)(bar_x0 + bar_w - 1), (uint16_t)(bar_y0 + bar_h - 1),
                 UI_COLOR_GREY);
    int16_t fill_w = (int16_t)((uint32_t)bar_w * (uint32_t)pct / 100u);
    if (fill_w > 0) {
      ui_draw_rect(ui, (uint16_t)bar_x0, (uint16_t)bar_y0,
                   (uint16_t)(bar_x0 + fill_w - 1),
                   (uint16_t)(bar_y0 + bar_h - 1), UI_COLOR_GREEN);
    }
    char buf[8];
    snprintf(buf, sizeof(buf), "%u%%", (unsigned)pct);
    ui_draw_text(ui, 6, (int16_t)(bar_y0 + bar_h + 2), buf);
  }
  ui_draw_text(ui, 6, (int16_t)(UI_PANEL_SCREEN_H - 10), "ENTER stop");
}

/* ================= DONE (job finished, M5) ================================
   Completed status + time taken + [Repeat job | Exit]. SELECT toggles; ENTER
   activates: Repeat emits SD_REPEAT (restart the same file) and goes to RUN;
   Exit emits SD_EXIT and returns to the browser. */
#define P_DONE_COUNT 2
static const char *const k_done_labels[P_DONE_COUNT] = { "Repeat job", "Exit" };

static void done_on_event(ui_t *ui, const ui_event_t *ev)
{
  switch (ev->key) {
    case P_KEY_SELECT:
      g_panel.done_cursor = (uint8_t)((g_panel.done_cursor + 1) % P_DONE_COUNT);
      ui->dirty = true;
      break;
    case P_KEY_ENTER:
      if (g_panel.done_cursor == 0) {              /* Repeat job */
        ui_action_t a;
        memset(&a, 0, sizeof(a));
        a.kind    = UI_ACTION_SD_REPEAT;
        a.sd_name = g_panel.run_name;
        ui_emit_action(ui, &a);
        ui->mode  = UI_MODE_RUN;
        ui->dirty = true;
      } else {                                     /* Exit */
        ui_action_t a;
        memset(&a, 0, sizeof(a));
        a.kind = UI_ACTION_SD_EXIT;
        ui_emit_action(ui, &a);
        ui->mode  = UI_MODE_FILE;
        ui->dirty = true;
      }
      break;
    default:
      break;
  }
}

static void done_draw(ui_t *ui)
{
  ui_draw_rect(ui, 0, UI_PANEL_STATUSBAR_H, UI_PANEL_SCREEN_W - 1,
               UI_PANEL_SCREEN_H - 1, UI_COLOR_BLACK);
  int16_t y = (int16_t)(UI_PANEL_STATUSBAR_H + 12);
  ui_draw_text(ui, 6, y, "Job complete");           /* completed headline */
  y = (int16_t)(y + 16);
  ui_draw_text(ui, 6, y, g_panel.run_name);         /* file name */
  y = (int16_t)(y + 15);
  {
    char t[12], buf[24];
    p_fmt_elapsed(t, sizeof(t), ui->status.sd_elapsed_s);
    snprintf(buf, sizeof(buf), "Time: %s", t);
    ui_draw_text(ui, 6, y, buf);
  }
  y = (int16_t)(y + 15 + 6);
  p_draw_list(ui, g_panel.done_cursor, k_done_labels, P_DONE_COUNT, 15);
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
   - the ack EMITS UNLOCK ($X), not RT reset (owner bench 2026-12-13, finding
     4): mc_reset provably cannot clear STATE_ALARM — grbl's reset loop
     preserves sys.state across aborts and protocol_main_loop re-latches. $X
     is grbl 1.1h's real alarm-lock release (system.c case 'X'). If a physical
     E-stop is held the UI alarm persists by design (status.alarm ORs the
     pin): the banner stays until the pin releases, and $X is then a no-op
     (grbl is not the holder).
   - a fresh assertion after a clear re-arms and re-shows.
   Limits do NOT latch this screen in the bench harness (no motion to stop);
   the status bar's LIM indicator covers them (full-fw latch arrives with grbl). */
static void alarm_on_event(ui_t *ui, const ui_event_t *ev)
{
  if (ev->key == P_KEY_ENTER) {          /* BACK/ENTER = one-key ack */
    ui_action_t a;
    memset(&a, 0, sizeof(a));
    a.kind = UI_ACTION_UNLOCK;           /* $X — see the finding-4 note above */
    ui_emit_action(ui, &a);
    ui->mode  = UI_MODE_MENU;
    ui->dirty = true;
  }
}

static void alarm_draw(ui_t *ui)
{
  /* Red overlay — the fault must be unmistakable at a glance (owner
     2026-12-12). Only the content field goes red; p_draw redraws the grey
     status bar (with its own alarm triangle) on top afterwards, so the page
     label / SD / alarm-bar icon stay readable. */
  ui_draw_rect(ui, 0, UI_PANEL_STATUSBAR_H, UI_PANEL_SCREEN_W - 1,
               UI_PANEL_SCREEN_H - 1, UI_COLOR_RED);

  /* Warning icon in place of the old "!! ALARM !!" (owner 2026-12-12: an icon
     reads cleaner / more professional than repeated "!"). Black triangle with
     the "!" cut out in the field red — high contrast on red. */
  p_warn_icon(ui, (UI_PANEL_SCREEN_W - 36) / 2, UI_PANEL_STATUSBAR_H + 20,
              3, UI_COLOR_BLACK, UI_COLOR_RED);

  /* Minimal text — white is the render seam's only text colour. Cause (centred
     per string at the 6 px/char advance; status.limit_pins is the only cause
     detail the status struct carries), then the ack hint as a footer. */
  /* Cause — name the ACTUAL fault (owner probe-fault report, 2026-12-14). The
     old code fell through to a fixed "e-stop / reset" for EVERY non-limit
     alarm, so a probe failure (grbl STATE_ALARM with the E-stop pin clear)
     read as a false e-stop. Now the e-stop text appears only when the pin is
     really engaged; a limit pin set reads "limit trip"; anything else (probe
     fail, hard-check, ...) reads a neutral "alarm" rather than a guessed
     e-stop. x = centred for each string at the 6 px/char advance. */
  if (ui->status.estop_pressed) {
    ui_draw_text(ui, 22, UI_PANEL_STATUSBAR_H + 72, "e-stop / reset");
  } else if (ui->status.limit_pins) {
    ui_draw_text(ui, 34, UI_PANEL_STATUSBAR_H + 72, "limit trip");
  } else {
    ui_draw_text(ui, 49, UI_PANEL_STATUSBAR_H + 72, "alarm");
  }
  ui_draw_text(ui, 31, UI_PANEL_SCREEN_H - 28, "ENTER = ack");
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
  /* Any key can change g_panel (cursors, step, spindle, settings) — the render
     state the dirty-rect signatures do NOT cover on non-JOG pages. Invalidate
     the non-JOG repaint-skip baseline so the next draw is a full repaint. The
     JOG baseline is deliberately untouched: p_jog_signature already covers
     every JOG render input, and axis-jog keys must keep the cheap DRO fast
     path. */
  p_other_base_valid = false;

  switch (ui->mode) {
    case UI_MODE_STATUS:   status_on_event(ui, ev);   break;
    case UI_MODE_MENU:     menu_on_event(ui, ev);     break;
    case UI_MODE_JOG:      jog_on_event(ui, ev);      break;
    case UI_MODE_PREPARE:  prepare_on_event(ui, ev);  break;
    case UI_MODE_SETTINGS: settings_on_event(ui, ev); break;
    case UI_MODE_FILE:     file_on_event(ui, ev);     break;
    case UI_MODE_RUN:      run_on_event(ui, ev);      break;
    case UI_MODE_CONFIRM:  confirm_on_event(ui, ev);  break;
    case UI_MODE_DONE:     done_on_event(ui, ev);     break;
    case UI_MODE_ALARM:    alarm_on_event(ui, ev);    break;
#if UI_ENABLE_ATC
    case UI_MODE_TOOLS:    tools_on_event(ui, ev);    break;
#endif
    default: break;
  }
}

/* Every non-DRO input to the JOG frame: step size, spindle state, the DRO action
   menu (cursor + whether Clear is available), and the status-bar fields (limit
   pins / alarm / SD). mode is checked separately (must still be JOG). Any change
   in these forces a full repaint, so the partial path can never leave a stale
   widget on screen. */
static uint32_t p_jog_signature(const ui_t *ui)
{
  return ((uint32_t)(g_panel.step_idx       & 0xFu)      )
       | ((uint32_t)(g_panel.spindle_on     & 1u)   <<  4)
       | ((uint32_t)(g_panel.dro_cursor     & 0xFu) <<  5)
       | ((uint32_t)(g_panel.zero_active    & 1u)   <<  9)
       | ((uint32_t)(ui->status.limit_pins  & 0x7u) << 10)
       | ((uint32_t)(ui->status.alarm       & 1u)   << 13)
       | ((uint32_t)(ui->status.sd_inserted & 1u)   << 14);
}

/* Render inputs for the non-JOG repaint skip: the status fields any non-JOG
   page draws — the shared status bar (limit_pins / alarm / sd_inserted) +
   the MENU context tile (homed) + the ALARM overlay cause (estop_pressed) +
   the FILE/RUN screens (sd_mounted / sd_run_state / sd_run_percent). WPos is
   excluded on purpose (only JOG renders it, via its own fast path);
   mpos/wco/mstate/feed/spindle/override are rendered by no page at all.
   g_panel is excluded because it only changes in key handlers (p_on_event
   invalidates the baseline). Any change in these fields forces a full repaint
   — the screen can never go stale. Bit layout (uint32_t, no overflow):
     bits 0..2  : limit_pins (3 bits)
     bit  3     : alarm
     bit  4     : sd_inserted
     bit  5     : homed
     bit  6     : estop_pressed
     bit  7     : sd_mounted
     bits 8..15 : sd_run_state (8 bits, 0..5)
     bits 16..23: sd_run_percent (8 bits, 0..100)
     bits 24..31: sd_elapsed_s (low byte — the RUN screen's counting clock; the
                  coarse 1 s tick forces the repaint, so a low byte is enough) */
static uint32_t p_nonjog_sig(const ui_t *ui)
{
  return ((uint32_t)(ui->status.limit_pins     & 0x7u))
       | ((uint32_t)(ui->status.alarm          & 1u)   <<  3)
       | ((uint32_t)(ui->status.sd_inserted    & 1u)   <<  4)
       | ((uint32_t)(ui->status.homed          & 1u)   <<  5)
       | ((uint32_t)(ui->status.estop_pressed  & 1u)   <<  6)
       | ((uint32_t)(ui->status.sd_mounted     & 1u)   <<  7)
       | ((uint32_t)(ui->status.sd_run_state   & 0xFu) <<  8)
       | ((uint32_t)(ui->status.sd_run_percent & 0x7Fu) << 16)
       | ((ui->status.sd_elapsed_s & 0xFFu) << 24);
}

/* Repaint one DRO axis field: erase the old digits (black, matching the JOG
   body — the text seam draws white glyphs with NO bg cell, ui_gd32.c), then draw
   the new value. Geometry mirrors jog_draw's DRO loop — row `axis` at
   y = STATUSBAR_H + 10 + 16*axis, "X +12.34" (9 cells) at x=6 — with a margin
   that stays inside the 16 px row pitch and clear of the step/spindle row, so no
   stale pixel survives and no neighbouring widget is touched. */
static void p_jog_draw_field(ui_t *ui, uint8_t axis)
{
  int16_t y = (int16_t)(UI_PANEL_STATUSBAR_H + 10 + 16 * axis);
  char v[16], buf[24];
  ui_draw_rect(ui, 6, (uint16_t)(y - 1), 62, (uint16_t)(y + 7), UI_COLOR_BLACK);
  p_fmt_dro(v, sizeof(v), ui->status.wpos[axis]);
  snprintf(buf, sizeof(buf), "%c %s", (char)('X' + axis), v);
  ui_draw_text(ui, 6, y, buf);
}

static void p_draw(ui_t *ui)
{
  /* Dirty-rect DRO fast path (spec 19 §10b-1): in JOG, if a full frame is
     already on-screen and nothing but the DRO changed, repaint only the changed
     axis fields and return — no body fill, no status bar (both provably
     unchanged by the signature check). An untouched axis costs zero SPI. */
  if (ui->mode == UI_MODE_JOG && p_jog_base_valid &&
      p_jog_signature(ui) == p_jog_sig) {
    for (uint8_t axis = 0; axis < UI_AXIS_COUNT; axis++) {
      char v[16];
      p_fmt_dro(v, sizeof(v), ui->status.wpos[axis]);
      if (strcmp(v, p_jog_wpos[axis]) != 0) {
        strcpy(p_jog_wpos[axis], v);
        p_jog_draw_field(ui, axis);
      }
    }
    return;   /* DRO-only update (or no change): everything else is unchanged */
  }

  /* Non-JOG repaint skip (owner 2026-12-14 — MPG on every page): only JOG
     renders WPos. On any other page a jog moves WPos/mpos — nothing this page
     draws — so when the mode + the rendered status inputs (p_nonjog_sig) are
     unchanged since the last full frame, the screen is already correct: skip
     the ~80-100 ms repaint that used to block the idle hook and starve MPG.
     The baseline is invalidated on every key (p_on_event), so any g_panel
     change still forces a full repaint — never a stale screen. */
  if (ui->mode != UI_MODE_JOG && p_other_base_valid &&
      p_other_mode == ui->mode && p_nonjog_sig(ui) == p_other_sig) {
    return;
  }

  switch (ui->mode) {
    case UI_MODE_STATUS:   status_draw(ui);   break;
    case UI_MODE_MENU:     menu_draw(ui);     break;
    case UI_MODE_JOG:      jog_draw(ui);      break;
    case UI_MODE_PREPARE:  prepare_draw(ui);  break;
    case UI_MODE_SETTINGS: settings_draw(ui); break;
    case UI_MODE_FILE:     file_draw(ui);     break;
    case UI_MODE_RUN:      run_draw(ui);      break;
    case UI_MODE_CONFIRM:  confirm_draw(ui);  break;
    case UI_MODE_DONE:     done_draw(ui);     break;
    case UI_MODE_ALARM:    alarm_draw(ui);    break;
#if UI_ENABLE_ATC
    case UI_MODE_TOOLS:    tools_draw(ui);    break;
#endif
    default: break;
  }
  p_draw_statusbar(ui);       /* persistent bar every frame (owner note 3) */

  /* Re-arm the dirty-rect baseline after a full frame: in JOG, snapshot the
     signature + DRO strings so the next WPos-only change takes the DRO fast
     path; on any other page, snapshot the mode + rendered-status signature so
     the next WPos-only change is skipped entirely. Each branch clears the
     other baseline, so a fresh page entry always repaints fully. */
  if (ui->mode == UI_MODE_JOG) {
    p_jog_base_valid = true;
    p_jog_sig        = p_jog_signature(ui);
    for (uint8_t axis = 0; axis < UI_AXIS_COUNT; axis++) {
      p_fmt_dro(p_jog_wpos[axis], sizeof(p_jog_wpos[axis]),
                ui->status.wpos[axis]);
    }
    p_other_base_valid = false;   /* the non-JOG baseline is not in use on JOG */
  } else {
    p_jog_base_valid   = false;
    p_other_base_valid = true;    /* arm the non-JOG repaint-skip baseline */
    p_other_mode       = ui->mode;
    p_other_sig        = p_nonjog_sig(ui);
  }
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

void ui_panel3018_set_files(ui_t *ui, const char *const *names, uint8_t count)
{
  if (count > UI_PANEL_SD_MAX) { count = UI_PANEL_SD_MAX; }
  g_sd_count = count;
  g_panel.file_cursor = 0;
  for (uint8_t i = 0; i < count; i++) {
    if (names != NULL && names[i] != NULL) {
      strncpy(g_sd_files[i], names[i], P_SD_NAME_LEN - 1);
      g_sd_files[i][P_SD_NAME_LEN - 1] = '\0';
    } else {
      g_sd_files[i][0] = '\0';
    }
  }
  /* Clear any entries beyond count (defensive) */
  for (uint8_t i = count; i < UI_PANEL_SD_MAX; i++) {
    g_sd_files[i][0] = '\0';
  }
  if (ui != NULL) {
    ui->dirty = true;
  }
  /* Invalidate the repaint-skip baseline so the next draw is a full repaint */
  p_other_base_valid = false;
}

void ui_panel3018_reset(void)
{
  memset(&g_panel, 0, sizeof(g_panel));
  g_sd_count = 0;
  memset(g_sd_files, 0, sizeof(g_sd_files));
  p_jog_base_valid = false;   /* dirty-rect baseline stale until next full JOG draw */
  g_panel.step_idx   = 1;      /* default 1 mm (k_steps_mm[1]) */
  g_panel.spindle_cw = true;   /* default CW */
  g_panel.settings.jog_feed_mm_min     = 1000.0f;
  g_panel.settings.spindle_rpm         = 1000;
  g_panel.settings.probe_feed_mm_min   = 50.0f;
  /* Probe Ht = a post-probe MATH offset ONLY (owner 2026-12-14: measured
     pad Z + Probe Ht = spoilboard/bed height; Z-Rise Ht is then subtracted
     for the clamps/fixtures the work is attached to — math not implemented
     yet). It does NOT limit or gate the probe motion: the PREPARE probe
     emits a fixed stock-parity descent (P_PROBE_TRAVEL_MM, spec 18 §3.2
     "G21 G91 G38.2 Z-50 F<feed>"). Default 1 mm matches the stock settings
     page ("Probe Ht: 1", spec 19 bench notes). */
  g_panel.settings.probe_tool_height_mm = 1.0f;
  g_panel.settings.z_rise_height_mm    = 5.0f;
}
