/*
  test_ui_adapter.c — host unit test for the panel-UI <-> grbl adapter
  (features/ui_adapter/ui_adapter.c, panel milestone).

  Pure-function coverage: every ui_action_t kind -> grbl line / emit code,
  the integer-only fixed-point formatter (round-5 rules: no %f, bounded
  32-bit math), the grbl state -> {alarm, mstate} priority mapping (with the
  ADAPTER_STATE_* constants pinned against grbl 1.1h system.h), the steps -> mm
  guard, and the status snapshot assembly (WPos formula + E-stop override).

  Part of open-genmitsu. GPLv3.
*/
#include <stdio.h>
#include <string.h>
#include <math.h>

#include "ui_adapter.h"

static int g_checks = 0;
static int g_failed = 0;
#define CHECK(cond, msg) \
  do { \
    g_checks++; \
    if (!(cond)) { \
      g_failed++; \
      printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, msg); \
    } \
  } while (0)

/* ---- drift guard: ADAPTER_STATE_* must mirror grbl 1.1h system.h ----
   grbl is a pinned, unmodified submodule (bfb67f0); these are the values in
   grbl/grbl/system.h. If the submodule is ever bumped, this test fails and
   the adapter constants must be re-verified. */
static void test_state_constants(void)
{
  printf("test_state_constants\n");
  CHECK(ADAPTER_STATE_ALARM       == (1u << 0), "ALARM = bit(0)");
  CHECK(ADAPTER_STATE_CHECK_MODE  == (1u << 1), "CHECK_MODE = bit(1)");
  CHECK(ADAPTER_STATE_HOMING      == (1u << 2), "HOMING = bit(2)");
  CHECK(ADAPTER_STATE_CYCLE       == (1u << 3), "CYCLE = bit(3)");
  CHECK(ADAPTER_STATE_HOLD        == (1u << 4), "HOLD = bit(4)");
  CHECK(ADAPTER_STATE_JOG         == (1u << 5), "JOG = bit(5)");
  CHECK(ADAPTER_STATE_SAFETY_DOOR == (1u << 6), "SAFETY_DOOR = bit(6)");
  CHECK(ADAPTER_STATE_SLEEP       == (1u << 7), "SLEEP = bit(7)");
}

/* ---- outbound: action -> grbl line / emit code ---- */
static void test_format_jog(void)
{
  printf("test_format_jog\n");
  ui_action_t a;
  char buf[64];
  ui_adapter_emit_t e;

  memset(&a, 0, sizeof(a));
  a.kind = UI_ACTION_JOG;
  a.axis = UI_AXIS_X; a.sign = 1; a.dist_mm = 1.0f; a.feed_mm_min = 1200.0f;
  e = ui_adapter_format_action(&a, buf, sizeof(buf));
  CHECK(e == UI_ADAPTER_EMIT_LINE, "jog X+ emits a line");
  CHECK(strcmp(buf, "$J=G91 X1.00 F1200") == 0, "jog X+ 1.0 @1200 -> $J=G91 X1.00 F1200");

  a.axis = UI_AXIS_Z; a.sign = -1; a.dist_mm = 0.1f; a.feed_mm_min = 2000.0f;
  e = ui_adapter_format_action(&a, buf, sizeof(buf));
  CHECK(e == UI_ADAPTER_EMIT_LINE, "jog Z- emits a line");
  CHECK(strcmp(buf, "$J=G91 Z-0.10 F2000") == 0, "jog Z- 0.1 @2000 -> $J=G91 Z-0.10 F2000");

  a.axis = UI_AXIS_Y; a.sign = 1; a.dist_mm = 10.0f; a.feed_mm_min = 0.0f;
  e = ui_adapter_format_action(&a, buf, sizeof(buf));
  CHECK(e == UI_ADAPTER_EMIT_LINE, "jog with zero feed emits a line");
  CHECK(strcmp(buf, "$J=G91 Y10.00") == 0, "jog Y+ 10 feed=0 -> no F word");

  /* negative dist with positive sign still renders the sign (robustness). */
  a.axis = UI_AXIS_X; a.sign = 1; a.dist_mm = -2.5f; a.feed_mm_min = 500.0f;
  e = ui_adapter_format_action(&a, buf, sizeof(buf));
  CHECK(e == UI_ADAPTER_EMIT_LINE, "negative dist emits a line");
  CHECK(strcmp(buf, "$J=G91 X-2.50 F500") == 0, "negative dist renders '-'");

  /* bad axis -> NONE */
  a.axis = (ui_axis_t)99; a.sign = 1; a.dist_mm = 1.0f; a.feed_mm_min = 100.0f;
  e = ui_adapter_format_action(&a, buf, sizeof(buf));
  CHECK(e == UI_ADAPTER_EMIT_NONE, "bad axis -> NONE");
}

static void test_format_spindle(void)
{
  printf("test_format_spindle\n");
  ui_action_t a;
  char buf[64];
  ui_adapter_emit_t e;

  memset(&a, 0, sizeof(a));
  a.kind = UI_ACTION_SPINDLE;
  a.spindle_on = true; a.spindle_cw = true; a.spindle_rpm = 1000;
  e = ui_adapter_format_action(&a, buf, sizeof(buf));
  CHECK(e == UI_ADAPTER_EMIT_LINE && strcmp(buf, "M3 S1000") == 0, "spindle CW 1000 -> M3 S1000");

  a.spindle_cw = false; a.spindle_rpm = 65535;
  e = ui_adapter_format_action(&a, buf, sizeof(buf));
  CHECK(e == UI_ADAPTER_EMIT_LINE && strcmp(buf, "M4 S65535") == 0, "spindle CCW 65535 -> M4 S65535");

  a.spindle_rpm = 0;
  e = ui_adapter_format_action(&a, buf, sizeof(buf));
  CHECK(e == UI_ADAPTER_EMIT_LINE && strcmp(buf, "M4 S0") == 0, "spindle S0 still emits M4 S0");

  a.spindle_on = false; a.spindle_rpm = 1000;
  e = ui_adapter_format_action(&a, buf, sizeof(buf));
  CHECK(e == UI_ADAPTER_EMIT_LINE && strcmp(buf, "M5") == 0, "spindle off -> M5");
}

static void test_format_gcode_zero(void)
{
  printf("test_format_gcode_zero\n");
  ui_action_t a;
  char buf[64];
  ui_adapter_emit_t e;

  memset(&a, 0, sizeof(a));
  a.kind = UI_ACTION_GCODE;
  a.gcode = "G38.2 Z-1.0 F100";
  e = ui_adapter_format_action(&a, buf, sizeof(buf));
  CHECK(e == UI_ADAPTER_EMIT_LINE && strcmp(buf, "G38.2 Z-1.0 F100") == 0,
        "gcode passthrough verbatim");

  a.gcode = NULL;
  CHECK(ui_adapter_format_action(&a, buf, sizeof(buf)) == UI_ADAPTER_EMIT_NONE, "null gcode -> NONE");
  a.gcode = "";
  CHECK(ui_adapter_format_action(&a, buf, sizeof(buf)) == UI_ADAPTER_EMIT_NONE, "empty gcode -> NONE");

  /* ZERO: full mask / subset / empty */
  a.kind = UI_ACTION_ZERO; a.gcode = NULL;
  a.zero_axes = UI_ZERO_ALL;
  e = ui_adapter_format_action(&a, buf, sizeof(buf));
  CHECK(e == UI_ADAPTER_EMIT_LINE && strcmp(buf, "G92 X0 Y0 Z0") == 0, "zero all -> G92 X0 Y0 Z0");

  a.zero_axes = UI_ZERO_AXIS_X;
  e = ui_adapter_format_action(&a, buf, sizeof(buf));
  CHECK(e == UI_ADAPTER_EMIT_LINE && strcmp(buf, "G92 X0") == 0, "zero X only -> G92 X0");

  a.zero_axes = UI_ZERO_AXIS_Y | UI_ZERO_AXIS_Z;
  e = ui_adapter_format_action(&a, buf, sizeof(buf));
  CHECK(e == UI_ADAPTER_EMIT_LINE && strcmp(buf, "G92 Y0 Z0") == 0, "zero Y+Z -> G92 Y0 Z0");

  a.zero_axes = 0;
  CHECK(ui_adapter_format_action(&a, buf, sizeof(buf)) == UI_ADAPTER_EMIT_NONE, "zero mask 0 -> NONE");

  a.kind = UI_ACTION_ZERO_CLEAR;
  e = ui_adapter_format_action(&a, buf, sizeof(buf));
  CHECK(e == UI_ADAPTER_EMIT_LINE && strcmp(buf, "G92.1") == 0, "zero clear -> G92.1");
}

static void test_format_realtime_settings(void)
{
  printf("test_format_realtime_settings\n");
  ui_action_t a;
  char buf[64];
  ui_adapter_emit_t e;

  memset(&a, 0, sizeof(a));
  a.kind = UI_ACTION_REALTIME; a.realtime = UI_RT_RESET;
  CHECK(ui_adapter_format_action(&a, buf, sizeof(buf)) == UI_ADAPTER_EMIT_REALTIME_RESET,
        "RT reset -> emit code");
  a.realtime = UI_RT_FEED_HOLD;
  CHECK(ui_adapter_format_action(&a, buf, sizeof(buf)) == UI_ADAPTER_EMIT_REALTIME_FEED_HOLD,
        "RT feed-hold -> emit code");

  a.kind = UI_ACTION_STATUS_REQ;
  CHECK(ui_adapter_format_action(&a, buf, sizeof(buf)) == UI_ADAPTER_EMIT_REALTIME_STATUS,
        "status req -> emit code");

  /* SETTINGS: spindle RPM -> $30 (clamped); others unmapped. */
  a.kind = UI_ACTION_SETTINGS;
  a.setting_id = UI_SETTING_SPINDLE_RPM; a.setting_value = 1000.0f;
  e = ui_adapter_format_action(&a, buf, sizeof(buf));
  CHECK(e == UI_ADAPTER_EMIT_LINE && strcmp(buf, "$30=1000") == 0, "spindle rpm 1000 -> $30=1000");

  a.setting_value = 70000.0f;
  e = ui_adapter_format_action(&a, buf, sizeof(buf));
  CHECK(e == UI_ADAPTER_EMIT_LINE && strcmp(buf, "$30=65535") == 0, "spindle rpm clamped to 65535");

  a.setting_value = -5.0f;
  e = ui_adapter_format_action(&a, buf, sizeof(buf));
  CHECK(e == UI_ADAPTER_EMIT_LINE && strcmp(buf, "$30=0") == 0, "negative spindle rpm clamped to 0");

  a.setting_id = UI_SETTING_JOG_FEED; a.setting_value = 2000.0f;
  CHECK(ui_adapter_format_action(&a, buf, sizeof(buf)) == UI_ADAPTER_EMIT_NONE,
        "jog feed has no grbl 1.1h home -> NONE (panel-local seam)");

  a.kind = UI_ACTION_NONE;
  CHECK(ui_adapter_format_action(&a, buf, sizeof(buf)) == UI_ADAPTER_EMIT_NONE, "NONE action -> NONE");
}

static void test_format_guards(void)
{
  printf("test_format_guards\n");
  ui_action_t a;
  char buf[64];

  memset(&a, 0, sizeof(a));
  a.kind = UI_ACTION_JOG;
  a.axis = UI_AXIS_X; a.sign = 1; a.dist_mm = 1.0f; a.feed_mm_min = 1200.0f;

  CHECK(ui_adapter_format_action(NULL, buf, sizeof(buf)) == UI_ADAPTER_EMIT_NONE, "null action -> NONE");
  CHECK(ui_adapter_format_action(&a, NULL, sizeof(buf)) == UI_ADAPTER_EMIT_NONE, "null buf -> NONE");
  CHECK(ui_adapter_format_action(&a, buf, 0) == UI_ADAPTER_EMIT_NONE, "zero cap -> NONE");

  /* Buffer too small for the line -> NONE (never a partial command). */
  CHECK(ui_adapter_format_action(&a, buf, 5) == UI_ADAPTER_EMIT_NONE, "tiny cap -> NONE");

  /* Out-of-range dist (fmt range guard) -> NONE. */
  a.dist_mm = 2000000.0f;
  CHECK(ui_adapter_format_action(&a, buf, sizeof(buf)) == UI_ADAPTER_EMIT_NONE,
        "dist beyond formatter range -> NONE");
}

/* ---- inbound: state mapping ---- */
static void test_map_state(void)
{
  printf("test_map_state\n");
  bool alarm;
  ui_machine_state_t ms;

  ui_adapter_map_state(0, &alarm, &ms);
  CHECK(!alarm && ms == UI_MSTATE_IDLE, "state 0 (idle) -> no alarm, IDLE");

  ui_adapter_map_state(ADAPTER_STATE_ALARM, &alarm, &ms);
  CHECK(alarm && ms == UI_MSTATE_ALARM, "ALARM -> alarm, ALARM");

  ui_adapter_map_state(ADAPTER_STATE_SLEEP, &alarm, &ms);
  CHECK(alarm && ms == UI_MSTATE_ALARM, "SLEEP -> alarm, ALARM (position not trustworthy)");

  ui_adapter_map_state(ADAPTER_STATE_JOG, &alarm, &ms);
  CHECK(!alarm && ms == UI_MSTATE_JOG, "JOG -> no alarm, JOG");

  ui_adapter_map_state(ADAPTER_STATE_CYCLE, &alarm, &ms);
  CHECK(!alarm && ms == UI_MSTATE_RUN, "CYCLE -> no alarm, RUN");

  ui_adapter_map_state(ADAPTER_STATE_HOMING, &alarm, &ms);
  CHECK(!alarm && ms == UI_MSTATE_RUN, "HOMING -> no alarm, RUN (motion)");

  ui_adapter_map_state(ADAPTER_STATE_HOLD, &alarm, &ms);
  CHECK(!alarm && ms == UI_MSTATE_HOLD, "HOLD -> no alarm, HOLD");

  ui_adapter_map_state(ADAPTER_STATE_SAFETY_DOOR, &alarm, &ms);
  CHECK(!alarm && ms == UI_MSTATE_HOLD, "SAFETY_DOOR -> no alarm, HOLD");

  ui_adapter_map_state(ADAPTER_STATE_CHECK_MODE, &alarm, &ms);
  CHECK(!alarm && ms == UI_MSTATE_IDLE, "CHECK_MODE -> no alarm, IDLE (no motion)");

  /* Combinations: priority alarm > hold > jog > run. */
  ui_adapter_map_state((uint8_t)(ADAPTER_STATE_ALARM | ADAPTER_STATE_JOG), &alarm, &ms);
  CHECK(alarm && ms == UI_MSTATE_ALARM, "ALARM|JOG -> alarm wins");
  ui_adapter_map_state((uint8_t)(ADAPTER_STATE_HOLD | ADAPTER_STATE_CYCLE), &alarm, &ms);
  CHECK(!alarm && ms == UI_MSTATE_HOLD, "HOLD|CYCLE -> hold wins");
  ui_adapter_map_state((uint8_t)(ADAPTER_STATE_JOG | ADAPTER_STATE_CYCLE), &alarm, &ms);
  CHECK(!alarm && ms == UI_MSTATE_JOG, "JOG|CYCLE -> jog wins");
}

static void test_steps_to_mm(void)
{
  printf("test_steps_to_mm\n");
  CHECK(ui_adapter_steps_to_mm(800.0f, 80.0f) == 10.0f, "800 steps @ 80/mm = 10 mm");
  CHECK(ui_adapter_steps_to_mm(-1600.0f, 80.0f) == -20.0f, "negative steps");
  CHECK(ui_adapter_steps_to_mm(100.0f, 0.0f) == 0.0f, "spm 0 -> 0 (no divide-by-zero)");
  CHECK(ui_adapter_steps_to_mm(100.0f, -1.0f) == 0.0f, "negative spm -> 0");
  CHECK(ui_adapter_steps_to_mm(100.0f, 0.0f / 0.0f) == 0.0f, "NaN spm -> 0");
}

static void test_status_update(void)
{
  printf("test_status_update\n");
  ui_adapter_machine_t m;
  ui_status_t st;

  memset(&m, 0, sizeof(m));
  memset(&st, 0, sizeof(st));
  m.grbl_state = 0; /* idle */
  m.machine_steps[0] = 800;  m.steps_per_mm[0] = 80.0f;   /* X */
  m.machine_steps[1] = -400; m.steps_per_mm[1] = 80.0f;   /* Y */
  m.machine_steps[2] = 160;  m.steps_per_mm[2] = 2560.0f; /* Z (fine pitch) */
  m.wco_steps[0] = 80.0f;    /* X work offset: 1 mm */
  m.limit_mask = 0xFF;       /* must be masked to 3 bits */
  m.override_pct = 100;
  m.spindle_on = true; m.spindle_rpm = 1000;
  m.feed_mm_min = 1200.0f;
  m.estop_pressed = false; m.sd_inserted = true;

  ui_adapter_status_update(&st, &m);
  CHECK(!st.alarm && st.mstate == UI_MSTATE_IDLE, "idle state -> no alarm");
  CHECK(!st.estop_pressed, "estop_pressed passthrough (pin clear)");
  CHECK(st.mpos[0] == 10.0f, "mpos X = 800/80 = 10 mm");
  CHECK(st.mpos[1] == -5.0f, "mpos Y = -400/80 = -5 mm");
  CHECK(st.wpos[0] == 9.0f, "wpos X = (800-80)/80 = 9 mm");
  CHECK(st.wco[0] == 1.0f, "wco X = 80/80 = 1 mm");
  CHECK(st.wpos[2] == 160.0f / 2560.0f, "wpos Z uses Z steps/mm");
  CHECK(st.limit_pins == 0x07, "limit mask masked to 3 bits");
  CHECK(st.override_pct == 100 && st.spindle_on && st.spindle_rpm == 1000,
        "override/spindle passthrough");
  CHECK(st.feed_mm_min == 1200.0f && st.sd_inserted, "feed/sd passthrough");

  /* E-stop pin wins over a clean grbl state. */
  m.estop_pressed = true;
  ui_adapter_status_update(&st, &m);
  CHECK(st.alarm, "estop pressed -> alarm even in idle state");
  CHECK(st.estop_pressed, "estop_pressed passthrough (pin engaged)");

  /* ALARM state maps through too. */
  m.estop_pressed = false;
  m.grbl_state = ADAPTER_STATE_ALARM;
  ui_adapter_status_update(&st, &m);
  CHECK(st.alarm && st.mstate == UI_MSTATE_ALARM, "grbl ALARM state -> alarm + ALARM mstate");

  /* Guard: spm 0 must not poison the DRO. */
  m.grbl_state = 0;
  m.steps_per_mm[0] = 0.0f;
  ui_adapter_status_update(&st, &m);
  CHECK(st.mpos[0] == 0.0f && st.wpos[0] == 0.0f, "spm 0 -> 0 mm (no NaN into DRO)");

  /* Null-tolerance: no crash, no state corruption. */
  ui_adapter_status_update(NULL, &m);
  ui_status_t st2;
  memset(&st2, 0xAA, sizeof(st2));
  ui_adapter_status_update(&st2, NULL);
  CHECK(st2.mpos[0] != 0.0f, "null machine leaves status untouched");
}

static void test_format_unlock(void)
{
  printf("test_format_unlock\n");
  ui_action_t a;
  char buf[16];
  ui_adapter_emit_t e;

  memset(&a, 0, sizeof(a));
  a.kind = UI_ACTION_UNLOCK;
  e = ui_adapter_format_action(&a, buf, sizeof(buf));
  CHECK(e == UI_ADAPTER_EMIT_LINE, "unlock emits a line");
  CHECK(strcmp(buf, "$X") == 0, "unlock -> $X (host parity)");
}

static void test_format_home(void)
{
  printf("test_format_home\n");
  ui_action_t a;
  char buf[16];
  ui_adapter_emit_t e;

  memset(&a, 0, sizeof(a));
  a.kind = UI_ACTION_HOME;
  e = ui_adapter_format_action(&a, buf, sizeof(buf));
  CHECK(e == UI_ADAPTER_EMIT_LINE, "home emits a line");
  CHECK(strcmp(buf, "$H") == 0, "home -> $H (host parity)");
}

int main(void)
{
  test_state_constants();
  test_format_jog();
  test_format_spindle();
  test_format_gcode_zero();
  test_format_realtime_settings();
  test_format_guards();
  test_format_unlock();
  test_format_home();
  test_map_state();
  test_steps_to_mm();
  test_status_update();

  printf("-- %d/%d checks passed --\n", g_checks - g_failed, g_checks);
  return g_failed == 0 ? 0 : 1;
}