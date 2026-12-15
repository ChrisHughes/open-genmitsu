/*
  motion_gate.c — see motion_gate.h. Pure policy + gated emit, no hardware.

  Part of open-genmitsu. GPLv3.
*/
#include "motion_gate.h"

bool motion_gate_allows(bool alarm, ui_action_kind_t kind)
{
  if (alarm) {
    switch (kind) {
      case UI_ACTION_JOG:
      case UI_ACTION_SPINDLE:
      case UI_ACTION_GCODE:
        return false;   /* motion/energizing: suppressed until the fault clears */
      default:
        return true;    /* recovery + non-motion: never gated (no deadlock)     */
    }
  }
  return true;
}

void motion_gate_init(motion_gate_t *gate, motion_gate_sink_t sink, void *sink_user)
{
  if (gate == NULL) { return; }
  gate->sink      = sink;
  gate->sink_user = sink_user;
  gate->alarm     = false;
}

void motion_gate_set_alarm(motion_gate_t *gate, bool alarm)
{
  if (gate == NULL) { return; }
  gate->alarm = alarm;
}

void motion_gate_emit(motion_gate_t *gate, const ui_action_t *action)
{
  if (gate == NULL || gate->sink == NULL || action == NULL) { return; }
  if (!motion_gate_allows(gate->alarm, action->kind)) { return; }
  gate->sink(gate->sink_user, action);
}