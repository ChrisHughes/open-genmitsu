/*
  stepper_gd32.h — GD32F103 native stepper engine (M2(b)). Dependency-free core.

  WHY A NATIVE ENGINE (instead of shimming grbl's stepper.c):
  grbl 1.1h stepper.c is AVR-coupled in two ways we cannot shim without editing
  the NO-EDIT submodule:

    1. Hardware layer — grbl drives Timer1 (CTC, OCR1A = step rate) + Timer0
       (pulse-width reset). We mirror the SAME two-timer architecture on GD32:
         TIM2 (16-bit CTC)      = step-rate generator  (grbl Timer1 / OCR1A)
         TIM3 (16-bit one-shot) = pulse-width reset    (grbl Timer0 / TCNT0)
       which is also exactly the vendor firmware's decoded design (spec 05), so
       "vendor-like" and "upstream-style" converge here.
    2. Concurrency — grbl's ISR does a non-atomic read-modify-write on the step
       port (STEP_PORT = (STEP_PORT & ~MASK) | bits). Tolerable on AVR; on
       Cortex-M3 a preempted RMW of GPIOA_ODR can clobber the PA11 air-assist
       relay write, or drop a step pulse => position error. The engine drives
       step/dir/enable through GD32's atomic GPIO BOP/BC registers (no RMW).

  The motion algorithm (segment ring buffer, Bresenham, AMASS, velocity profiles,
  parking, homing lockout) is ported from grbl 1.1h stepper.c so motion behaviour
  stays parity-identical; only the hardware layer + pin access differ.

  This header is the dependency-free (host-testable) timing math. The engine
  implementation (stepper_gd32.c) includes the grbl headers for the rest.

  Part of open-genmitsu. GPLv3.
*/
#ifndef STEPPER_GD32_H
#define STEPPER_GD32_H

#include <stdint.h>

/* TIM2/TIM3 clock. APB1 timers run at x2 the APB1 clock; SystemInit
   (system_gd32f103.c, HSE->PLL) puts the timer clock at 72 MHz. Keep in sync. */
#define STEPPER_TIM_CLK_HZ 72000000UL
#define STEPPER_TIM_CLK_MHZ (STEPPER_TIM_CLK_HZ / 1000000UL)

/*
  TIM3 step-pulse width: timer ticks for a $0 (settings.pulse_microseconds) pulse.
  The engine programs TIM3 ARR = (result - 1) so the one-shot period is exactly
  `result` ticks. Returns 0 if pulse_us is 0 or the width does not fit the 16-bit
  ARR (i.e. the caller must clamp/reject — $0 is user-settable).
  Stock $0 = 10 us -> 720 ticks (proven safe on this hardware; see board_config).
*/
static inline uint32_t st_gd32_pulse_ticks(uint32_t pulse_us)
{
  uint32_t ticks;
  if (pulse_us == 0) { return 0; }
  ticks = pulse_us * STEPPER_TIM_CLK_MHZ;          /* 1 us = 72 ticks @ 72 MHz */
  if ((ticks - 1UL) > 0xFFFFUL) { return 0; }      /* ARR is 16-bit */
  return ticks;
}

/*
  TIM2 step-rate config: given cycles_per_tick (grbl segment field = desired
  timer ticks per step event), choose a prescaler + ARR (both 16-bit) so one step
  event takes ~cycles_per_tick timer ticks. TIM2 CTC period = (ARR+1) * (PSC+1)
  ticks, so we set ARR+1 = round(cycles_per_tick / prescale), picking the SMALLEST
  power-of-two prescaler that keeps ARR+1 within 16 bits (<= 65536). This realizes
  the requested period to within prescale/2 ticks (round-to-nearest).

  With AMASS active, cycles_per_tick normally fits 16 bits at /1 (psc=0); the
  prescaler path is the slow-move safety net — grbl's non-AMASS 3-bit prescaler
  analogue, but with far more range (TIM2 PSC is 16-bit: /1 .. /65536).

  Returns 0 on success (*psc = register value = prescale-1, *arr = ARR), -1 if
  cycles_per_tick is 0.
*/
static inline int st_gd32_step_rate_config(uint32_t cycles_per_tick,
                                           uint32_t *psc, uint32_t *arr)
{
  uint32_t prescale, a;
  if (cycles_per_tick == 0) { return -1; }
  /* Smallest power-of-two prescale with ARR+1 = round(cpt/prescale) <= 65536. */
  for (prescale = 1; prescale <= 65536UL; prescale <<= 1) {
    a = (cycles_per_tick + (prescale >> 1)) / prescale;   /* round-to-nearest = ARR+1 */
    if (a <= 0x10000UL) { break; }                        /* ARR <= 65535 (16-bit) */
  }
  if (a > 0x10000UL) { return -1; }   /* cpt > 65536*65536 — unreachable in practice */
  *psc = prescale - 1;                /* GD32/STM32 PSC register value = prescale - 1 */
  *arr = a - 1;                       /* CTC period = (ARR+1) ticks ~= cycles_per_tick */
  return 0;
}

#endif /* STEPPER_GD32_H */