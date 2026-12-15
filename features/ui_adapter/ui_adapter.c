/*
  ui_adapter.c — hardware-agnostic panel-UI <-> grbl mapping (see ui_adapter.h).

  Pure functions only: no grbl headers, no hardware, no globals. Everything
  here is host-unit-testable (test/host/test_ui_adapter.c) and cannot drive
  anything by itself — the firmware glue (hal/gd32f103/ui_machine_gd32.c) is
  what connects these mappings to grbl's RX ring / EXEC flags and the live
  machine state.

  Number formatting follows the round-5 rules (spec 19 §6): integer-only
  fixed-point rendering (newlib-nano silently drops %f/%e/%g) and bounded
  32-bit math (no 64-bit divisions -> no libgcc helper pulls).

  Part of open-genmitsu. GPLv3.
*/
#include "ui_adapter.h"

/* ---- tiny bounded string builder (no printf — round-5 rules) ---- */
typedef struct {
  char    *buf;
  uint16_t cap;   /* total buffer size incl. NUL */
  uint16_t n;     /* chars written so far (excl. NUL) */
  bool     ok;    /* cleared on overflow; caller must check before use */
} sb_t;

static void sb_init(sb_t *s, char *buf, uint16_t cap)
{
  s->buf = buf; s->cap = cap; s->n = 0; s->ok = (buf != NULL && cap > 0);
  if (s->ok) { s->buf[0] = '\0'; }
}

static void sb_add(sb_t *s, const char *str)
{
  if (!s->ok || str == NULL) { return; }
  while (*str != '\0') {
    if (s->n + 1u >= s->cap) { s->ok = false; return; }
    s->buf[s->n++] = *str++;
  }
  s->buf[s->n] = '\0';
}

static void sb_add_ch(sb_t *s, char c)
{
  if (!s->ok) { return; }
  if (s->n + 1u >= s->cap) { s->ok = false; return; }
  s->buf[s->n++] = c;
  s->buf[s->n] = '\0';
}

/* Integer-only fixed-point formatter: render v with `dec` fractional digits
   (dec clamped to 2 — the round-5 display rule) into buf. Returns false on
   out-of-range input (|v| >= 1e6, incl. NaN via the comparison) or if buf is
   too small; buf is left untouched in that case. 32-bit bounded: the scaled
   value must fit uint32 (guarded by the range check: 999999 * 100 < 2^32). */
static bool fmt_fixed(char *buf, uint16_t cap, float v, uint8_t dec)
{
  if (buf == NULL || cap == 0 || dec > 2) { return false; }
  if (!(v >= -999999.0f && v <= 999999.0f)) { return false; } /* also catches NaN */

  bool neg = (v < 0.0f);
  if (neg) { v = -v; }

  uint32_t scale = 1u;
  for (uint8_t i = 0; i < dec; i++) { scale *= 10u; }
  uint32_t rounded = (uint32_t)(v * (float)scale + 0.5f);
  uint32_t ip = rounded / scale;
  uint32_t fp = rounded % scale;

  sb_t s;
  sb_init(&s, buf, cap);
  if (neg) { sb_add_ch(&s, '-'); }
  /* integer part, most-significant first (reverse into a small stack buf) */
  char digits[12];
  uint16_t d = 0;
  do { digits[d++] = (char)('0' + (ip % 10u)); ip /= 10u; } while (ip != 0u);
  while (d != 0u) { sb_add_ch(&s, digits[--d]); }
  if (dec > 0) {
    sb_add_ch(&s, '.');
    uint32_t div = scale / 10u;
    for (uint8_t i = 0; i < dec; i++) {
      sb_add_ch(&s, (char)('0' + (fp / div) % 10u));
      div /= 10u;
    }
  }
  return s.ok;
}

/* ---- outbound: ui_action_t -> grbl input ---- */
ui_adapter_emit_t ui_adapter_format_action(const ui_action_t *action,
                                           char *buf, uint16_t cap)
{
  if (action == NULL || buf == NULL || cap == 0) { return UI_ADAPTER_EMIT_NONE; }
  buf[0] = '\0';

  switch (action->kind) {

  case UI_ACTION_JOG: {
    /* "$J=G91 X-1.00 F1200" — single-axis incremental jog at the panel's
       jog feed. F is omitted when the feed is not positive (grbl then keeps
       the current feed mode). */
    if (action->axis >= UI_AXIS_COUNT) { return UI_ADAPTER_EMIT_NONE; }
    char dist[12];
    if (!fmt_fixed(dist, sizeof(dist), action->dist_mm, 2)) { return UI_ADAPTER_EMIT_NONE; }
    sb_t s;
    sb_init(&s, buf, cap);
    sb_add(&s, "$J=G91 ");
    sb_add_ch(&s, "XYZ"[action->axis]);
    if (action->sign < 0) { sb_add_ch(&s, '-'); }
    sb_add(&s, dist);
    if (action->feed_mm_min > 0.0f) {
      char feed[12];
      if (!fmt_fixed(feed, sizeof(feed), action->feed_mm_min, 0)) { return UI_ADAPTER_EMIT_NONE; }
      sb_add(&s, " F");
      sb_add(&s, feed);
    }
    return s.ok ? UI_ADAPTER_EMIT_LINE : UI_ADAPTER_EMIT_NONE;
  }

  case UI_ACTION_SPINDLE: {
    /* M3 (CW) / M4 (CCW) with the commanded S, or M5 to stop. The spindle
       reverse gate (UI_ENABLE_SPINDLE_REVERSE) is a UI-side visibility
       decision; both M-codes are valid grbl either way. */
    sb_t s;
    sb_init(&s, buf, cap);
    if (!action->spindle_on) {
      sb_add(&s, "M5");
      return s.ok ? UI_ADAPTER_EMIT_LINE : UI_ADAPTER_EMIT_NONE;
    }
    sb_add_ch(&s, 'M');
    sb_add_ch(&s, action->spindle_cw ? '3' : '4');
    /* S word: uint16 -> plain integer digits (no formatter needed). */
    sb_add(&s, " S");
    {
      uint16_t v = action->spindle_rpm;
      char digits[6];
      uint16_t d = 0;
      do { digits[d++] = (char)('0' + (v % 10u)); v = (uint16_t)(v / 10u); } while (v != 0u);
      while (d != 0u) { sb_add_ch(&s, digits[--d]); }
    }
    return s.ok ? UI_ADAPTER_EMIT_LINE : UI_ADAPTER_EMIT_NONE;
  }

  case UI_ACTION_GCODE: {
    /* Passthrough (e.g. the probe cycle string). The line goes through
       grbl's normal parser, so alarm lockout / syntax checks still apply. */
    if (action->gcode == NULL || action->gcode[0] == '\0') { return UI_ADAPTER_EMIT_NONE; }
    sb_t s; sb_init(&s, buf, cap);
    sb_add(&s, action->gcode);
    return s.ok ? UI_ADAPTER_EMIT_LINE : UI_ADAPTER_EMIT_NONE;
  }

  case UI_ACTION_ZERO: {
    /* "G92 X0 Y0 Z0" subset per the axis mask — temporary zero at the current
       position (machine home kept; G92.1 restores the WCS). */
    sb_t s; sb_init(&s, buf, cap);
    sb_add(&s, "G92");
    bool any = false;
    if (action->zero_axes & UI_ZERO_AXIS_X) { sb_add(&s, " X0"); any = true; }
    if (action->zero_axes & UI_ZERO_AXIS_Y) { sb_add(&s, " Y0"); any = true; }
    if (action->zero_axes & UI_ZERO_AXIS_Z) { sb_add(&s, " Z0"); any = true; }
    if (!any) { return UI_ADAPTER_EMIT_NONE; }
    return s.ok ? UI_ADAPTER_EMIT_LINE : UI_ADAPTER_EMIT_NONE;
  }

  case UI_ACTION_ZERO_CLEAR: {
    sb_t s; sb_init(&s, buf, cap);
    sb_add(&s, "G92.1");
    return s.ok ? UI_ADAPTER_EMIT_LINE : UI_ADAPTER_EMIT_NONE;
  }

  case UI_ACTION_REALTIME:
    /* No line: the glue sets the same flag grbl's RX ISR sets for the
       matching host character (0x18 / feed-hold). */
    return (action->realtime == UI_RT_RESET)
             ? UI_ADAPTER_EMIT_REALTIME_RESET
             : UI_ADAPTER_EMIT_REALTIME_FEED_HOLD;

  case UI_ACTION_STATUS_REQ:
    /* Host '?' equivalent: request one status report via the EXEC flag. */
    return UI_ADAPTER_EMIT_REALTIME_STATUS;

  case UI_ACTION_SETTINGS: {
    /* v1 mapping: spindle RPM -> $30 (max spindle RPM, grbl clamps S to it).
       The other four vendor settings have no grbl 1.1h equivalent — they stay
       panel-local for now (M3 / ledger A17 seam). */
    if (action->setting_id != UI_SETTING_SPINDLE_RPM) { return UI_ADAPTER_EMIT_NONE; }
    float v = action->setting_value;
    if (!(v > 0.0f)) { v = 0.0f; }          /* also catches NaN */
    if (v > 65535.0f) { v = 65535.0f; }     /* $30 valid range */
    char num[8];
    if (!fmt_fixed(num, sizeof(num), v, 0)) { return UI_ADAPTER_EMIT_NONE; }
    sb_t s; sb_init(&s, buf, cap);
    sb_add(&s, "$30=");
    sb_add(&s, num);
    return s.ok ? UI_ADAPTER_EMIT_LINE : UI_ADAPTER_EMIT_NONE;
  }

  case UI_ACTION_UNLOCK: {
    /* RECOVERY (owner 2026-12-12): clear grbl's alarm lock — host-$X parity,
       emitted as a normal line so grbl's parser/lockout applies unchanged.
       $X is verified present in grbl 1.1h (system.c case 'X': ALARM -> IDLE,
       "Disable alarm lock"); RT reset is NOT an unlock — grbl's reset loop
       preserves sys.state and protocol_main_loop re-latches STATE_ALARM
       (owner bench 2026-12-13, finding 4).
       This is the one motion-adjacent command that MUST pass ui_emit_action's
       alarm gate: it IS the recovery path (ui.c gates only JOG/SPINDLE/GCODE).
       SAFETY (owner's invariant): unlocking grbl does NOT enable panel motion
       while a physical E-stop is held — ui_adapter_status_update ORs the E-stop
       pin into status.alarm ("physical E-stop wins"), so the gate keeps dropping
       JOG (and any future MPG intent) until the pin releases. No software
       override of a physical safety switch. */
    sb_t s; sb_init(&s, buf, cap);
    sb_add(&s, "$X");
    return s.ok ? UI_ADAPTER_EMIT_LINE : UI_ADAPTER_EMIT_NONE;
  }

  case UI_ACTION_HOME: {
    /* RECOVERY/op (owner 2026-12-12): homing cycle — host-$H parity. Drives the
       axes to their limit switches (establishes machine position; clears the
       homing-init lock). NOT alarm-gated in ui.c (it IS the homing-lock
       recovery, like UNLOCK); the glue additionally drops it while the physical
       E-stop pin is held — no motion against a depressed E-stop (owner
       invariant). Real motion: bench-gated per the bring-up ledger. */
    sb_t s; sb_init(&s, buf, cap);
    sb_add(&s, "$H");
    return s.ok ? UI_ADAPTER_EMIT_LINE : UI_ADAPTER_EMIT_NONE;
  }

  case UI_ACTION_NONE:
  default:
    return UI_ADAPTER_EMIT_NONE;
  }
}

/* ---- inbound: machine snapshot -> ui_status_t ---- */
void ui_adapter_map_state(uint8_t grbl_state, bool *alarm,
                          ui_machine_state_t *mstate)
{
  if (alarm == NULL || mstate == NULL) { return; }
  uint8_t s = grbl_state;
  /* Priority: alarm/sleep (motion locked out) > door/hold > jog >
     cycle/homing (running) > idle/check-mode. */
  if ((s & (uint8_t)(ADAPTER_STATE_ALARM | ADAPTER_STATE_SLEEP)) != 0u) {
    *alarm = true;
    *mstate = UI_MSTATE_ALARM;
  } else if ((s & (uint8_t)(ADAPTER_STATE_SAFETY_DOOR | ADAPTER_STATE_HOLD)) != 0u) {
    *alarm = false;
    *mstate = UI_MSTATE_HOLD;
  } else if ((s & (uint8_t)ADAPTER_STATE_JOG) != 0u) {
    *alarm = false;
    *mstate = UI_MSTATE_JOG;
  } else if ((s & (uint8_t)(ADAPTER_STATE_CYCLE | ADAPTER_STATE_HOMING)) != 0u) {
    *alarm = false;
    *mstate = UI_MSTATE_RUN;
  } else {
    *alarm = false;
    *mstate = UI_MSTATE_IDLE;   /* plain idle, or check-mode (no motion) */
  }
}

float ui_adapter_steps_to_mm(float steps, float steps_per_mm)
{
  /* Guard: non-positive or NaN steps/mm yields 0.0 — the DRO must never see
     a divide-by-zero or NaN. (steps comes from int32 in practice, so it is
     never NaN here.) */
  if (!(steps_per_mm > 0.0f)) { return 0.0f; }
  return steps / steps_per_mm;
}

void ui_adapter_status_update(ui_status_t *status,
                              const ui_adapter_machine_t *machine)
{
  if (status == NULL || machine == NULL) { return; }

  ui_adapter_map_state(machine->grbl_state, &status->alarm, &status->mstate);
  /* The physical E-stop wins: a held E-stop is an alarm even before grbl
     latches (and matches the uitest harness semantics the owner bench-verified). */
  if (machine->estop_pressed) { status->alarm = true; }

  for (int i = 0; i < UI_AXIS_COUNT; i++) {
    float spm = machine->steps_per_mm[i];
    status->mpos[i] = ui_adapter_steps_to_mm((float)machine->machine_steps[i], spm);
    float wco = machine->wco_steps[i];
    status->wpos[i] = ui_adapter_steps_to_mm((float)machine->machine_steps[i] - wco, spm);
    status->wco[i]  = ui_adapter_steps_to_mm(wco, spm);
  }

  status->feed_mm_min  = machine->feed_mm_min;
  status->spindle_rpm  = machine->spindle_rpm;
  status->spindle_on   = machine->spindle_on;
  status->override_pct = machine->override_pct;
  status->limit_pins   = (uint8_t)(machine->limit_mask & 0x07u);
  status->estop_pressed = machine->estop_pressed;
  status->sd_inserted  = machine->sd_inserted;
  status->homed        = machine->homed;
}