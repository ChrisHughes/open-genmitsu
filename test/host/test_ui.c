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
  char sd_name[12];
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
  if (a->sd_name != NULL) {
    strncpy(r->sd_name, a->sd_name, sizeof(r->sd_name) - 1);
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
     dead-end splash page), so the wrap now runs Set -> Home -> Jog. ---- */
  press(&g_ui, KEY_SELECT);            /* Prepare -> Set */
  press(&g_ui, KEY_SELECT);            /* Set -> Home */
  press(&g_ui, KEY_SELECT);            /* Home -> Jog (wrap) */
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
  check(strstr(g_text_dump, "Probe Ht: 1") != NULL,
        "step-1 fields show no decimals (precision matches the step)");
  /* Probe Ht (step 1, default 1): X+ -> "Probe Ht: 2", never "2.000"
     (owner 2026-12-12: displayed precision must not exceed what the X±
     step can produce) */
  press(&g_ui, KEY_SELECT);            /* cursor 0 -> 1 (Spindle)  */
  press(&g_ui, KEY_SELECT);            /* 1 -> 2 (Probe Feed)      */
  press(&g_ui, KEY_SELECT);            /* 2 -> 3 (Probe Ht)        */
  press(&g_ui, KEY_X_PLUS);            /* 1 + step(1) = 2          */
  g_text_count = 0; g_text_dump[0] = '\0';
  ui_draw(&g_ui);
  check(strstr(g_text_dump, "Probe Ht: 2|") != NULL,
        "Probe Ht after X+ shows the integer value");
  check(strstr(g_text_dump, "Probe Ht: 2.000") == NULL,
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
  check(g_nrec >= 1 && g_recs[g_nrec-1].kind == UI_ACTION_UNLOCK,
        "ALARM ack emits UNLOCK ($X — the real alarm-lock release, finding 4)");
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
  /* ---- Alarm cause text (owner probe fault, 2026-12-14): the overlay must
     name the ACTUAL cause, never a guessed e-stop. A grbl alarm with the E-stop
     pin clear and no limit (e.g. a probe failure) shows a neutral cause; a real
     e-stop (pin engaged) shows "e-stop / reset". ---- */
  fresh_ui();
  press(&g_ui, KEY_SELECT);            /* STATUS -> MENU */
  memset(&st, 0, sizeof(st));
  st.alarm         = true;             /* grbl alarm (probe fail / hard-check) */
  st.estop_pressed = false;
  st.limit_pins    = 0;
  ui_set_status(&g_ui, &st);
  ui_push_event(&g_ui, &tev);          /* tick -> ALARM screen */
  check(ui_mode(&g_ui) == UI_MODE_ALARM, "grbl alarm -> ALARM screen");
  g_text_count = 0; g_text_dump[0] = '\0';
  ui_draw(&g_ui);
  check(strstr(g_text_dump, "e-stop") == NULL,
        "non-e-stop alarm does NOT claim e-stop (probe-fault fix)");
  /* a real e-stop (pin engaged) still reads e-stop */
  st.estop_pressed = true;
  ui_set_status(&g_ui, &st);
  g_text_count = 0; g_text_dump[0] = '\0';
  ui_draw(&g_ui);
  check(strstr(g_text_dump, "e-stop") != NULL,
        "e-stop pin engaged -> overlay shows e-stop");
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
     Recovery channels stay open (the ack's UNLOCK emission above is the
     proof). ---- */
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
  /* recovery is never gated: the ALARM-screen ack (UNLOCK/$X — owner bench
     2026-12-13 finding 4 replaced the old RT-reset ack, which provably could
     not clear the alarm) still emits while status.alarm is up — asserted here
     once more via a fresh assertion */
  st.alarm = true;
  ui_set_status(&g_ui, &st);
  ui_push_event(&g_ui, &tev);          /* rising edge -> ALARM screen */
  g_nrec = 0;
  press(&g_ui, KEY_BACK);              /* ack */
  check(g_nrec == 1 && g_recs[0].kind == UI_ACTION_UNLOCK,
        "ALARM ack (UNLOCK) not gated by the alarm");
  /* UNLOCK is the recovery path itself (owner 2026-12-12): it must pass the
     alarm gate even while the fault is live. SAFETY NOTE: this emits $X, which
     clears grbl's lock — but the panel's MOTION gating is what honors the
     physical E-stop (the adapter ORs the E-stop pin into status.alarm), so
     unlock can never enable jog/MPG while the E-stop is depressed. */
  {
    ui_action_t ua;
    memset(&ua, 0, sizeof(ua));
    ua.kind = UI_ACTION_UNLOCK;
    g_nrec = 0;
    ui_emit_action(&g_ui, &ua);
    check(g_nrec == 1 && g_recs[0].kind == UI_ACTION_UNLOCK,
          "UNLOCK not gated by the alarm (recovery path)");
  }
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
        strstr(g_text_dump, "Set")  != NULL &&
        strstr(g_text_dump, "Home") != NULL,
        "MENU grid shows all hub labels (incl. Home)");
  check(strstr(g_text_dump, "Back") == NULL,
        "MENU has no Back item (root hub)");
  /* Unlock is context-dependent (owner 2026-12-12): hidden while unlocked,
     appears in the grid while the machine is locked (status.alarm). Drawn
     without a tick, so the mode stays MENU and menu_draw's visible-count
     logic is what's under test. */
  check(strstr(g_text_dump, "Unlock") == NULL,
        "MENU hides Unlock while unlocked");
  {
    ui_status_t lst;
    memset(&lst, 0, sizeof(lst));
    lst.alarm = true;
    ui_set_status(&g_ui, &lst);
    g_text_dump[0] = '\0';
    ui_draw(&g_ui);
    check(strstr(g_text_dump, "Unlock") != NULL,
          "MENU shows Unlock while locked");
  }

  /* ---- Dynamic 4th hub tile (owner 2026-12-13; homed->Start 2026-12-14):
     the context tile (index 3) shows the machine's most likely next action,
     driven by status:
       locked       -> Unlock ($X)   [label covered above]
       not homed    -> Home   ($H)
       homed        -> Start  (SD browser; SD *detection* is a P3 seam, so the
                              tile no longer gates on sd_inserted)
     Cursor starts on Jog(0); 3 SELECTs reach the context tile, ENTER
     activates it. Key events are processed synchronously (ui_push_event ->
     on_event) and the alarm banner only auto-appears on a TICK, so these run
     without a tick and stay in MENU. ---- */
  /* (a) not homed, unlocked -> context = Home; activation emits HOME. */
  fresh_ui();
  press(&g_ui, KEY_SELECT);            /* STATUS -> MENU (cursor Jog) */
  {
    ui_status_t cs;
    memset(&cs, 0, sizeof(cs));        /* alarm=0, homed=0, sd=0 */
    ui_set_status(&g_ui, &cs);
    press(&g_ui, KEY_SELECT);          /* -> Prep    */
    press(&g_ui, KEY_SELECT);          /* -> Set     */
    press(&g_ui, KEY_SELECT);          /* -> Context */
    g_nrec = 0;
    press(&g_ui, KEY_BACK);            /* ENTER on Context */
    check(g_nrec == 1 && g_recs[0].kind == UI_ACTION_HOME,
          "context tile (not homed) emits HOME");
    check(ui_mode(&g_ui) == UI_MODE_MENU, "context HOME stays on MENU");
  }
  /* (b) homed + SD inserted -> context = Start; activation opens the SD
         browser (P3 stub). */
  fresh_ui();
  press(&g_ui, KEY_SELECT);            /* STATUS -> MENU */
  {
    ui_status_t cs;
    memset(&cs, 0, sizeof(cs));
    cs.homed       = true;
    cs.sd_inserted = true;
    ui_set_status(&g_ui, &cs);
    g_text_dump[0] = '\0';
    ui_draw(&g_ui);
    check(strstr(g_text_dump, "Start") != NULL,
          "context tile (homed + SD) shows Start");
    press(&g_ui, KEY_SELECT);          /* -> Prep */
    press(&g_ui, KEY_SELECT);          /* -> Set  */
    press(&g_ui, KEY_SELECT);          /* -> Context */
    press(&g_ui, KEY_BACK);            /* ENTER on Context */
    check(ui_mode(&g_ui) == UI_MODE_FILE,
          "context tile (homed + SD) opens SD browser");
  }
  /* (c) homed, NO SD -> context is Home (owner 2026-12-15 priority spec: SD
         browse requires a card present; with no card the useful action is
         re-home). Activation emits HOME, stays on MENU. */
  fresh_ui();
  press(&g_ui, KEY_SELECT);            /* STATUS -> MENU */
  {
    ui_status_t cs;
    memset(&cs, 0, sizeof(cs));
    cs.homed = true;                   /* no card -> context tile = Home */
    ui_set_status(&g_ui, &cs);
    g_text_dump[0] = '\0';
    ui_draw(&g_ui);
    check(strstr(g_text_dump, "Home") != NULL,
          "context tile (homed, no SD) shows Home");
    check(strstr(g_text_dump, "Start") == NULL,
          "context tile (homed, no SD) does not show Start");
    press(&g_ui, KEY_SELECT);          /* -> Prep */
    press(&g_ui, KEY_SELECT);          /* -> Set  */
    press(&g_ui, KEY_SELECT);          /* -> Context */
    g_nrec = 0;
    press(&g_ui, KEY_BACK);            /* ENTER on Context */
    check(g_nrec == 1 && g_recs[0].kind == UI_ACTION_HOME,
          "context tile (homed, no SD) emits HOME");
    check(ui_mode(&g_ui) == UI_MODE_MENU,
          "context tile (homed, no SD) stays on MENU");
  }

  /* ---- PREPARE Home item is context-aware (owner 2026-12-14, mirrors the
     MENU hub context tile above): homed -> "SD Card" (opens the SD browser);
     not homed -> "Home" (emits $H, covered in the PREPARE block near the top).
     Here: homed, so the Home slot must offer SD card use, not sit on Home. ---- */
  fresh_ui();
  press(&g_ui, KEY_SELECT);            /* STATUS -> MENU (cursor Jog) */
  {
    ui_status_t cs;
    memset(&cs, 0, sizeof(cs));
    cs.homed       = true;
    cs.sd_inserted = true;             /* homed + SD -> Home slot offers SD Card */
    ui_set_status(&g_ui, &cs);
    press(&g_ui, KEY_SELECT);          /* Jog -> Prepare */
    press(&g_ui, KEY_BACK);            /* ENTER on Prepare -> PREPARE (cursor Spindle) */
    press(&g_ui, KEY_SELECT);          /* Spindle -> Probe */
    press(&g_ui, KEY_SELECT);          /* Probe -> Home */
    g_text_dump[0] = '\0';
    ui_draw(&g_ui);
    check(strstr(g_text_dump, "SD Card") != NULL,
          "PREPARE (homed): Home item shows SD Card");
    g_nrec = 0;
    press(&g_ui, KEY_BACK);            /* ENTER on Home/SD Card */
    check(ui_mode(&g_ui) == UI_MODE_FILE,
          "PREPARE (homed): SD Card item opens SD browser");
    check(g_nrec == 0,
          "PREPARE (homed): SD Card item emits no motion");
  }

  /* ---- Boot splash shows the firmware version (owner 2026-12-12 QoL) ---- */
  fresh_ui();                          /* -> STATUS (splash) */
  g_text_count = 0; g_text_dump[0] = '\0';
  ui_draw(&g_ui);
  check(strstr(g_text_dump, "open-genmitsu") != NULL,
        "boot splash shows the project name");
  check(strstr(g_text_dump, FW_VERSION) != NULL,
        "boot splash shows the firmware version");

  /* ---- ALARM overlay redesign (owner 2026-12-12): red content field + a
     warning icon replacing the old "!! ALARM !!" headline. Verify the field
     goes red (full-width red rect), the cause + ack text render, and the old
     repeated-"!" headline is gone. ---- */
  fresh_ui();
  press(&g_ui, KEY_SELECT);            /* STATUS -> MENU */
  memset(&st, 0, sizeof(st));
  st.alarm = true;
  st.estop_pressed = true;   /* real e-stop -> the "e-stop / reset" cause line */
  ui_set_status(&g_ui, &st);
  ui_push_event(&g_ui, &tev);          /* tick -> alarm edge -> ALARM mode */
  check(ui_mode(&g_ui) == UI_MODE_ALARM, "alarm overlay: enters ALARM mode");
  g_rect_count = 0; g_text_count = 0; g_text_dump[0] = '\0';
  ui_draw(&g_ui);
  int red_field = 0;
  for (int i = 0; i < g_rect_count && i < MOCK_RECT_MAX; i++) {
    if (g_rects[i][4] == UI_COLOR_RED && g_rects[i][0] == 0 &&
        g_rects[i][2] == (uint16_t)(UI_PANEL_SCREEN_W - 1)) {
      red_field = 1;
      break;
    }
  }
  check(red_field, "alarm overlay: red full-width content field");
  check(strstr(g_text_dump, "e-stop / reset") != NULL,
        "alarm overlay: cause line present");
  check(strstr(g_text_dump, "ENTER = ack") != NULL,
        "alarm overlay: ack hint present");
  check(strstr(g_text_dump, "!! ALARM !!") == NULL,
        "alarm overlay: old '!! ALARM !!' headline gone (icon instead)");

  /* ---- Dirty-rect DRO fast path (spec 19 §10b-1, owner bench 2026-12-12) ----
     During MPG jogging the WPos changes on every poll; the old "full frame on
     every WPos change" saturated the idle hook (~80-100 ms of SPI2 per frame,
     spec 19 §10a). The fast path repaints ONLY the changed axis fields. Verify:
     (a) a WPos-only change in JOG issues exactly one small field-erase rect +
     one text per changed axis (untouched axes cost zero SPI) — never the body
     fill, and (b) any non-DRO change (alarm) mismatches the signature and forces
     a full repaint, so a stale widget can never survive. ---- */
  fresh_ui();
  press(&g_ui, KEY_SELECT);            /* STATUS -> MENU */
  press(&g_ui, KEY_BACK);              /* MENU ENTER on Jog -> JOG */
  check(ui_mode(&g_ui) == UI_MODE_JOG, "dirty-rect: navigate to JOG");
  ui_status_t dst;
  memset(&dst, 0, sizeof(dst));
  dst.mstate = UI_MSTATE_JOG;
  ui_set_status(&g_ui, &dst);          /* wpos all 0 */
  g_rect_count = 0; g_text_count = 0; g_text_dump[0] = '\0';
  ui_draw(&g_ui);                      /* full frame: arms the dirty-rect baseline */
  int dr_full_rects = g_rect_count;
  check(dr_full_rects > 1, "dirty-rect: full JOG frame draws body + widgets");

  /* WPos-only change (X; Y/Z untouched) -> partial: exactly one field-erase rect
     + one text. This is the MPG-jog hot path. */
  g_rect_count = 0; g_text_count = 0; g_text_dump[0] = '\0';
  dst.wpos[UI_AXIS_X] = 12.34f;
  ui_set_status(&g_ui, &dst);
  ui_draw(&g_ui);
  check(g_rect_count == 1, "dirty-rect: WPos-only change repaints exactly 1 rect");
  check(g_text_count == 1, "dirty-rect: WPos-only change repaints exactly 1 text");
  check(g_rects[0][0] == 6 && g_rects[0][4] == UI_COLOR_BLACK,
        "dirty-rect: the rect is the DRO field erase (x=6, black), not the body");
  check(strstr(g_text_dump, "X") != NULL,
        "dirty-rect: repainted text is the X DRO field");

  /* Non-DRO change (alarm) -> signature mismatch -> full repaint (body rect is
     back), NOT a partial. Guards against a stale screen. */
  g_rect_count = 0; g_text_count = 0;
  dst.alarm = true;
  ui_set_status(&g_ui, &dst);
  ui_draw(&g_ui);
  check(g_rect_count > 1, "dirty-rect: alarm change forces full repaint");

  /* ---- Non-JOG repaint skip (owner 2026-12-14, report #5 item 4 — MPG on
     every page). Only the JOG page renders WPos, so on any other page a jog
     (WPos/mpos moving) changes nothing on screen: the repaint must be SKIPPED
     — the old full-frame-per-WPos-change blocked the idle hook ~80-100 ms and
     starved MPG polling. Verify: (a) a WPos-only change on MENU issues ZERO
     rects/texts, and (b) a rendered-status change (alarm) still forces a full
     repaint, so the screen can never go stale. ---- */
  fresh_ui();
  press(&g_ui, KEY_SELECT);            /* STATUS -> MENU */
  {
    ui_status_t nst;
    memset(&nst, 0, sizeof(nst));
    ui_set_status(&g_ui, &nst);
    g_rect_count = 0; g_text_count = 0;
    ui_draw(&g_ui);                    /* full MENU frame: arms the skip baseline */
    check(g_rect_count > 0, "nonjog-skip: full MENU frame draws");

    /* WPos-only change on MENU (the MPG-jog case) -> skip: zero SPI. */
    g_rect_count = 0; g_text_count = 0; g_text_dump[0] = '\0';
    nst.wpos[UI_AXIS_X] = 5.0f;
    nst.mpos[UI_AXIS_X] = 5.0f;
    ui_set_status(&g_ui, &nst);
    ui_draw(&g_ui);
    check(g_rect_count == 0 && g_text_count == 0,
          "nonjog-skip: WPos-only change on MENU repaints nothing");

    /* A rendered-status change (alarm) -> full repaint (never stale). */
    g_rect_count = 0; g_text_count = 0;
    nst.alarm = true;
    ui_set_status(&g_ui, &nst);
    ui_draw(&g_ui);
    check(g_rect_count > 0, "nonjog-skip: alarm change forces full repaint");
  }

  /* ---- PREPARE Probe cycle — direction contract (owner bench 2026-12-13,
     finding 3; sign model source-verified in limits.c + bench-corrected:
     "probe moves the Z axis the wrong way" rejected the Z+ flip).
     This machine: grbl Z POSITIVE = UP (standard convention; spec 11 Q2
     "Z-=down"). $23 Z-bit clear homes Z positive = up (bench-confirmed
     correct). So the probe DOWN line is G21 G91 G38.2 Z-50 and the 1 mm
     back-off UP is G91 Z1.00. Both signs pinned here.
     Defaults: Probe Ht 1.0, probe feed 50, jog feed 1000 mm/min. ---- */
  fresh_ui();
  press(&g_ui, KEY_SELECT);            /* STATUS -> MENU (cursor Jog) */
  press(&g_ui, KEY_SELECT);            /* Jog -> Prepare */
  press(&g_ui, KEY_BACK);              /* ENTER -> PREPARE (cursor Spindle) */
  press(&g_ui, KEY_SELECT);            /* Spindle -> Probe */
  press(&g_ui, KEY_BACK);              /* ENTER on Probe */
  check(g_nrec == 2 &&
        g_recs[0].kind == UI_ACTION_GCODE &&
        strcmp(g_recs[0].gcode, "G21 G91 G38.2 Z-50 F50") == 0 &&
        g_recs[1].kind == UI_ACTION_GCODE &&
        strcmp(g_recs[1].gcode, "G91 G1 Z1.00 F1000") == 0,
        "PREPARE Probe: stock-parity G21 G91 G38.2 Z-50 (down) then G91 Z1.00 (up back-off)");

  /* Probe Ht is a MATH offset only (owner 2026-12-14) — it does NOT limit or
     gate the probe. Drop Probe Ht 1 -> 0 via the settings page (integer step,
     min-clamped), then re-run Probe: it must STILL emit the fixed stock-parity
     descent (the old <0.5 mm refusal guard is gone). Navigation: PREPARE
     Probe(1) -> Back(7) -> MENU -> Set(2) -> SETTINGS -> Probe Ht(3) -> X- ->
     Back(5) -> MENU -> Prepare(1) -> PREPARE -> Probe. */
  press(&g_ui, KEY_SELECT); press(&g_ui, KEY_SELECT);
  press(&g_ui, KEY_SELECT); press(&g_ui, KEY_SELECT);
  press(&g_ui, KEY_SELECT); press(&g_ui, KEY_SELECT);  /* Probe(1) -> Back(7) */
  press(&g_ui, KEY_BACK);              /* ENTER on Back -> MENU (cursor Prep) */
  press(&g_ui, KEY_SELECT);            /* Prep(1) -> Set(2) */
  press(&g_ui, KEY_BACK);              /* ENTER on Set -> SETTINGS (cursor 0) */
  press(&g_ui, KEY_SELECT); press(&g_ui, KEY_SELECT);
  press(&g_ui, KEY_SELECT);            /* Jog Feed(0) -> Probe Ht(3) */
  press(&g_ui, KEY_X_MINUS);           /* Probe Ht 1 -> 0 (< 0.5 refusal zone) */
  press(&g_ui, KEY_SELECT); press(&g_ui, KEY_SELECT);  /* Probe Ht(3) -> Back(5) */
  press(&g_ui, KEY_BACK);              /* ENTER on Back -> MENU (cursor Set) */
  press(&g_ui, KEY_SELECT); press(&g_ui, KEY_SELECT);
  press(&g_ui, KEY_SELECT);            /* Set(2) -> Context(3) -> Jog(0) -> Prep(1) */
  press(&g_ui, KEY_BACK);              /* ENTER -> PREPARE (cursor Spindle) */
  press(&g_ui, KEY_SELECT);            /* Spindle -> Probe */
  g_nrec = 0;
  press(&g_ui, KEY_BACK);              /* ENTER on Probe with Ht = 0 */
  check(g_nrec == 2 &&
        g_recs[0].kind == UI_ACTION_GCODE &&
        strcmp(g_recs[0].gcode, "G21 G91 G38.2 Z-50 F50") == 0,
        "PREPARE Probe emits the fixed stock descent even with Probe Ht = 0");

  /* ---- PREPARE Probe SPINDLE LOCKOUT (owner bench 2026-12-13, finding 4):
     with the spindle ON, PREPARE->Probe must emit NOTHING — no probe motion
     with a spinning cutter. Toggle the spindle on via the PREPARE Spindle
     item (cursor 0 on page entry), then activate Probe. ---- */
  fresh_ui();
  press(&g_ui, KEY_SELECT);            /* STATUS -> MENU */
  press(&g_ui, KEY_SELECT);            /* Jog -> Prepare */
  press(&g_ui, KEY_BACK);              /* ENTER -> PREPARE (cursor Spindle) */
  press(&g_ui, KEY_BACK);              /* ENTER on Spindle -> spindle ON */
  check(g_nrec == 1 && g_recs[0].kind == UI_ACTION_SPINDLE &&
        g_recs[0].spindle_on == true,
        "PREPARE Spindle toggles the spindle ON");
  press(&g_ui, KEY_SELECT);            /* Spindle -> Probe */
  g_nrec = 0;
  press(&g_ui, KEY_BACK);              /* ENTER on Probe -> LOCKED OUT */
  check(g_nrec == 0,
        "PREPARE Probe with spindle ON emits nothing (safety lockout)");

  /* ==== SD file browser + run screen (M5) ================================= */

  /* ---- Browser: set_files + SELECT cycles cursor (wrap) ---- */
  fresh_ui();
  {
    const char *files[] = { "FILE1.GCO", "FILE2.GCO", "TEST.GCO" };
    ui_panel3018_set_files(&g_ui, files, 3);
    ui_status_t fs;
    memset(&fs, 0, sizeof(fs));
    fs.homed = true;
    fs.sd_mounted = true;
    fs.sd_inserted  = true;            /* card present -> context tile = Start */
    ui_set_status(&g_ui, &fs);
    press(&g_ui, KEY_SELECT);            /* STATUS -> MENU */
    press(&g_ui, KEY_SELECT); press(&g_ui, KEY_SELECT); press(&g_ui, KEY_SELECT);
    press(&g_ui, KEY_BACK);              /* ENTER on Start -> FILE */
    check(ui_mode(&g_ui) == UI_MODE_FILE, "SD browser: navigated to FILE mode");
    press(&g_ui, KEY_SELECT);            /* 0 -> 1 */
    press(&g_ui, KEY_SELECT);            /* 1 -> 2 */
    press(&g_ui, KEY_SELECT);            /* 2 -> 0 (wrap) */
    check(true, "SD browser: SELECT cycles without crash (wrap)");
  }

  /* ---- Browser: ENTER selects a file -> CONFIRM (no action yet) ---- */
  fresh_ui();
  {
    const char *files[] = { "PROBE.GCO", "CUT.GCO" };
    ui_panel3018_set_files(&g_ui, files, 2);
    ui_status_t fs;
    memset(&fs, 0, sizeof(fs));
    fs.homed = true;
    fs.sd_mounted = true;
    fs.sd_inserted  = true;            /* card present -> context tile = Start */
    ui_set_status(&g_ui, &fs);
    press(&g_ui, KEY_SELECT);            /* STATUS -> MENU */
    press(&g_ui, KEY_SELECT); press(&g_ui, KEY_SELECT); press(&g_ui, KEY_SELECT);
    press(&g_ui, KEY_BACK);              /* -> FILE */
    check(ui_mode(&g_ui) == UI_MODE_FILE, "SD select test: in FILE mode");
    press(&g_ui, KEY_SELECT);            /* cursor 0 -> 1 (CUT.GCO) */
    g_nrec = 0;
    press(&g_ui, KEY_BACK);              /* ENTER on CUT.GCO -> CONFIRM */
    check(g_nrec == 0, "SD select: browser ENTER emits no action (confirm first)");
    check(ui_mode(&g_ui) == UI_MODE_CONFIRM, "SD select: ENTER navigates to CONFIRM");
  }

  /* ---- CONFIRM: Start emits SD_START with the selected name, -> RUN ---- */
  fresh_ui();
  {
    const char *files[] = { "PROBE.GCO", "CUT.GCO" };
    ui_panel3018_set_files(&g_ui, files, 2);
    ui_status_t fs;
    memset(&fs, 0, sizeof(fs));
    fs.homed = true;
    fs.sd_mounted = true;
    fs.sd_inserted  = true;            /* card present -> context tile = Start */
    fs.sd_file_size = 2048;
    ui_set_status(&g_ui, &fs);
    press(&g_ui, KEY_SELECT);            /* STATUS -> MENU */
    press(&g_ui, KEY_SELECT); press(&g_ui, KEY_SELECT); press(&g_ui, KEY_SELECT);
    press(&g_ui, KEY_BACK);              /* -> FILE */
    press(&g_ui, KEY_SELECT);            /* cursor 0 -> 1 (CUT.GCO) */
    press(&g_ui, KEY_BACK);              /* -> CONFIRM (cursor=Start) */
    check(ui_mode(&g_ui) == UI_MODE_CONFIRM, "confirm: in CONFIRM mode");
    g_nrec = 0;
    press(&g_ui, KEY_BACK);              /* ENTER on Start */
    check(g_nrec == 1 && g_recs[0].kind == UI_ACTION_SD_START &&
          strcmp(g_recs[0].sd_name, "CUT.GCO") == 0,
          "confirm: Start emits SD_START with the selected name");
    check(ui_mode(&g_ui) == UI_MODE_RUN, "confirm: Start navigates to RUN");
  }

  /* ---- CONFIRM: Back returns to FILE (no action) ---- */
  fresh_ui();
  {
    const char *files[] = { "A.GCO" };
    ui_panel3018_set_files(&g_ui, files, 1);
    ui_status_t fs;
    memset(&fs, 0, sizeof(fs));
    fs.homed = true;
    fs.sd_mounted = true;
    fs.sd_inserted  = true;            /* card present -> context tile = Start */
    ui_set_status(&g_ui, &fs);
    press(&g_ui, KEY_SELECT); press(&g_ui, KEY_SELECT);
    press(&g_ui, KEY_SELECT); press(&g_ui, KEY_SELECT);
    press(&g_ui, KEY_BACK);              /* -> FILE */
    press(&g_ui, KEY_BACK);              /* -> CONFIRM */
    press(&g_ui, KEY_SELECT);            /* Start -> Back */
    g_nrec = 0;
    press(&g_ui, KEY_BACK);              /* ENTER on Back */
    check(g_nrec == 0, "confirm: Back emits no action");
    check(ui_mode(&g_ui) == UI_MODE_FILE, "confirm: Back returns to FILE");
  }

  /* ---- Browser gating: sd_mounted=false -> no emit (force FILE mode; the
         context tile shows Home with no card, so the gate is the point here) ---- */
  fresh_ui();
  {
    const char *files[] = { "A.GCO" };
    ui_panel3018_set_files(&g_ui, files, 1);
    ui_status_t fs;
    memset(&fs, 0, sizeof(fs));
    fs.homed = true;
    fs.sd_mounted = false;
    ui_set_status(&g_ui, &fs);
    g_ui.mode = UI_MODE_FILE;          /* force FILE (gate test, not navigation) */
    g_nrec = 0;
    press(&g_ui, KEY_BACK);              /* ENTER — should NOT emit */
    check(g_nrec == 0, "gating: ENTER with sd_mounted=false emits nothing");
    check(ui_mode(&g_ui) == UI_MODE_FILE, "gating: stays on FILE");
  }

  /* ---- Browser gating: alarm=true -> no emit ---- */
  fresh_ui();
  {
    const char *files[] = { "B.GCO" };
    ui_panel3018_set_files(&g_ui, files, 1);
    ui_status_t fs;
    memset(&fs, 0, sizeof(fs));
    fs.homed = true;
    fs.sd_mounted = true;
    fs.sd_inserted  = true;            /* card present -> context tile = Start */
    fs.alarm = true;
    ui_set_status(&g_ui, &fs);
    press(&g_ui, KEY_SELECT);            /* STATUS -> MENU */
    press(&g_ui, KEY_SELECT); press(&g_ui, KEY_SELECT); press(&g_ui, KEY_SELECT);
    press(&g_ui, KEY_BACK);              /* -> FILE */
    /* Force FILE mode (alarm tick may override) */
    if (ui_mode(&g_ui) != UI_MODE_FILE) { g_ui.mode = UI_MODE_FILE; }
    g_nrec = 0;
    press(&g_ui, KEY_BACK);              /* ENTER — alarm blocks */
    check(g_nrec == 0, "gating: ENTER with alarm=true emits nothing");
    check(ui_mode(&g_ui) == UI_MODE_FILE, "gating: alarm blocks SD_OPEN");
  }

  /* ---- Browser empty: "No files" rendered ---- */
  fresh_ui();
  {
    ui_panel3018_set_files(&g_ui, NULL, 0);
    ui_status_t fs;
    memset(&fs, 0, sizeof(fs));
    fs.homed = true;
    fs.sd_mounted = true;
    fs.sd_inserted  = true;            /* card present -> context tile = Start */
    ui_set_status(&g_ui, &fs);
    press(&g_ui, KEY_SELECT);
    press(&g_ui, KEY_SELECT); press(&g_ui, KEY_SELECT); press(&g_ui, KEY_SELECT);
    press(&g_ui, KEY_BACK);              /* -> FILE */
    g_text_dump[0] = '\0';
    ui_draw(&g_ui);
    check(strstr(g_text_dump, "No files") != NULL, "browser empty: 'No files'");
  }

  /* ---- Browser not-mounted: "No SD card" rendered ---- */
  fresh_ui();
  {
    ui_panel3018_set_files(&g_ui, NULL, 0);
    ui_status_t fs;
    memset(&fs, 0, sizeof(fs));
    fs.homed = true;
    fs.sd_mounted = false;
    fs.sd_inserted = false;             /* no card -> "No SD card" */
    ui_set_status(&g_ui, &fs);
    g_ui.mode = UI_MODE_FILE;          /* force FILE (render test, not navigation) */
    g_text_dump[0] = '\0';
    ui_draw(&g_ui);
    check(strstr(g_text_dump, "No SD card") != NULL, "browser no-card: 'No SD card'");
  }

  /* ---- Run screen: ENTER emits SD_STOP, returns to FILE ---- */
  fresh_ui();
  {
    const char *files[] = { "JOB1.GCO" };
    ui_panel3018_set_files(&g_ui, files, 1);
    ui_status_t fs;
    memset(&fs, 0, sizeof(fs));
    fs.homed = true;
    fs.sd_mounted = true;
    fs.sd_inserted  = true;            /* card present -> context tile = Start */
    ui_set_status(&g_ui, &fs);
    press(&g_ui, KEY_SELECT);
    press(&g_ui, KEY_SELECT); press(&g_ui, KEY_SELECT); press(&g_ui, KEY_SELECT);
    press(&g_ui, KEY_BACK);              /* -> FILE */
    press(&g_ui, KEY_BACK);              /* ENTER -> CONFIRM */
    press(&g_ui, KEY_BACK);              /* Start -> RUN */
    check(ui_mode(&g_ui) == UI_MODE_RUN, "run: navigated to RUN");
    g_nrec = 0;
    press(&g_ui, KEY_BACK);              /* ENTER -> SD_STOP */
    check(g_nrec == 1 && g_recs[0].kind == UI_ACTION_SD_STOP,
          "run: ENTER emits SD_STOP");
    check(ui_mode(&g_ui) == UI_MODE_FILE, "run: ENTER returns to FILE");
  }

  /* ---- Run screen render: status words (RUN/IDLE/ERROR) + percent + filename ---- */
  fresh_ui();
  {
    const char *files[] = { "X.GCO" };
    ui_panel3018_set_files(&g_ui, files, 1);
    ui_status_t fs;
    memset(&fs, 0, sizeof(fs));
    fs.homed = true;
    fs.sd_mounted = true;
    fs.sd_inserted  = true;            /* card present -> context tile = Start */
    fs.sd_file_size = 1536;
    ui_set_status(&g_ui, &fs);
    press(&g_ui, KEY_SELECT);
    press(&g_ui, KEY_SELECT); press(&g_ui, KEY_SELECT); press(&g_ui, KEY_SELECT);
    press(&g_ui, KEY_BACK);              /* -> FILE */
    press(&g_ui, KEY_BACK);              /* ENTER -> CONFIRM */
    press(&g_ui, KEY_BACK);              /* Start -> RUN */
    check(ui_mode(&g_ui) == UI_MODE_RUN, "run render: in RUN mode");
    fs.sd_run_state = 1; fs.sd_run_percent = 42; fs.sd_elapsed_s = 65;
    ui_set_status(&g_ui, &fs);
    g_text_dump[0] = '\0';
    ui_draw(&g_ui);
    check(strstr(g_text_dump, "RUN") != NULL, "run render: 'RUN' status");
    check(strstr(g_text_dump, "42%") != NULL, "run render: '42%'");
    check(strstr(g_text_dump, "X.GCO") != NULL, "run render: filename");
    check(strstr(g_text_dump, "1.5K") != NULL, "run render: file size '1.5K'");
    check(strstr(g_text_dump, "1:05") != NULL, "run render: elapsed '1:05'");
    fs.sd_run_state = 2; fs.sd_run_percent = 100;
    ui_set_status(&g_ui, &fs);
    g_text_dump[0] = '\0'; ui_draw(&g_ui);
    check(strstr(g_text_dump, "IDLE") != NULL, "run render: 'IDLE' (done)");
    fs.sd_run_state = 4;
    ui_set_status(&g_ui, &fs);
    g_text_dump[0] = '\0'; ui_draw(&g_ui);
    check(strstr(g_text_dump, "ERROR") != NULL, "run render: 'ERROR'");
  }

  /* ---- DONE screen: render + Repeat/Exit actions ---- */
  fresh_ui();
  {
    const char *files[] = { "JOB.GCO" };
    ui_panel3018_set_files(&g_ui, files, 1);
    ui_status_t fs;
    memset(&fs, 0, sizeof(fs));
    fs.homed = true;
    fs.sd_mounted = true;
    fs.sd_inserted  = true;            /* card present -> context tile = Start */
    ui_set_status(&g_ui, &fs);
    press(&g_ui, KEY_SELECT);
    press(&g_ui, KEY_SELECT); press(&g_ui, KEY_SELECT); press(&g_ui, KEY_SELECT);
    press(&g_ui, KEY_BACK);              /* -> FILE */
    press(&g_ui, KEY_BACK);              /* -> CONFIRM */
    press(&g_ui, KEY_BACK);              /* Start -> RUN */
    /* Simulate the job finishing: DONE state -> glue routes to DONE screen. */
    g_ui.mode = UI_MODE_DONE;
    fs.sd_run_state = 2; fs.sd_elapsed_s = 125;
    ui_set_status(&g_ui, &fs);
    g_text_dump[0] = '\0';
    ui_draw(&g_ui);
    check(strstr(g_text_dump, "Job complete") != NULL, "done render: 'Job complete'");
    check(strstr(g_text_dump, "JOB.GCO") != NULL, "done render: filename");
    check(strstr(g_text_dump, "2:05") != NULL, "done render: time taken '2:05'");
    check(strstr(g_text_dump, "Repeat job") != NULL, "done render: 'Repeat job'");
    check(strstr(g_text_dump, "Exit") != NULL, "done render: 'Exit'");
    /* Repeat -> SD_REPEAT + RUN */
    g_nrec = 0;
    press(&g_ui, KEY_BACK);
    check(g_nrec == 1 && g_recs[0].kind == UI_ACTION_SD_REPEAT &&
          strcmp(g_recs[0].sd_name, "JOB.GCO") == 0,
          "done: Repeat emits SD_REPEAT with the job name");
    check(ui_mode(&g_ui) == UI_MODE_RUN, "done: Repeat navigates to RUN");
  }

  /* ---- DONE screen: Exit -> SD_EXIT + FILE ---- */
  fresh_ui();
  {
    const char *files[] = { "J2.GCO" };
    ui_panel3018_set_files(&g_ui, files, 1);
    ui_status_t fs;
    memset(&fs, 0, sizeof(fs));
    fs.homed = true;
    fs.sd_mounted = true;
    fs.sd_inserted  = true;            /* card present -> context tile = Start */
    ui_set_status(&g_ui, &fs);
    press(&g_ui, KEY_SELECT);
    press(&g_ui, KEY_SELECT); press(&g_ui, KEY_SELECT); press(&g_ui, KEY_SELECT);
    press(&g_ui, KEY_BACK); press(&g_ui, KEY_BACK); press(&g_ui, KEY_BACK);
    g_ui.mode = UI_MODE_DONE;
    ui_set_status(&g_ui, &fs);
    press(&g_ui, KEY_SELECT);            /* Repeat -> Exit */
    g_nrec = 0;
    press(&g_ui, KEY_BACK);              /* ENTER on Exit */
    check(g_nrec == 1 && g_recs[0].kind == UI_ACTION_SD_EXIT,
          "done: Exit emits SD_EXIT");
    check(ui_mode(&g_ui) == UI_MODE_FILE, "done: Exit returns to FILE");
  }

  printf("-- %d/%d checks passed --\n", g_checks - g_fail, g_checks);
  return g_fail ? 1 : 0;
}
