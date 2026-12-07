/*
  air_assist.c — see air_assist.h. Part of open-genmitsu. GPLv3.

  This is the canonical open-genmitsu feature: the stock firmware couples the
  spindle bits to the PA11 air-assist output (M3/M4 energise it — a known stock
  quirk, docs/spec/03 §3, 05 §1). Our board re-uses that output as a motor
  direction-reverse relay, so the mapping is configurable and M4-driven by
  default (RELAY_FWD_REV).
*/
#include "air_assist.h"

bool air_assist_compute(air_assist_mode_t mode, air_assist_inputs_t in)
{
  switch (mode) {
    case AIR_ASSIST_OFF:
      return false;

    case AIR_ASSIST_LASER:
      /* Stock vendor coupling: spindle CW or CCW energises the output. */
      return in.spindle_cw || in.spindle_ccw;

    case AIR_ASSIST_RELAY_FWD_REV:
      /* Our board's headline fix: M4 (reverse/CCW) drives the relay; M3 does not. */
      return in.spindle_ccw;

    case AIR_ASSIST_M8_FOLLOW:
      return in.coolant_flood;

    default:
      return false;
  }
}

void air_assist_apply(air_assist_mode_t mode, air_assist_inputs_t in, air_assist_write_fn write)
{
  if (write != NULL) {
    write(air_assist_compute(mode, in));
  }
}