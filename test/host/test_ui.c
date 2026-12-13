/*
  test_ui.c — host unit test for the panel UI (spec 19).

  Drives the PURE UI core + the concrete 3018 panel board module with mock
  render + action seams (no hardware): mode transitions, the DRO keymap's
  action emissions (step cycle / Zero / Clear / Spindle / Back), menu + prepare
  navigation, settings adjustment, and status-bar / DRO rendering. Verifies
  behavior (transitions + emitted actions), not internal cursors. Mirrors the
  test_keypad / test_st7735 recording-mock pattern.

  Part of open-genmitsu. GPLv3.
*/
#include <stdio.h>
#include <string.h>
#include "ui.h"
#include "ui_panel3018.h"

/* ---- mock render: counts draws + concatenates every string into a dump ----
   Rects also record their CORNER geometry (x0,y0,x1,y1,color): bench
   2026-12-12 — a (x,y,w,h) call into the corner-based ui_draw_rect made
   degenerate rects that a count-only mock could not see. */
#define MOCK_RECT_MAX 512
static uint16_t g_rects[MOCK_RECT_MAX][5];
static int  g_rect_count = 0;
static int  g_text_count = 0;
static char g_text_dump[1024];

static void mock_fill_rect(void *user, uint16_t x0, uint16_t y0,
                           uint16_t x1, uint16_t y1, uint16_t color)
{
  (void)user;
  if (g_rect_count < MOCK_RECT_MAX) {
    g_rects[g_rect_count][0] = x0;
    g_rects[g_rect_count][1] = y0;
    g_rects[g_rect_count][2] = x1;
    g_rects[g_rect_count][3] = y1;
    g_rects[g_rect_count][4] = color;
  }
  g_rect_count++;
}

static void mock_text(void *user, int16_t x, int16_t y, const char *s)
{
  (void)user; (void)x; (void)y;
  g_text_count++;
  if (s != NULL) {
    strncat(g_text_dump, s, sizeof(g_text_dump) - strlen(g_text_dump) - 1);
    strncat(g_text_dump, "|", sizeof(g_text_dump) - strlen(g_text_dump) - 1);
  }
}

/* ---- mock action: records emitted actions (copies gcode) ---- */
typedef struct {
  ui_action_kind_t kind;
  ui_axis_t axis;
  int sign;
  float dist_mm;
  uint8_t zero_axes;
  ui_setting_id_t setting_id;
  float setting_value;
  bool spindle_on;
  char gcode[48];
} rec_action_t;

static rec_action_t g_recs[32];
static int g_nrec;

static void mock_action(void *user, const ui_action_t *a)
{
  (void)user;
  if (g_nrec >= (int)(sizeof(g_recs) / sizeof(g_recs[0]))) {
    return;
  }
  rec_action_t *r = &g_recs[g_nrec++];
  memset(r, 0, sizeof(*r));
  r->kind          = a->kind;
  r->axis          = a->axis;
  r->sign          = a->sign;
  r->dist_mm       = a->dist_mm;
  r->zero_axes     = a->zero_axes;
  r->setting_id    = a->setting_id;
  r->setting_value = a->setting_value;
  r->spindle_on    = a->spindle_on;
  if (a->gcode != NULL) {
    strncpy(r->gcode, a->gcode, sizeof(r->gcode) - 1);
  }
}

/* ---- helpers ---- */
static int g_checks = 0, g_fail = 0;
static void check(bool ok, const char *what)
{
  g_checks++;
  if (ok) {
    printf("  ok:   %s\n", what);
  } else {
    printf("  FAIL: %s\n", what);
    g_fail++;
  }
}

static void press(ui_t *ui, key_id_t k)
{
  ui_event_t ev;
  ev.type = UI_EVT_KEY;
  ev.key  = k;
  ui_push_event(ui, &ev);
}

static ui_t g_ui;

/* Fresh UI: init the core, bind the 3018 panel board module, reset mocks. */
static void fresh_ui(void)
{
  ui_render_t render;
  render.fill_rect = mock_fill_rect;
  render.text      = mock_text;
  render.user      = NULL;
  ui_init(&g_ui, &render, mock_action, NULL);
  ui_panel3018_bind(&g_ui);
  g_rect_count = 0;
  g_text_count = 0;
  g_text_dump[0] = '\0';
  g_nrec = 0;
  memset(g_recs, 0, sizeof(g_recs));
}

int main(void)
{
  printf("== panel UI state machine (host) ==\n");

  /* ---- STATUS -> MENU ---- */
  fresh_ui();
  check(ui_mode(&g_ui) == UI_MODE_STATUS, "init -> STATUS");
  press(&g_ui, KEY_SELECT);
  check(ui_mode(&g_ui) == UI_MODE_MENU, "STATUS + SELECT -> MENU");

  /* ---- MENU: cursor starts on Jog(0); SELECT -> Prepare(1); ENTER -> PREPARE ---- */
  press(&g_ui, KEY_SELECT);            /* Jog -> Prepare */
  press(&g_ui, KEY_BACK);              /* ENTER on Prepare -> PREPARE */
  check(ui_mode(&g_ui) == UI_MODE_PREPARE, "MENU SELECT+ENTER(Prepare) -> PREPARE");

  /* ---- PREPARE: cursor on Spindle(0); to Home(2) then activate -> GCODE $H ---- */
  press(&g_ui, KEY_SELECT);            /* Spindle -> Probe */
  press(&g_ui, KEY_SELECT);            /* Probe -> Home */
  press(&g_ui, KEY_BACK);              /* ENTER on Home */
  check(g_nrec >= 1 && g_recs[g_nrec-1].kind == UI_ACTION_GCODE &&
        strcmp(g_recs[g_nrec-1].gcode, "$H") == 0,
        "PREPARE Home -> GCODE $H");

  /* ---- PREPARE: Zero>XY(3) -> ZERO with XY mask only ---- */
  press(&g_ui, KEY_SELECT);            /* Home -> Zero>XY */
  press(&g_ui, KEY_BACK);              /* ENTER */
  check(g_nrec >= 1 && g_recs[g_nrec-1].kind == UI_ACTION_ZERO &&
        g_recs[g_nrec-1].zero_axes == (UI_ZERO_AXIS_X | UI_ZERO_AXIS_Y),
        "PREPARE Zero>XY -> ZERO (XY mask)");

  /* ---- PREPARE Back(7) -> MENU (from Zero>XY(3): 4 SELECTs reach Back) ---- */
  press(&g_ui, KEY_SELECT); press(&g_ui, KEY_SELECT);
  press(&g_ui, KEY_SELECT); press(&g_ui, KEY_SELECT);
  press(&g_ui, KEY_BACK);              /* ENTER on Back -> MENU */
  check(ui_mode(&g_ui) == UI_MODE_MENU, "PREPARE Back -> MENU");

  /* ---- MENU: cursor on Prepare(1); wrap to Jog(0) then ENTER -> JOG.
     The hub has no Back item anymore (owner 2026-12-12 round 3: it led to a
     dead-end splash page), so Set wraps straight to Jog. ---- */
  press(&g_ui, KEY_SELECT);            /* Prepare -> Set */
  press(&g_ui, KEY_SELECT);            /* Set -> Jog (wrap) */
  press(&g_ui, KEY_BACK);              /* ENTER on Jog -> JOG */
  check(ui_mode(&g_ui) == UI_MODE_JOG, "MENU wrap to Jog + ENTER -> JOG");

  /* ---- JOG: key release (KEY_NONE) is ignored — no spurious action ---- */
  int nrec_before = g_nrec;
  press(&g_ui, KEY_NONE);
  check(g_nrec == nrec_before, "JOG: KEY_NONE release emits no action");

  /* ---- JOG: axis key jogs with the default step (1.0 mm) ---- */
  press(&g_ui, KEY_X_PLUS);
  check(g_nrec >= 1 && g_recs[g_nrec-1].kind == UI_ACTION_JOG &&
        g_recs[g_nrec-1].axis == UI_AXIS_X && g_recs[g_nrec-1].sign == +1 &&
        g_recs[g_nrec-1].dist_mm == 1.0f,
        "JOG X+ -> JOG (X, +1, 1.0mm default step)");

  /* ---- JOG: STEP cycles the step size (1.0 -> 10.0) ---- */
  press(&g_ui, KEY_STEP);              /* step_idx 1 -> 2 (10 mm) */
  press(&g_ui, KEY_X_PLUS);
  check(g_nrec >= 1 && g_recs[g_nrec-1].kind == UI_ACTION_JOG &&
        g_recs[g_nrec-1].dist_mm == 10.0f,
        "JOG STEP then X+ -> dist 10.0mm");

  /* ---- JOG DRO: cursor on Zero(0); ENTER -> ZERO (all axes) ---- */
  press(&g_ui, KEY_BACK);              /* ENTER on Zero */
  check(g_nrec >= 1 && g_recs[g_nrec-1].kind == UI_ACTION_ZERO &&
        g_recs[g_nrec-1].zero_axes == UI_ZERO_ALL,
        "JOG ENTER(Zero) -> ZERO (all axes)");

  /* ---- SELECT now lands on Clear (available); ENTER -> ZERO_CLEAR ---- */
  press(&g_ui, KEY_SELECT);            /* Zero -> Clear */
  press(&g_ui, KEY_BACK);              /* ENTER on Clear */
  check(g_nrec >= 1 && g_recs[g_nrec-1].kind == UI_ACTION_ZERO_CLEAR,
        "JOG SELECT+ENTER(Clear) -> ZERO_CLEAR");

  /* ---- SELECT skips Clear (gone) -> Spindle; ENTER -> SPINDLE on ---- */
  press(&g_ui, KEY_SELECT);            /* -> Spindle (Clear skipped) */
  press(&g_ui, KEY_BACK);              /* ENTER */
  check(g_nrec >= 1 && g_recs[g_nrec-1].kind == UI_ACTION_SPINDLE &&
        g_recs[g_nrec-1].spindle_on == true,
        "JOG SELECT+ENTER(Spindle) -> SPINDLE on");

  /* ---- SELECT -> Back; ENTER -> MENU ---- */
  press(&g_ui, KEY_SELECT);            /* Spindle -> Back */
  press(&g_ui, KEY_BACK);              /* ENTER on Back */
  check(ui_mode(&g_ui) == UI_MODE_MENU, "JOG SELECT+ENTER(Back) -> MENU");

  /* ---- MENU: cursor on Jog(0); to Settings(2) then ENTER -> SETTINGS ---- */
  press(&g_ui, KEY_SELECT);            /* Jog -> Prepare */
  press(&g_ui, KEY_SELECT);            /* Prepare -> Settings */
  press(&g_ui, KEY_BACK);              /* ENTER on Settings -> SETTINGS */
  check(ui_mode(&g_ui) == UI_MODE_SETTINGS, "MENU SELECT+ENTER(Settings) -> SETTINGS");

  /* ---- SETTINGS: cursor on Jog Feed(0); X+ -> SETTINGS 1100 (1000+100) ---- */
  press(&g_ui, KEY_X_PLUS);
  check(g_nrec >= 1 && g_recs[g_nrec-1].kind == UI_ACTION_SETTINGS &&
        g_recs[g_nrec-1].setting_id == UI_SETTING_JOG_FEED &&
        g_recs[g_nrec-1].setting_value == 1100.0f,
        "SETTINGS X+ (Jog Feed) -> SETTINGS 1100");
  /* Values render beside each item (stock parity — owner bench 2026-12-12).
     Regression: newlib-nano silently drops %f output, so the values were
     invisible — numeric text now goes through the integer-only
     p_fmt_fixed/p_fmt_dro (see ui_panel3018.c). */
  g_text_count = 0; g_text_dump[0] = '\0';
  ui_draw(&g_ui);
  check(strstr(g_text_dump, "Jog Feed: 1100") != NULL,
        "settings row shows label + live value");
  check(strstr(g_text_dump, "Spindle: 1000") != NULL,
        "settings row shows the default rpm value");
  check(strstr(g_text_dump, "Probe Ht: 0") != NULL,
        "step-1 fields show no decimals (precision matches the step)");
  /* Probe Ht (step 1): X+ -> "Probe Ht: 1", never "1.000" (owner 2026-12-12:
     displayed precision must not exceed what the X± step can produce) */
  press(&g_ui, KEY_SELECT);            /* cursor 0 -> 1 (Spindle)  */
  press(&g_ui, KEY_SELECT);            /* 1 -> 2 (Probe Feed)      */
  press(&g_ui, KEY_SELECT);            /* 2 -> 3 (Probe Ht)        */
  press(&g_ui, KEY_X_PLUS);            /* 0 + step(1) = 1          */
  g_text_count = 0; g_text_dump[0] = '\0';
  ui_draw(&g_ui);
  check(strstr(g_text_dump, "Probe Ht: 1|") != NULL,
        "Probe Ht after X+ shows the integer value");
  check(strstr(g_text_dump, "Probe Ht: 1.000") == NULL,
        "Probe Ht never shows step-exceeding decimals");

  /* ---- Rendering: DRO shows axes; status bar shows page + SD ---- */
  fresh_ui();
  press(&g_ui, KEY_SELECT);            /* STATUS -> MENU */
  press(&g_ui, KEY_BACK);              /* MENU ENTER on Jog -> JOG */
  ui_status_t st;
  memset(&st, 0, sizeof(st));
  st.mstate = UI_MSTATE_JOG;
  st.wpos[UI_AXIS_X] = 1.5f;
  st.wpos[UI_AXIS_Y] = 2.5f;
  st.wpos[UI_AXIS_Z] = -12.5f;
  st.sd_inserted = true;
  ui_set_status(&g_ui, &st);
  g_rect_count = 0; g_text_count = 0; g_text_dump[0] = '\0';
  ui_draw(&g_ui);
  check(g_text_count > 0, "draw emits text");
  check(g_rect_count > 0, "draw emits rects (bg + status bar)");
  check(strstr(g_text_dump, "X") != NULL && strstr(g_text_dump, "Y") != NULL &&
        strstr(g_text_dump, "Z") != NULL,
        "DRO shows all three axes");
  check(strstr(g_text_dump, "+1.50") != NULL, "DRO shows the X delta value");
  check(strstr(g_text_dump, "-12.50") != NULL,
        "DRO shows negative values (sign)");
  check(strstr(g_text_dump, "Step 1|") != NULL,
        "jog Step shows the step without excess decimals (Step 1, not 1.0)");
  check(strstr(g_text_dump, "Jog") != NULL, "status bar shows page (Jog)");
  check(strstr(g_text_dump, "SD") != NULL, "status bar shows SD inserted");

  /* ---- Boot splash (owner 2026-12-12): STATUS auto-advances to MENU on the
     tick budget — no key press needed at boot ---- */
  fresh_ui();
  ui_event_t tev;
  tev.type = UI_EVT_TICK;
  tev.key  = KEY_NONE;
  check(ui_mode(&g_ui) == UI_MODE_STATUS, "boot -> STATUS (splash)");
  for (int t = 0; t < (int)UI_PANEL3018_SPLASH_TICKS - 1; t++) {
    ui_push_event(&g_ui, &tev);
  }
  check(ui_mode(&g_ui) == UI_MODE_STATUS, "splash holds before its tick budget");
  ui_push_event(&g_ui, &tev);
  check(ui_mode(&g_ui) == UI_MODE_MENU, "splash auto-advances to MENU on budget");

  /* ---- MENU is the root hub (no Back item): after the auto-advance, ticks
     never bounce the UI back to the boot-only splash ---- */
  for (int t = 0; t < (int)UI_PANEL3018_SPLASH_TICKS + 4; t++) {
    ui_push_event(&g_ui, &tev);
  }
  check(ui_mode(&g_ui) == UI_MODE_MENU, "post-splash ticks stay in MENU (root hub)");

  /* ---- ALARM (round 4, revised 4b — owner: auto-appear/auto-clear + an ack
     dismissal that HOLDS): a new status.alarm assertion forces the ALARM
     screen from any mode on the next tick; the state dropping clears it
     automatically (no key); ENTER = ack dismisses and the dismissal holds for
     the current assertion (no re-latch — that is what made round 4 intrusive
     with the E-stop pin stuck pressed on USB-only supply); a fresh assertion
     after a clear re-arms + re-shows ---- */
  fresh_ui();
  press(&g_ui, KEY_SELECT);            /* STATUS -> MENU */
  memset(&st, 0, sizeof(st));
  st.sd_inserted = true;
  st.alarm       = true;               /* E-stop pressed */
  ui_set_status(&g_ui, &st);
  ui_push_event(&g_ui, &tev);
  check(ui_mode(&g_ui) == UI_MODE_ALARM, "alarm assert -> ALARM screen (auto)");
  press(&g_ui, KEY_BACK);              /* one-key ack */
  check(g_nrec >= 1 && g_recs[g_nrec-1].kind == UI_ACTION_REALTIME,
        "ALARM ack emits REALTIME reset");
  check(ui_mode(&g_ui) == UI_MODE_MENU, "ALARM ack -> MENU");
  ui_push_event(&g_ui, &tev);          /* alarm still up: the ack must HOLD */
  ui_push_event(&g_ui, &tev);
  check(ui_mode(&g_ui) == UI_MODE_MENU, "ack holds — no re-latch while asserted");
  /* auto-clear: the state dropping clears the screen with no key at all */
  st.alarm = false;
  ui_set_status(&g_ui, &st);
  ui_push_event(&g_ui, &tev);
  check(ui_mode(&g_ui) == UI_MODE_MENU, "state cleared while acked -> stays MENU");
  /* fresh assertion re-arms + re-shows */
  st.alarm = true;
  ui_set_status(&g_ui, &st);
  ui_push_event(&g_ui, &tev);
  check(ui_mode(&g_ui) == UI_MODE_ALARM, "fresh assertion re-arms + re-shows");
  /* auto-clear with no ack: assert -> ALARM, drop -> MENU by itself */
  st.alarm = false;
  ui_set_status(&g_ui, &st);
  ui_push_event(&g_ui, &tev);
  check(ui_mode(&g_ui) == UI_MODE_MENU, "state cleared -> screen clears (auto)");
  /* the alarm overrides the boot splash too (safety first) */
  fresh_ui();
  memset(&st, 0, sizeof(st));
  st.alarm = true;
  ui_set_status(&g_ui, &st);
  for (int t = 0; t < (int)UI_PANEL3018_SPLASH_TICKS + 2; t++) {
    ui_push_event(&g_ui, &tev);
  }
  check(ui_mode(&g_ui) == UI_MODE_ALARM, "alarm overrides the boot splash");
  /* ---- Red alarm triangle + the safety invariant (owner 2026-12-12:
     dismissing the banner is NOT clearing the alarm). While status.alarm is
     up: (a) the status bar keeps warning (triangle = rects, so count them —
     the alarm frame draws more than the quiet frame), and (b) the action seam
     emits NO motion/energizing intent — the fault must actually clear first.
     Recovery channels stay open (the ack's REALTIME reset above is the proof). ---- */
  fresh_ui();
  press(&g_ui, KEY_SELECT);            /* STATUS -> MENU */
  memset(&st, 0, sizeof(st));
  ui_set_status(&g_ui, &st);
  g_rect_count = 0;
  ui_draw(&g_ui);
  int rects_quiet = g_rect_count;
  st.alarm = true;
  ui_set_status(&g_ui, &st);
  g_rect_count = 0;
  ui_draw(&g_ui);                      /* still MENU (no tick): bar + triangle */
  check(g_rect_count > rects_quiet, "alarm state draws the status-bar triangle");
  /* Geometry regression (bench 2026-12-12): the first triangle draft passed
     (dx,dy,w,h) to the corner-based ui_draw_rect -> degenerate rects
     (x1<x0) -> the icon never appeared on hardware. Assert real geometry:
     every rect valid, and the triangle's red bands exist in the status bar. */
  int reds_in_bar = 0;
  int all_valid   = 1;
  for (int i = 0; i < g_rect_count && i < MOCK_RECT_MAX; i++) {
    if (g_rects[i][2] < g_rects[i][0] || g_rects[i][3] < g_rects[i][1]) {
      all_valid = 0;
    }
    if (g_rects[i][4] == UI_COLOR_RED &&
        g_rects[i][3] < UI_PANEL_STATUSBAR_H) {
      reds_in_bar++;
    }
  }
  check(all_valid, "all rects have valid corner geometry (x1>=x0, y1>=y0)");
  check(reds_in_bar >= 6, "alarm triangle: >=6 red bands inside the status bar");
  /* ack-dismiss the banner, walk into JOG with the fault still live: the jog
     and spindle keys must emit NOTHING until the fault actually clears */
  ui_push_event(&g_ui, &tev);          /* rising edge -> ALARM screen */
  press(&g_ui, KEY_BACK);              /* ack -> banner dismissed */
  check(ui_mode(&g_ui) == UI_MODE_MENU, "ack dismisses the banner (fault live)");
  press(&g_ui, KEY_BACK);              /* BACK/ENTER confirms -> JOG mode */
  check(ui_mode(&g_ui) == UI_MODE_JOG, "MENU -> JOG with the fault still live");
  int n = g_nrec;
  press(&g_ui, KEY_X_PLUS);
  check(g_nrec == n, "jog key emits NOTHING while the fault is live");
  /* (SPINDLE/GCODE kinds take the identical chokepoint switch in
     ui_emit_action — the JOG proof covers the mechanism; the DRO-cursor
     spindle dance would only add cursor-order coupling.) */
  /* the fault clears -> the same keys work again */
  st.alarm = false;
  ui_set_status(&g_ui, &st);
  ui_push_event(&g_ui, &tev);          /* falling edge; mode is JOG -> stays */
  check(ui_mode(&g_ui) == UI_MODE_JOG, "fault cleared while in JOG -> stays");
  press(&g_ui, KEY_X_PLUS);
  check(g_nrec == n + 1 && g_recs[g_nrec - 1].kind == UI_ACTION_JOG,
        "jog key works again once the fault clears");
  /* recovery is never gated: the ALARM-screen ack's REALTIME reset still
     emits while status.alarm is up (covered by "ALARM ack emits REALTIME
     reset" above — asserted here once more via a fresh assertion) */
  st.alarm = true;
  ui_set_status(&g_ui, &st);
  ui_push_event(&g_ui, &tev);          /* rising edge -> ALARM screen */
  g_nrec = 0;
  press(&g_ui, KEY_BACK);              /* ack */
  check(g_nrec == 1 && g_recs[0].kind == UI_ACTION_REALTIME,
        "REALTIME reset not gated by the alarm");
  /* status bar LIM indicator while a limit pin is tripped (active-high) */
  fresh_ui();
  press(&g_ui, KEY_SELECT);            /* STATUS -> MENU */
  memset(&st, 0, sizeof(st));
  st.limit_pins = (uint8_t)(1u << UI_AXIS_X);
  ui_set_status(&g_ui, &st);
  g_text_dump[0] = '\0';
  ui_draw(&g_ui);
  check(strstr(g_text_dump, "LIM") != NULL, "status bar shows LIM when tripped");

  /* ---- MENU renders the icon grid: every hub label is present, and the
     dead-end "Back" item is gone ---- */
  fresh_ui();
  press(&g_ui, KEY_SELECT);            /* STATUS -> MENU */
  g_text_dump[0] = '\0';
  ui_draw(&g_ui);
  check(strstr(g_text_dump, "Jog")  != NULL &&
        strstr(g_text_dump, "Prep") != NULL &&
        strstr(g_text_dump, "Set")  != NULL,
        "MENU grid shows all hub labels");
  check(strstr(g_text_dump, "Back") == NULL,
        "MENU has no Back item (root hub)");

  printf("-- %d/%d checks passed --\n", g_checks - g_fail, g_checks);
  return g_fail ? 1 : 0;
}
