/*
  test_stepper_gd32.c — host unit tests for the GD32 stepper engine timing math
  (hal/gd32f103/stepper_gd32.h, M2(b)).

  Pins the pure timing conversions the native stepper engine relies on:
    - $0 pulse_microseconds -> TIM3 one-shot tick count (72 ticks/us @ 72 MHz)
    - grbl cycles_per_tick  -> TIM2 prescaler + ARR selection (16-bit fit)
  No registers, no grbl deps — the engine's hardware layer is bench-verified
  separately (M2(b)/M2(c)); this pins the math.

  Part of open-genmitsu. GPLv3.
*/
#include <stdio.h>
#include <stdint.h>

#include "stepper_gd32.h"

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

/* Timer clock sanity: APB1 timers x2 @ 72 MHz => 72 ticks per microsecond. */
static void test_clock(void)
{
  printf("test_clock\n");
  CHECK(STEPPER_TIM_CLK_MHZ == 72, "timer clock = 72 MHz (APB1 x2)");
}

/* $0 pulse width -> TIM3 ticks. Stock $0=10 us must give 720 (board_config). */
static void test_pulse_ticks(void)
{
  printf("test_pulse_ticks\n");
  CHECK(st_gd32_pulse_ticks(10) == 720,  "10 us (stock $0) = 720 ticks");
  CHECK(st_gd32_pulse_ticks(1)  == 72,   "1 us = 72 ticks");
  CHECK(st_gd32_pulse_ticks(2)  == 144,  "2 us = 144 ticks");
  CHECK(st_gd32_pulse_ticks(0)  == 0,    "0 us rejected (would be a zero-width pulse)");

  /* 16-bit ARR boundary: ARR = ticks-1 must be <= 65535 => ticks <= 65536.
     910 us = 65520 ticks (ARR 65519, fits); 911 us = 65592 (ARR 65591, over). */
  CHECK(st_gd32_pulse_ticks(910) == 65520, "910 us fits 16-bit ARR (65520 ticks)");
  CHECK(st_gd32_pulse_ticks(911) == 0,     "911 us rejected (ARR overflow)");
}

/* cycles_per_tick -> TIM2 PSC/ARR. Fast segments run at /1 (AMASS keeps cpt small).
   Contract: realized CTC period (ARR+1)*(PSC+1) ~= cycles_per_tick. */
static void test_step_rate_basic(void)
{
  uint32_t psc, arr;
  printf("test_step_rate_basic\n");

  CHECK(st_gd32_step_rate_config(1, &psc, &arr) == 0,   "cpt=1 accepted");
  CHECK(psc == 0 && arr == 0,     "cpt=1 -> PSC=/1, ARR=0 (period 1)");

  CHECK(st_gd32_step_rate_config(65535, &psc, &arr) == 0, "cpt=65535 accepted");
  CHECK(psc == 0 && arr == 65534, "cpt=65535 -> PSC=/1, ARR=65534 (period 65535)");

  /* Max period that still fits at /1: ARR+1 = 65536. */
  CHECK(st_gd32_step_rate_config(65536, &psc, &arr) == 0, "cpt=65536 accepted");
  CHECK(psc == 0 && arr == 65535,  "cpt=65536 -> PSC=/1, ARR=65535 (period 65536)");

  /* Just over -> step to /2. */
  CHECK(st_gd32_step_rate_config(65537, &psc, &arr) == 0, "cpt=65537 accepted");
  CHECK(psc == 1 && arr == 32768,  "cpt=65537 -> PSC=/2, ARR=32768 (period 65538)");

  CHECK(st_gd32_step_rate_config(131072, &psc, &arr) == 0, "cpt=131072 accepted");
  CHECK(psc == 1 && arr == 65535,  "cpt=131072 -> PSC=/2, ARR=65535 (period 131072)");

  /* Invalid input. */
  CHECK(st_gd32_step_rate_config(0, &psc, &arr) == -1, "cpt=0 rejected");
}

/* Invariant sweep: for a wide range of cycles_per_tick the config must always
   return a power-of-two prescaler with ARR fitting 16 bits, and the realized CTC
   period (ARR+1)*prescale must stay within prescale/2 ticks of the request
   (round-to-nearest). */
static void test_step_rate_invariants(void)
{
  uint32_t cpt, psc, arr;
  printf("test_step_rate_invariants\n");
  for (cpt = 1; cpt <= 300000; cpt += (cpt < 1000 ? 1 : 997)) {
    if (st_gd32_step_rate_config(cpt, &psc, &arr) != 0) {
      CHECK(0, "config failed for a valid cpt");
      break;
    }
    /* prescaler (psc+1) is a power of two */
    uint32_t prescale = psc + 1;
    CHECK((prescale & (prescale - 1)) == 0, "prescaler is a power of two");
    /* ARR fits 16 bits */
    CHECK(arr <= 0xFFFF, "ARR fits 16 bits");
    /* realized period within prescale/2 (+1 safety) of the request */
    uint64_t realized = (uint64_t)(arr + 1) * prescale;
    uint64_t wanted = cpt;
    uint64_t slack = prescale / 2 + 1;
    uint64_t diff = (realized > wanted) ? (realized - wanted) : (wanted - realized);
    if (diff > slack) {
      CHECK(0, "realized step period drifted beyond rounding slack");
      break;
    }
  }
  CHECK(1, "invariant sweep completed (cpt 1..300000)");
}

/* Regression — the ~172x step-rate bug (buzz/clunk), fixed in stepper_gd32.c.
   grbl computes the cycles/step constant as (TICKS_PER_MICROSECOND*1000000*60)
   in 32-bit integer math. At F_CPU=72MHz that is 4.32e9, which overflows uint32
   and wraps to 25,032,704 — every step ~172x too fast. AVR's 16MHz gives 9.6e8
   (fits), so stock grbl never trips it; the GD32 port must not inherit the 32-bit
   constant. stepper_gd32.c forces a double literal. This pins the overflow, the
   fix, and replays the bench RT-trace numbers (uint32_t operands so the 64-bit
   host reproduces the 32-bit wrap exactly). */
static uint32_t ceil_u32(double x) { uint32_t t = (uint32_t)x; return ((double)t < x) ? t + 1u : t; }
static void test_cycles_constant_overflow(void)
{
  printf("test_cycles_constant_overflow\n");

  uint32_t tpu   = (uint32_t)STEPPER_TIM_CLK_MHZ;     /* 72 ticks/us, as in firmware */
  uint32_t buggy = tpu * 1000000u * 60u;              /* 32-bit int math: wraps */
  double   fixed = (double)tpu * 1000000.0 * 60.0;    /* double literal: exact */

  CHECK(buggy == 25032704u,           "buggy 32-bit constant wraps to 25,032,704");
  CHECK(fixed == 4.32e9,              "fixed double constant = 4.32e9 (exact @72MHz)");
  CHECK(fixed > 170.0 * (double)buggy, "wrap under-counts the rate by ~172x (matches bench)");

  /* Bench RT-trace inputs: dt=10083 us, inv_rate denominator=80.687 steps.
     inv_rate = dt[min]/denom. Fixed -> ~8998 cycles (~8.0 kHz, correct);
     buggy   -> 53 cycles (1.36 MHz, the measured bad rate). */
  float inv_rate = (10083e-6f / 60.0f) / 80.687f;     /* min/step */
  CHECK(ceil_u32(fixed * inv_rate) >= 8900u && ceil_u32(fixed * inv_rate) <= 9100u,
        "fixed formula -> ~8998 cycles (correct ~8 kHz)");
  CHECK(ceil_u32((double)buggy * inv_rate) == 53u,
        "buggy formula -> 53 cycles (reproduces bench RT trace)");
}

int main(void)
{
  test_clock();
  test_pulse_ticks();
  test_step_rate_basic();
  test_step_rate_invariants();
  test_cycles_constant_overflow();

  printf("\n%s: %d checks, %d failed\n",
         g_failed ? "FAIL" : "PASS", g_checks, g_failed);
  return g_failed ? 1 : 0;
}