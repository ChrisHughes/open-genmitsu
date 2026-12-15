/*
  spindle_gd32.c — GD32F103 native spindle/laser PWM driver (M2(c), ledger A19).

  Replaces grbl 1.1h's spindle_control.c (excluded from the build): implements
  grbl's spindle_control.h VARIABLE_SPINDLE API so the stepper engine, g-code
  parser, protocol, and status reports all link unchanged. The state/RPM logic is
  grbl's (parity); the hardware layer is TIM1 CH1 PWM on PA8 (the vendor's proven
  mechanism, spec 05) instead of AVR timer registers.

  Board topology (board_config.h): PA8 = the SINGLE spindle/laser PWM (TIM1_CH1;
  shared by the spindle motor + the laser — $32 changes duty SEMANTICS, not
  routing). There is NO spindle direction or enable pin: M3/M4 direction is the
  PA11 air-assist relay (features/air_assist, RELAY_FWD_REV), wired in the port
  layer. So this driver is speed-only and tracks state in software (report.c's
  spindle_get_state() has no direction pin to read).

  PWM geometry (vendor parity, spec 05): TIM1 on APB2 @ 72 MHz, PSC=71 -> 1 MHz,
  ARR=999 -> fixed 1 kHz carrier, 1000 duty levels; CCR1 = duty. grbl's 8-bit PWM
  (0-255) is scaled to TIM1's 0-999 (a per-segment call, so the scale is cheap).

  Polarity / mode: PWM mode 1; the output polarity (active-high default, CC1P=0)
  is the BOARD_SPINDLE_PWM_INVERT board_config knob, applied in the hardware
  layer (spindle_hw_gd32.c). Duty 0 drives the pin to the load-OFF level for
  EITHER polarity (fail-safe). The vendor fw uses "PWM mode 2" (spec 05); mode 1
  is the electrically-equivalent net behaviour (high duty proportional to CCR,
  off at 0). Polarity is a BENCH-VERIFY item (owner 2026-12-08: resolved by a
  real-hardware M3/M5 test, not a scope) — if the bench shows inverted power,
  flip the knob to 1 (a one-line config change, no code edit).

  Part of open-genmitsu. GPLv3.
*/
#include "grbl.h"             /* settings, sys, spindle_control.h, gcode.h, protocol.h */
#include "spindle_gd32.h"     /* pure math + TIM1 geometry + PWM model constants */
#include "spindle_hw_gd32.h"  /* TIM1/PA8 hardware layer (grbl-free; one init path) */
#include "air_assist_gd32.h"  /* PA11 air-assist / relay output (AIRASSIST_MODE) */

/* Software-tracked spindle state (no direction pin to read). Mirrors grbl's
   derived state: PWM actively driving (pwm != OFF) + last direction. Written
   from the step ISR (spindle_set_speed) and the main loop (spindle_set_state);
   single-byte writes are atomic on Cortex-M3, so no lock is needed. */
static uint8_t spindle_dir_ccw = 0;   /* 1 = last direction CCW (M4), 0 = CW (M3) */
static uint8_t spindle_running = 0;   /* 1 = PWM actively driving (pwm != OFF)    */

void spindle_init(void)
{
  /* TIM1 CH1 PWM bring-up (clock, 1 kHz carrier, spindle-pin AF, MOE, duty 0)
     lives in the grbl-free hardware layer so the bench image + this driver share
     ONE init path. Leaves the spindle OFF (duty 0). */
  spindle_gd32_hw_init();

  spindle_dir_ccw = 0;
  spindle_running = 0;
  spindle_stop();   /* grbl's spindle_init() ends with spindle_stop() */
}

uint8_t spindle_get_state(void)
{
  if (!spindle_running) { return SPINDLE_STATE_DISABLE; }
  return spindle_dir_ccw ? SPINDLE_STATE_CCW : SPINDLE_STATE_CW;
}

/* Disables the spindle output (0% duty -> pin at the load-OFF level) and clears
   the running flag. Called by spindle_init/spindle_set_state/mc_reset + the ISR. */
void spindle_stop(void)
{
  spindle_gd32_set_duty(0);
  spindle_running = 0;
}

/* Sets the spindle PWM from grbl's 8-bit value (0-255), scaled to TIM1 CCR1
   (0-999). Called by spindle_set_state() and the stepper ISR — kept small. */
void spindle_set_speed(uint8_t pwm_value)
{
  spindle_gd32_set_duty(spindle_gd32_duty_from_pwm(pwm_value));
  spindle_running = (pwm_value != SPINDLE_PWM_OFF_VALUE);
}

/* grbl's RPM -> 8-bit PWM (pure model in spindle_gd32.h) + the sys.spindle_speed
   side effect grbl's status reports / override logic depend on. */
uint8_t spindle_compute_pwm_value(float rpm)
{
  float eff_rpm;
  uint8_t pwm_value = spindle_gd32_rpm_to_pwm(rpm, settings.rpm_min, settings.rpm_max,
                                              sys.spindle_speed_ovr, &eff_rpm);
  sys.spindle_speed = eff_rpm;
  return pwm_value;
}

/* Immediately sets spindle running state + rpm via PWM. No direction pin on this
   board (M3/M4 direction = the PA11 air-assist relay, port layer), so we set
   speed + track direction in software. Mirrors grbl spindle_set_state(). */
void spindle_set_state(uint8_t state, float rpm)
{
  if (sys.abort) { return; }   /* block during abort */
  if (state == SPINDLE_DISABLE) {
    sys.spindle_speed = 0.0f;
    spindle_stop();
  } else {
    if (settings.flags & BITFLAG_LASER_MODE) {
      if (state == SPINDLE_ENABLE_CCW) { rpm = 0.0f; }   /* laser: CCW = off */
    }
    spindle_dir_ccw = (state == SPINDLE_ENABLE_CCW) ? 1 : 0;
    spindle_set_speed(spindle_compute_pwm_value(rpm));
  }
  /* Mirror the new spindle state onto the PA11 air-assist / relay output
     (AIRASSIST_MODE: LASER = spindle-on energises, RELAY_FWD_REV = M4 only).
     Atomic BOP/BC write — safe here (main loop) and against the stepper ISR. */
  air_assist_gd32_update();
  sys.report_ovr_counter = 0;   /* report the override change immediately (parity) */
}

/* G-code parser entry-point: forces a planner buffer sync, then sets state. */
void spindle_sync(uint8_t state, float rpm)
{
  if (sys.state == STATE_CHECK_MODE) { return; }
  protocol_buffer_synchronize();   /* drain planner so the spindle is set when programmed */
  spindle_set_state(state, rpm);
}