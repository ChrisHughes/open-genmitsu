/*
  motion_gate.h — hardware-agnostic motion-permission gate (architectural
  seam fix, owner 2026-12-14).

  WHY THIS MODULE EXISTS
  ----------------------
  The rule "no motion while the machine is in alarm / against a held E-stop"
  is a MACHINE-SAFETY policy, not a UI concern. It used to live inline inside
  the UI core (features/ui/ui.c::ui_emit_action), which forced every motion
  source — including the MPG pendant — to route through a UI function to get
  the lockout. That coupling did not scale: hostlink jog, SD-run, and a rich
  pendant would each either borrow the UI emit path (spreading the dependency)
  or duplicate the gate (a safety hazard). This module is the single home of
  the policy: one predicate, one gated emit, shared by every source.

  LAYERING (spec 10 §4c; same discipline as features/ui_adapter + features/mpg):
    - Pure: no grbl headers, no hardware, no board facts. Host-unit-testable
      (test/host/test_motion_gate.c). Cannot drive anything by itself.
    - It operates on ui_action_t — the shared action vocabulary (features/ui/
      ui_types.h, a contract header) — so it stays a peer of the UI, not a
      dependency of it. The UI's ui_emit_action is now a thin shim over
      motion_gate_allows(); the MPG calls motion_gate_emit() directly with a
      glue-owned motion_gate_t and never touches ui_t.
    - Defense in depth: this gate is layer 1. grbl's own STATE_ALARM lockout
      (the RX/parser path) remains the ultimate authority, so a stale alarm
      snapshot here can never authorize motion on its own.

  POLICY (mirrors the round-4c safety model, owner 2026-12-12):
    While `alarm` is up, motion/energizing intents (JOG / SPINDLE / GCODE) are
    DROPPED — the fault must actually clear before any CNC operation. Recovery
    + non-motion intents (UNLOCK / HOME / REALTIME / SETTINGS / ZERO / ...)
    are never gated, so nothing deadlocks. HOME's physical E-stop check lives
    in the glue's sink (on_action), not here — this gate is state-agnostic.

  Part of open-genmitsu. GPLv3.
*/
#ifndef MOTION_GATE_H
#define MOTION_GATE_H

#include <stdbool.h>
#include "ui_types.h"   /* ui_action_t / ui_action_kind_t (shared contract) */

#ifdef __cplusplus
extern "C" {
#endif

/* Pure motion-permission policy — the single source of truth for "may this
   action reach the machine right now?". Returns false (drop) only for the
   motion/energizing intents while `alarm` is up; everything else passes.
   Host-testable in isolation. */
bool motion_gate_allows(bool alarm, ui_action_kind_t kind);

/* ---- gated-emit context (owned by the integrator, e.g. the HAL glue) ---- */

/* Where allowed actions go — the same shape as the UI's action sink, so an
   inject callback (e.g. the glue's on_action) plugs straight in. */
typedef void (*motion_gate_sink_t)(void *user, const ui_action_t *action);

typedef struct {
  motion_gate_sink_t sink;   /* allowed actions are forwarded here */
  void *sink_user;           /* passed back to sink                */
  bool alarm;                /* motion lockout (grbl alarm OR E-stop pin) */
} motion_gate_t;

/* Bind the sink + start with the lockout clear. Null-safe. */
void motion_gate_init(motion_gate_t *gate, motion_gate_sink_t sink, void *sink_user);

/* Publish the current motion-lockout state (the integrator keeps this in sync
   with the same alarm value it shows the operator). Null-safe. */
void motion_gate_set_alarm(motion_gate_t *gate, bool alarm);

/* Gated emit: drop motion intents while the lockout is up (motion_gate_allows),
   else forward to the sink. Null-safe (no-op on a null gate / sink / action). */
void motion_gate_emit(motion_gate_t *gate, const ui_action_t *action);

#ifdef __cplusplus
}
#endif

#endif /* MOTION_GATE_H */