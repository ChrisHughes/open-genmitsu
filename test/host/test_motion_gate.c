/*
  test_motion_gate.c — host unit test for the motion-permission gate
  (features/motion_gate/motion_gate.c). Pure logic — no hardware, no grbl.

  Covers the alarm-lockout policy (the single source of truth shared by the
  panel's ui_emit_action shim and the MPG's direct gate emit), the gated emit
  (motion dropped / recovery passed while the lockout is up), and null safety.
*/
#include <stdio.h>
#include <string.h>
#include "motion_gate.h"

static int g_checks = 0;
static int g_fails  = 0;
static void check(int cond, const char *msg)
{
  g_checks++;
  if (!cond) { g_fails++; printf("FAIL: %s\n", msg); }
}

/* ---- recording sink ---- */
static int g_sink_calls = 0;
static ui_action_kind_t g_last_kind = UI_ACTION_NONE;
static void rec_sink(void *user, const ui_action_t *a)
{
  (void)user;
  g_sink_calls++;
  g_last_kind = a->kind;
}

static ui_action_t make_action(ui_action_kind_t kind)
{
  ui_action_t a;
  memset(&a, 0, sizeof(a));
  a.kind = kind;
  return a;
}

int main(void)
{
  /* ---- policy: no alarm -> every intent passes ---- */
  check(motion_gate_allows(false, UI_ACTION_JOG),       "no alarm: JOG allowed");
  check(motion_gate_allows(false, UI_ACTION_SPINDLE),   "no alarm: SPINDLE allowed");
  check(motion_gate_allows(false, UI_ACTION_GCODE),     "no alarm: GCODE allowed");
  check(motion_gate_allows(false, UI_ACTION_UNLOCK),    "no alarm: UNLOCK allowed");
  check(motion_gate_allows(false, UI_ACTION_HOME),      "no alarm: HOME allowed");
  check(motion_gate_allows(false, UI_ACTION_REALTIME),  "no alarm: REALTIME allowed");
  check(motion_gate_allows(false, UI_ACTION_SETTINGS),  "no alarm: SETTINGS allowed");
  check(motion_gate_allows(false, UI_ACTION_ZERO),      "no alarm: ZERO allowed");

  /* ---- policy: alarm up -> motion dropped, recovery/non-motion passes ---- */
  check(!motion_gate_allows(true, UI_ACTION_JOG),       "alarm: JOG dropped");
  check(!motion_gate_allows(true, UI_ACTION_SPINDLE),   "alarm: SPINDLE dropped");
  check(!motion_gate_allows(true, UI_ACTION_GCODE),     "alarm: GCODE dropped");
  check(motion_gate_allows(true, UI_ACTION_UNLOCK),     "alarm: UNLOCK passes (recovery)");
  check(motion_gate_allows(true, UI_ACTION_HOME),       "alarm: HOME passes");
  check(motion_gate_allows(true, UI_ACTION_REALTIME),   "alarm: REALTIME passes");
  check(motion_gate_allows(true, UI_ACTION_SETTINGS),   "alarm: SETTINGS passes");
  check(motion_gate_allows(true, UI_ACTION_ZERO),       "alarm: ZERO passes");
  check(motion_gate_allows(true, UI_ACTION_ZERO_CLEAR), "alarm: ZERO_CLEAR passes");
  check(motion_gate_allows(true, UI_ACTION_STATUS_REQ), "alarm: STATUS_REQ passes");

  /* ---- gated emit ---- */
  motion_gate_t gate;
  motion_gate_init(&gate, rec_sink, NULL);
  check(!gate.alarm, "init: lockout starts clear");

  const ui_action_t jog    = make_action(UI_ACTION_JOG);
  const ui_action_t unlock = make_action(UI_ACTION_UNLOCK);

  motion_gate_set_alarm(&gate, false);
  g_sink_calls = 0;
  motion_gate_emit(&gate, &jog);
  check(g_sink_calls == 1 && g_last_kind == UI_ACTION_JOG,
        "emit (clear): JOG forwarded to sink");

  motion_gate_set_alarm(&gate, true);
  g_sink_calls = 0;
  motion_gate_emit(&gate, &jog);
  check(g_sink_calls == 0, "emit (alarm): JOG dropped, sink untouched");
  motion_gate_emit(&gate, &unlock);
  check(g_sink_calls == 1 && g_last_kind == UI_ACTION_UNLOCK,
        "emit (alarm): UNLOCK forwarded to sink");

  /* ---- null safety (must not crash, must not reach the sink) ---- */
  motion_gate_emit(NULL, &jog);
  motion_gate_set_alarm(NULL, true);
  motion_gate_init(NULL, rec_sink, NULL);
  motion_gate_t nosink;
  motion_gate_init(&nosink, NULL, NULL);
  motion_gate_emit(&nosink, &jog);   /* null sink: no-op */
  motion_gate_emit(&gate, NULL);     /* null action: no-op */
  check(g_sink_calls == 1, "null safety: no-op paths did not reach the sink");

  printf("-- %d/%d checks passed --\n", g_checks - g_fails, g_checks);
  return g_fails ? 1 : 0;
}