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

  Polarity / mode: PWM mode 1, active-high (CC1P=0) — duty 0 drives the pin LOW
  (spindle/laser cleanly OFF, fail-safe), duty up = more power. The vendor fw uses
  "PWM mode 2" (spec 05); mode 1 + active-high is the electrically-equivalent net
  behaviour (high duty proportional to CCR, off at 0) with a guaranteed-clean off
  at duty 0. The exact OCxM/CCxP polarity is a BENCH-VERIFY item — an inverted
  polarity would invert spindle/laser power — so it is isolated in spindle_init()
  (flip TIM_CCER_CC1P / the OCxM field if the bench shows inverted power).

  Part of open-genmitsu. GPLv3.
*/
#include "grbl.h"             /* settings, sys, spindle_control.h, gcode.h, protocol.h */
#include "spindle_gd32.h"     /* pure math + TIM1 geometry + PWM model constants */
#include "gd32f103.h"         /* TIM1 registers, RCC */
#include "gpio_gd32f103.h"    /* gpio_configure (AF_PP), gpio_clock_enable */
#include "board_config.h"     /* BOARD_SPINDLE_PWM_PORT / _PIN */

/* Software-tracked spindle state (no direction pin to read). Mirrors grbl's
   derived state: PWM actively driving (pwm != OFF) + last direction. Written
   from the step ISR (spindle_set_speed) and the main loop (spindle_set_state);
   single-byte writes are atomic on Cortex-M3, so no lock is needed. */
static uint8_t spindle_dir_ccw = 0;   /* 1 = last direction CCW (M4), 0 = CW (M3) */
static uint8_t spindle_running = 0;   /* 1 = PWM actively driving (pwm != OFF)    */

void spindle_init(void)
{
  /* TIM1 clock (APB2) + PA8 as TIM1_CH1 alternate-function push-pull. PA8 is
     TIM1_CH1 by default — NO AFIO remap required (spike driver.h confirms). */
  RCC_APB2ENR |= RCC_APB2ENR_TIM1EN;
  gpio_clock_enable((gpio_port_t)BOARD_SPINDLE_PWM_PORT);
  gpio_configure((gpio_port_t)BOARD_SPINDLE_PWM_PORT, BOARD_SPINDLE_PWM_PIN,
                 GPIO_MODE_AF_PP);

  /* Fixed 1 kHz carrier (vendor parity, spec 05): PSC=71 -> 1 MHz tick,
     ARR=999 -> 1 kHz. RPM affects duty, not the carrier. */
  TIM1_PSC = SPINDLE_TIM_PSC;
  TIM1_ARR = SPINDLE_TIM_ARR;
  TIM1_CNT = 0;
  /* CH1: PWM mode 1 + output preload (duty latches at the period boundary ->
     glitch-free per-segment updates). Active-high (CC1P=0). */
  TIM1_CCMR1 = TIM_CCMR1_OC1M_PWM1 | TIM_CCMR1_OC1PE;
  TIM1_CCER  = TIM_CCER_CC1E;
  /* ADVANCED timer: the main output enable is REQUIRED for CH1 to reach PA8. */
  TIM1_BDTR  = TIM_BDTR_MOE;
  /* Start at zero duty, load prescaler + preloaded CCR1 (UG), then run. */
  TIM1_CCR1  = 0;
  TIM1_EGR   = TIM_EGR_UG;
  TIM1_CR1  |= TIM_CR1_CEN;

  spindle_dir_ccw = 0;
  spindle_running = 0;
  spindle_stop();   /* grbl's spindle_init() ends with spindle_stop() */
}

uint8_t spindle_get_state(void)
{
  if (!spindle_running) { return SPINDLE_STATE_DISABLE; }
  return spindle_dir_ccw ? SPINDLE_STATE_CCW : SPINDLE_STATE_CW;
}

/* Disables the spindle output (0% duty -> pin LOW, active-high) and clears the
   running flag. Called by spindle_init/spindle_set_state/mc_reset + the ISR. */
void spindle_stop(void)
{
  TIM1_CCR1 = 0;
  spindle_running = 0;
}

/* Sets the spindle PWM from grbl's 8-bit value (0-255), scaled to TIM1 CCR1
   (0-999). Called by spindle_set_state() and the stepper ISR — kept small. */
void spindle_set_speed(uint8_t pwm_value)
{
  TIM1_CCR1 = spindle_gd32_duty_from_pwm(pwm_value);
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
  sys.report_ovr_counter = 0;   /* report the override change immediately (parity) */
}

/* G-code parser entry-point: forces a planner buffer sync, then sets state. */
void spindle_sync(uint8_t state, float rpm)
{
  if (sys.state == STATE_CHECK_MODE) { return; }
  protocol_buffer_synchronize();   /* drain planner so the spindle is set when programmed */
  spindle_set_state(state, rpm);
}