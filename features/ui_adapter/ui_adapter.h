/*
  ui_adapter.h — hardware-agnostic bridge: panel UI intent <-> grbl
  (panel milestone, grbl-integration step).

  The panel UI (features/ui + the board panel module) stays grbl-free by
  contract (spec 19 §2): it emits ui_action_t intents and renders a
  ui_status_t snapshot. This adapter is the thin, pure mapping layer between
  the two:

    OUTBOUND  ui_adapter_format_action():  ui_action_t -> a plain G-code line
              (buf, no trailing newline — the glue injects it through the RX
              ring, the exact path host input takes, so grbl's own parsing and
              alarm lockout still apply) or an emit code for the realtime
              intents (which set the same EXEC flags grbl's RX ISR sets for
              0x18 / feed-hold / '?').

    INBOUND   ui_adapter_status_update():  a machine snapshot (grbl state bits,
              positions in steps, steps/mm, pin states) -> ui_status_t, using
              grbl's own WPos formula (report.c: WPos = machine - (coord_system
              + coord_offset [+ tool_length_offset on the TLO axis]), converted
              steps -> mm.

  Design rules (same discipline as the rest of features/):
    - NO grbl headers, NO hardware: pure functions over plain structs, so the
      whole module is host-unit-testable and cannot drive anything by itself.
    - INTEGER-ONLY number formatting (round-5 rule, spec 19 §6): newlib-nano
      silently drops %f/%e/%g, so floats are rendered with a bounded
      fixed-point formatter; no float printf anywhere in firmware-linked code.
    - BOUNDED 32-bit math (round-5 size rule): no 64-bit divisions (they pull
      libgcc helpers); float math is fine (grbl itself is float-heavy and the
      Cortex-M3 soft-float helpers are already linked).
    - The grbl STATE_* bit flags are mirrored as ADAPTER_STATE_* constants
      (grbl is a pinned, unmodified submodule — if the submodule is ever
      bumped, re-verify these against grbl's system.h; the host test pins
      them too).

  Part of open-genmitsu. GPLv3.
*/
#ifndef UI_ADAPTER_H
#define UI_ADAPTER_H

#include <stdint.h>
#include <stdbool.h>
#include "ui_types.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ---- grbl state flags mirrored from grbl system.h (see header note) ---- */
#define ADAPTER_STATE_ALARM       (1u << 0)
#define ADAPTER_STATE_CHECK_MODE  (1u << 1)
#define ADAPTER_STATE_HOMING      (1u << 2)
#define ADAPTER_STATE_CYCLE       (1u << 3)
#define ADAPTER_STATE_HOLD        (1u << 4)
#define ADAPTER_STATE_JOG         (1u << 5)
#define ADAPTER_STATE_SAFETY_DOOR (1u << 6)
#define ADAPTER_STATE_SLEEP       (1u << 7)

/* ---- what an action maps to ---- */
typedef enum {
  UI_ADAPTER_EMIT_NONE = 0,          /* nothing to send (unmapped setting etc.) */
  UI_ADAPTER_EMIT_LINE,              /* buf holds a NUL-terminated line (no newline) */
  UI_ADAPTER_EMIT_REALTIME_RESET,    /* == host 0x18: mc_reset()                  */
  UI_ADAPTER_EMIT_REALTIME_FEED_HOLD,/* == host feed-hold: EXEC_FEED_HOLD flag    */
  UI_ADAPTER_EMIT_REALTIME_STATUS,   /* == host '?': EXEC_STATUS_REPORT flag      */
} ui_adapter_emit_t;

/* Map one ui_action_t to grbl input.
   - EMIT_LINE: buf receives the command line WITHOUT a trailing newline (the
     glue appends it; see serial_inject_line). Lines are printable ASCII and
     never contain grbl realtime characters.
   - The realtime/status emits carry no payload; the glue sets the matching
     EXEC flag (or calls mc_reset) exactly like grbl's RX ISR does.
   - Settings mapping (v1): only UI_SETTING_SPINDLE_RPM has a grbl 1.1h home
     ($30, max spindle RPM, clamped 0..65535). The other four vendor settings
     have no grbl equivalent — they return EMIT_NONE and stay panel-local
     (persistence is the M3 / ledger A17 seam; documented in spec 19).
   Returns EMIT_NONE on bad input, buffer overflow, or an unmapped action. */
ui_adapter_emit_t ui_adapter_format_action(const ui_action_t *action,
                                           char *buf, uint16_t cap);

/* ---- inbound: machine snapshot -> ui_status_t ---- */
typedef struct {
  uint8_t  grbl_state;        /* sys.state — grbl STATE_* bitflags             */
  int32_t  machine_steps[UI_AXIS_COUNT];  /* sys_position, machine steps       */
  float    wco_steps[UI_AXIS_COUNT];      /* work-coordinate offset, steps     */
                                          /* (glue assembles per grbl report.c:*/
                                          /*  coord_system + coord_offset      */
                                          /*  [+ tool_length_offset on TLO])   */
  float    steps_per_mm[UI_AXIS_COUNT];   /* $100-$102                         */
  uint8_t  limit_mask;        /* raw limit-pin bits, bit0/1/2 = X/Y/Z          */
  bool     estop_pressed;     /* E-stop pin active (physical, overrides state) */
  bool     sd_inserted;       /* SD present (v1 firmware: always false)        */
  bool     homed;             /* a homing cycle has completed (glue-tracked)   */
  uint8_t  override_pct;      /* feed override % (sys.f_override * 100)        */
  bool     spindle_on;        /* last COMMANDED spindle state (glue-tracked)   */
  uint16_t spindle_rpm;       /* last COMMANDED S                               */
  float    feed_mm_min;       /* last COMMANDED jog feed (glue-tracked)        */
} ui_adapter_machine_t;

/* grbl STATE_* bitflags -> {alarm, mstate} priority mapping.
   Alarm/sleep win (motion locked out), then door/hold, then jog, then
   cycle/homing (both are "running"), else idle/check-mode. Sleep maps to
   alarm: steppers de-energized, position not trustworthy — gating motion is
   the safe reading (sleep is not used by this firmware; kept for parity). */
void ui_adapter_map_state(uint8_t grbl_state, bool *alarm,
                          ui_machine_state_t *mstate);

/* steps -> mm with a guard (steps_per_mm <= 0 or NaN yields 0.0, never a
   divide-by-zero/NaN into the DRO). */
float ui_adapter_steps_to_mm(float steps, float steps_per_mm);

/* Fill a ui_status_t from the snapshot. alarm = mapped-state alarm OR the
   physical E-stop (the pin wins — an E-stop press is an alarm even if grbl
   has not latched yet). limit_pins is masked to the three axis bits. */
void ui_adapter_status_update(ui_status_t *status,
                              const ui_adapter_machine_t *machine);

#ifdef __cplusplus
}
#endif

#endif /* UI_ADAPTER_H */