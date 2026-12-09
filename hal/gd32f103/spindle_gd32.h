/*
  spindle_gd32.h — GD32F103 native spindle/laser PWM driver: pure math + TIM1
  geometry (M2(c), ledger A19). Dependency-free core (mirrors stepper_gd32.h).

  WHY A NATIVE DRIVER (instead of grbl's spindle_control.c):
  grbl 1.1h's VARIABLE_SPINDLE path drives AVR timer registers (SPINDLE_OCR +
  the TCCRA COMB enable bit) that have no GD32 equivalent, and assumes an 8-bit
  fast-PWM timer plus a spindle direction/enable pin pair. This board has
  NEITHER a direction nor an enable pin: PA8 (TIM1_CH1) is the single
  spindle/laser PWM, and M3/M4 direction is the PA11 air-assist relay
  (features/air_assist, RELAY_FWD_REV). So the driver is speed-only: grbl's
  RPM->PWM model + state machine are kept (parity + the stepper / status-report
  contract), the hardware layer is swapped to TIM1 CH1 PWM (the vendor-proven
  mechanism, spec 05).

  This header holds the dependency-free, host-unit-testable pieces:
    - grbl's 8-bit PWM model constants (mirror grbl cpu_map.h: MAX=255, MIN=1,
      OFF=0, RANGE=254). #ifndef-guarded so the cpu_map compat layer's
      SPINDLE_PWM_OFF_VALUE (force-included first on the target) is not clobbered.
    - TIM1 geometry for the vendor's fixed 1 kHz carrier (PSC=71, ARR=999).
    - spindle_gd32_duty_from_pwm(): grbl 0-255 PWM -> TIM1 0-999 CCR1 scale.
    - spindle_gd32_rpm_to_pwm(): grbl's linear RPM->PWM model (override scaling,
      $30/$31 clamps, MIN floor) as a PURE function; *eff_rpm is what grbl stores
      in sys.spindle_speed.

  Part of open-genmitsu. GPLv3.
*/
#ifndef SPINDLE_GD32_H
#define SPINDLE_GD32_H

#include <stdint.h>
#include <math.h>   /* floor() — grbl's RPM->PWM model uses it */

/* ---- grbl 8-bit PWM model constants (mirror grbl cpu_map.h) ----
   #ifndef-guarded: on the target, cpu_map_gd32.h (force-included) already
   defines SPINDLE_PWM_OFF_VALUE; these complete the set without redefining it.
   On the host (this header alone) they provide the whole set. */
#ifndef SPINDLE_PWM_MAX_VALUE
#define SPINDLE_PWM_MAX_VALUE 255   /* fixed: grbl's PWM register is 8-bit */
#endif
#ifndef SPINDLE_PWM_MIN_VALUE
#define SPINDLE_PWM_MIN_VALUE 1     /* grbl cpu_map.h default (must be > 0) */
#endif
#ifndef SPINDLE_PWM_OFF_VALUE
#define SPINDLE_PWM_OFF_VALUE 0
#endif
#ifndef SPINDLE_PWM_RANGE
#define SPINDLE_PWM_RANGE (SPINDLE_PWM_MAX_VALUE - SPINDLE_PWM_MIN_VALUE)  /* 254 */
#endif

/* ---- TIM1 geometry (vendor parity, spec 05) ----
   TIM1 sits on APB2, which runs at HCLK = 72 MHz with prescaler 1, so the APB2
   timer clock is 72 MHz (the x2 multiplier is an APB1-prescaler!=1 rule; APB2
   needs none). PSC = 71 -> 1 MHz tick; ARR = 999 -> fixed 1 kHz carrier with
   1000 duty levels. RPM affects DUTY, not the carrier (spec 05 §1). */
#define SPINDLE_TIM_CLK_HZ  72000000UL
#define SPINDLE_TIM_PSC     71u    /* (72 MHz / 1 MHz) - 1 */
#define SPINDLE_TIM_ARR     999u   /* 1 kHz carrier: 1 MHz / (999 + 1) */

/* grbl 0-255 PWM value -> TIM1 CCR1 duty (0-999). Pure + monotonic. */
static inline uint32_t spindle_gd32_duty_from_pwm(uint8_t pwm_value)
{
  return ((uint32_t)pwm_value * SPINDLE_TIM_ARR) / SPINDLE_PWM_MAX_VALUE;
}

/*
  grbl's linear RPM -> 8-bit PWM model, as a pure function (host-testable).
  Mirrors grbl spindle_control.c spindle_compute_pwm_value() (non-piecewise):
    - scale rpm by the spindle-speed override (sys.spindle_speed_ovr, %);
    - rpm >= $30 (rpm_max), or invalid $31 >= $30  -> MAX (full power);
    - 0 < rpm <= $31 (rpm_min)                     -> MIN (floor);
    - rpm == 0                                     -> OFF (S0 disables);
    - else                                         -> MIN + floor((rpm-$31)*gradient).
  *eff_rpm receives the effective RPM grbl stores in sys.spindle_speed.
  rpm_min/rpm_max are settings $31/$30 (float RPM); speed_ovr = sys.spindle_speed_ovr.
*/
static inline uint8_t spindle_gd32_rpm_to_pwm(float rpm, float rpm_min, float rpm_max,
                                              uint8_t speed_ovr, float *eff_rpm)
{
  uint8_t pwm_value;
  rpm *= (0.010f * (float)speed_ovr);            /* scale by spindle speed override */
  if ((rpm_min >= rpm_max) || (rpm >= rpm_max)) {
    *eff_rpm = rpm_max;
    pwm_value = SPINDLE_PWM_MAX_VALUE;
  } else if (rpm <= rpm_min) {
    if (rpm == 0.0f) {
      *eff_rpm = 0.0f;
      pwm_value = SPINDLE_PWM_OFF_VALUE;         /* S0 disables the spindle */
    } else {
      *eff_rpm = rpm_min;
      pwm_value = SPINDLE_PWM_MIN_VALUE;
    }
  } else {
    float gradient = (float)SPINDLE_PWM_RANGE / (rpm_max - rpm_min);
    *eff_rpm = rpm;
    pwm_value = (uint8_t)(floor((rpm - rpm_min) * gradient) + SPINDLE_PWM_MIN_VALUE);
  }
  return pwm_value;
}

#endif /* SPINDLE_GD32_H */