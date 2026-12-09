/*
  board_defaults.c — 3018-ProVer-V2 machine default block. See board_defaults.h.

  Values = vendor live `$$` snapshot (spec 08 §5, captured 2025-12-06) minus
  upstream-identical settings, per the owner's bake list (spec 08 §4) with two
  documented deltas:

    - `$3` (dir invert) stays 0, NOT the vendor's 2: our `$3` consumes native
      grbl semantics, and the owner's trusted Candle setup inverts only Z —
      the vendor's `$3=2` never produced a Y inversion the operator saw (the
      vendor fw's `$3` handling evidently deviates). Z inversion is applied at
      runtime by the stepper engine OR'ing BOARD_DIR_INVERT_AXIS_MASK (A14).
      Ledger: verify Y direction on the first motion test; if the vendor
      machine's Y was in fact inverted, `$$3=2` is a one-command fix.
    - `$23` (homing dir mask) ships 7, not the vendor's 3 — corrected homing
      per spec 07 / decision log.

  Part of open-genmitsu. GPLv3.
*/
#include "board_defaults.h"

#include "grbl.h"        /* settings_t, settings, BITFLAG_*, X_AXIS */
#include "board_config.h"

/* grbl's settings.c defines `defaults` but no header declares it (it is
   settings.c-internal upstream). __flash is empty on ARM (avr/pgmspace.h
   shim) -> plain const object; links against grbl settings.o. */
extern const settings_t defaults;
/* Same story: settings.c defines write_global_settings() with no header
   declaration. Declared (void) here; the settings.c definition uses K&R (). */
extern void write_global_settings(void);

/* Field-wise exact compare. Floats are ==-safe here: both sides are verbatim
   copies of the same literals (no arithmetic), so bit-identical. */
static uint8_t f_eq(float a, float b) { return a == b; }

uint8_t board_settings_are_generic_defaults(void)
{
  const settings_t *s = &settings;
  const settings_t *d = &defaults;

  if (s->pulse_microseconds   != d->pulse_microseconds)   { return 0; }
  if (s->stepper_idle_lock_time != d->stepper_idle_lock_time) { return 0; }
  if (s->step_invert_mask     != d->step_invert_mask)     { return 0; }
  if (s->dir_invert_mask      != d->dir_invert_mask)      { return 0; }
  if (s->status_report_mask   != d->status_report_mask)   { return 0; }
  if (!f_eq(s->junction_deviation, d->junction_deviation)) { return 0; }
  if (!f_eq(s->arc_tolerance, d->arc_tolerance))          { return 0; }
  if (!f_eq(s->rpm_max, d->rpm_max))                      { return 0; }
  if (!f_eq(s->rpm_min, d->rpm_min))                      { return 0; }
  if (s->homing_dir_mask      != d->homing_dir_mask)      { return 0; }
  if (!f_eq(s->homing_feed_rate, d->homing_feed_rate))    { return 0; }
  if (!f_eq(s->homing_seek_rate, d->homing_seek_rate))    { return 0; }
  if (s->homing_debounce_delay != d->homing_debounce_delay) { return 0; }
  if (!f_eq(s->homing_pulloff, d->homing_pulloff))        { return 0; }
  if (s->flags != d->flags)                               { return 0; }
  for (int i = 0; i < N_AXIS; i++) {
    if (!f_eq(s->steps_per_mm[i],  d->steps_per_mm[i]))   { return 0; }
    if (!f_eq(s->max_rate[i],      d->max_rate[i]))       { return 0; }
    if (!f_eq(s->acceleration[i],  d->acceleration[i]))   { return 0; }
    if (!f_eq(s->max_travel[i],    d->max_travel[i]))     { return 0; }
  }
  return 1;
}

void board_seed_defaults_if_generic(void)
{
  if (!board_settings_are_generic_defaults()) { return; }  /* user-saved: keep */

  settings = defaults;   /* start from grbl's compiled GENERIC defaults */

  /* --- Machine block (spec 08 §5/§6; see file header for the $3/$23 deltas) --- */
  settings.steps_per_mm[X_AXIS] = 800.0;    /* $100-102 */
  settings.steps_per_mm[Y_AXIS] = 800.0;
  settings.steps_per_mm[Z_AXIS] = 800.0;
  settings.max_rate[X_AXIS] = 2000.0;       /* $110-112 mm/min */
  settings.max_rate[Y_AXIS] = 2000.0;
  settings.max_rate[Z_AXIS] = 2000.0;
  settings.acceleration[X_AXIS] = 50.0*60.0*60.0;  /* $120-122 = 50 mm/s^2 */
  settings.acceleration[Y_AXIS] = 50.0*60.0*60.0;
  settings.acceleration[Z_AXIS] = 50.0*60.0*60.0;
  settings.max_travel[X_AXIS] = -300.0;     /* $130-132; NEGATIVE per grbl convention */
  settings.max_travel[Y_AXIS] = -200.0;
  settings.max_travel[Z_AXIS] = -80.0;
  settings.rpm_max = 10000.0;               /* $30 */
  /* $5/$6 inverted NC optos + probe; $21 hard limits; $22 homing enabled.
     Other flag bits stay at the GENERIC defaults ($4/$20/$32 = 0 = vendor). */
  settings.flags |= BITFLAG_INVERT_LIMIT_PINS | BITFLAG_INVERT_PROBE_PIN |
                    BITFLAG_HARD_LIMIT_ENABLE | BITFLAG_HOMING_ENABLE;
  settings.homing_dir_mask = 7;             /* $23: corrected homing (spec 07) */
  settings.homing_feed_rate = 100.0;        /* $24 mm/min */
  settings.homing_pulloff = 2.0;            /* $27 mm */
  /* $3 dir_invert stays 0 (file header); Z rides the runtime board mask (A14). */

  write_global_settings();  /* persist; block-write auto-commits the flash page */
}