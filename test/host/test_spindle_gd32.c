/*
  test_spindle_gd32.c — host unit tests for the GD32 native spindle driver's
  pure math (hal/gd32f103/spindle_gd32.h, M2(c) / ledger A19).

  Pins the conversions the native spindle driver relies on:
    - grbl's linear RPM -> 8-bit PWM model (override scaling, $30/$31 clamps,
      MIN floor, S0-off) — must match grbl spindle_control.c exactly.
    - grbl 0-255 PWM -> TIM1 CCR1 0-999 duty scale (vendor 1 kHz carrier).
  No registers, no grbl deps — the driver's TIM1 hardware layer is bench-verified
  separately (M2(c)); this pins the math.

  Part of open-genmitsu. GPLv3.
*/
#include <stdio.h>
#include <stdint.h>

#include "spindle_gd32.h"

static int g_checks = 0;
static int g_failed = 0;

#define CHECK(cond, msg) \
  do { \
    g_checks++; \
    if (!(cond)) { \
      g_failed++; \
      printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, msg); \
    } \
  } while (0)

/* grbl cpu_map PWM model constants (parity). */
static void test_constants(void)
{
  printf("test_constants\n");
  CHECK(SPINDLE_PWM_MAX_VALUE == 255, "PWM max = 255 (grbl 8-bit)");
  CHECK(SPINDLE_PWM_MIN_VALUE == 1,   "PWM min = 1 (grbl cpu_map default)");
  CHECK(SPINDLE_PWM_OFF_VALUE == 0,   "PWM off = 0");
  CHECK(SPINDLE_PWM_RANGE == 254,     "PWM range = 254");
}

/* TIM1 geometry: vendor fixed 1 kHz carrier (spec 05). */
static void test_tim_geometry(void)
{
  printf("test_tim_geometry\n");
  CHECK(SPINDLE_TIM_PSC == 71,  "TIM1 PSC = 71 (72 MHz -> 1 MHz)");
  CHECK(SPINDLE_TIM_ARR == 999, "TIM1 ARR = 999 (1 MHz -> 1 kHz)");
  CHECK(SPINDLE_TIM_CLK_HZ / (SPINDLE_TIM_PSC + 1) / (SPINDLE_TIM_ARR + 1) == 1000,
        "carrier = 1 kHz");
}

/* grbl linear RPM -> PWM: clamps, S0-off, MIN floor, override scaling. */
static void test_rpm_to_pwm(void)
{
  printf("test_rpm_to_pwm\n");
  float eff;
  /* Vendor stock: $31=0 (rpm_min), $30=10000 (rpm_max), override 100%. */
  CHECK(spindle_gd32_rpm_to_pwm(0.0f, 0.0f, 10000.0f, 100, &eff) == SPINDLE_PWM_OFF_VALUE
        && eff == 0.0f, "S0 -> OFF, eff 0");
  CHECK(spindle_gd32_rpm_to_pwm(10000.0f, 0.0f, 10000.0f, 100, &eff) == SPINDLE_PWM_MAX_VALUE
        && eff == 10000.0f, "rpm == rpm_max -> MAX");
  CHECK(spindle_gd32_rpm_to_pwm(15000.0f, 0.0f, 10000.0f, 100, &eff) == SPINDLE_PWM_MAX_VALUE
        && eff == 10000.0f, "rpm > rpm_max -> MAX, eff clamped");
  CHECK(spindle_gd32_rpm_to_pwm(5000.0f, 0.0f, 10000.0f, 100, &eff) == 128
        && eff == 5000.0f, "rpm 50% -> PWM 128");
  CHECK(spindle_gd32_rpm_to_pwm(9999.0f, 0.0f, 10000.0f, 100, &eff) == 254, "rpm 9999 -> 254");
  /* Non-zero rpm_min: floor at MIN for 0 < rpm <= rpm_min. */
  CHECK(spindle_gd32_rpm_to_pwm(500.0f, 1000.0f, 10000.0f, 100, &eff) == SPINDLE_PWM_MIN_VALUE
        && eff == 1000.0f, "0 < rpm <= rpm_min -> MIN, eff rpm_min");
  CHECK(spindle_gd32_rpm_to_pwm(1000.0f, 1000.0f, 10000.0f, 100, &eff) == SPINDLE_PWM_MIN_VALUE,
        "rpm == rpm_min -> MIN");
  CHECK(spindle_gd32_rpm_to_pwm(5500.0f, 1000.0f, 10000.0f, 100, &eff) == 128,
        "rpm mid-span (1000..10000) -> 128");
  /* Invalid $31 >= $30 -> full power (grbl guard). */
  CHECK(spindle_gd32_rpm_to_pwm(5000.0f, 10000.0f, 10000.0f, 100, &eff) == SPINDLE_PWM_MAX_VALUE,
        "rpm_min >= rpm_max -> MAX");
  CHECK(spindle_gd32_rpm_to_pwm(5000.0f, 12000.0f, 10000.0f, 100, &eff) == SPINDLE_PWM_MAX_VALUE,
        "rpm_min > rpm_max -> MAX");
  /* Spindle-speed override scaling. */
  CHECK(spindle_gd32_rpm_to_pwm(10000.0f, 0.0f, 10000.0f, 50, &eff) == 128 && eff == 5000.0f,
        "override 50% halves rpm");
  CHECK(spindle_gd32_rpm_to_pwm(10000.0f, 0.0f, 10000.0f, 0, &eff) == SPINDLE_PWM_OFF_VALUE,
        "override 0 -> OFF");
  CHECK(spindle_gd32_rpm_to_pwm(4000.0f, 0.0f, 10000.0f, 50, &eff) == 51 && eff == 2000.0f,
        "rpm 4000 @ ovr 50 -> 51");
}

/* Monotonicity + bounds sweep across the full RPM range. */
static void test_monotonic_sweep(void)
{
  printf("test_monotonic_sweep\n");
  float eff, prev_eff = -1.0f;
  uint8_t prev_pwm = 0;
  int mono_ok = 1, bounds_ok = 1;
  for (float rpm = 0.0f; rpm <= 10000.0f; rpm += 1.0f) {
    uint8_t pwm = spindle_gd32_rpm_to_pwm(rpm, 0.0f, 10000.0f, 100, &eff);
    if (pwm < prev_pwm) { mono_ok = 0; }
    /* pwm is uint8_t, so the 0..MAX ceiling is enforced by the type itself
       (a `pwm > SPINDLE_PWM_MAX_VALUE` compare is a static tautology that
       GCC -Wtype-limits + -Werror rejects — CI). The runtime-meaningful
       bound is the MIN floor: any non-OFF pwm must be >= SPINDLE_PWM_MIN_VALUE
       (grbl's contract: OFF or within [MIN, MAX]). */
    if (pwm != SPINDLE_PWM_OFF_VALUE && pwm < SPINDLE_PWM_MIN_VALUE) { bounds_ok = 0; }
    if (eff < prev_eff) { mono_ok = 0; }   /* eff_rpm also non-decreasing */
    prev_pwm = pwm;
    prev_eff = eff;
  }
  CHECK(mono_ok, "PWM + eff_rpm non-decreasing over 0..rpm_max");
  CHECK(bounds_ok, "PWM = OFF or >= MIN floor (ceiling via uint8_t type)");
}

/* grbl 0-255 PWM -> TIM1 CCR1 0-999. */
static void test_duty_from_pwm(void)
{
  printf("test_duty_from_pwm\n");
  CHECK(spindle_gd32_duty_from_pwm(0) == 0,     "pwm 0 -> duty 0");
  CHECK(spindle_gd32_duty_from_pwm(255) == 999, "pwm 255 -> duty 999 (full)");
  CHECK(spindle_gd32_duty_from_pwm(128) == 501, "pwm 128 -> duty 501");
  CHECK(spindle_gd32_duty_from_pwm(1) == 3,     "pwm 1 -> duty 3");
  int mono_ok = 1, bounds_ok = 1;
  uint32_t prev = 0;
  for (unsigned pwm = 0; pwm <= 255; pwm++) {
    uint32_t d = spindle_gd32_duty_from_pwm((uint8_t)pwm);
    if (d < prev) { mono_ok = 0; }
    if (d > SPINDLE_TIM_ARR) { bounds_ok = 0; }
    prev = d;
  }
  CHECK(mono_ok, "duty non-decreasing over 0..255");
  CHECK(bounds_ok, "duty within [0, ARR]");
}

int main(void)
{
  printf("== spindle_gd32 unit tests (host, pure math) ==\n");
  test_constants();
  test_tim_geometry();
  test_rpm_to_pwm();
  test_monotonic_sweep();
  test_duty_from_pwm();
  printf("-- %d/%d checks passed --\n", g_checks - g_failed, g_checks);
  return g_failed ? 1 : 0;
}