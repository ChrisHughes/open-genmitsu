/*
  rate_trace_gd32.h — DBG_RATE_TRACE diagnostic: on-wire step-rate snapshot.

  The TIM2 step ISR (stepper_gd32.c) latches the current segment's timing into
  rate_trace_snap on every segment load. The host triggers a readout by sending a
  lone backtick ('`', 0x60 — not a grbl character), intercepted in the RX ISR
  (serial_gd32.c) before grbl ever sees it. The emit runs from serial_read()
  (main-loop busy-spin context), pushing through the normal TX ring — so it never
  blocks or races the step ISR.

  Output line:  RT cpt=<..> arr=<..> psc=<..> am=<..> hz=<..>
    cpt = segment cycles_per_tick (timer ticks per ISR tick, post-AMASS shift)
    arr = TIM2 ARR as written (= cpt - 1)
    psc = TIM2 PSC (0 on this port; latched to confirm)
    am  = AMASS level (a step occurs every 2^am ISR ticks)
    hz  = F_CPU / ((arr+1)*(psc+1)*2^am) = the actual microstep rate on the wire

  Purpose: ground truth for "what step rate is really on the wire for a commanded
  F" — localizes the full-firmware slow/jitter symptom (docs/spec/16) to the rate
  path vs. everything downstream. The hardware-facing step path is already proven
  healthy end-to-end by steptest, so this isolates the grbl-integration rate path.

  Gated by -DDBG_RATE_TRACE (`make firmware_rt`); the release build compiles none
  of this (FW_RT_FLAG empty -> byte-identical objects).

  Part of open-genmitsu. GPLv3.
*/
#ifndef RATE_TRACE_GD32_H
#define RATE_TRACE_GD32_H

#include <stdint.h>

#ifdef DBG_RATE_TRACE
typedef struct {
  uint16_t cpt;    // segment cycles_per_tick (timer ticks per ISR tick, post-AMASS)
  uint16_t arr;    // TIM2 ARR as written (= cpt - 1)
  uint8_t  psc;    // TIM2 PSC (0 on this port; latched to confirm)
  uint8_t  amass;  // AMASS level for the segment
  uint32_t n_step; // EXECUTED segment's n_step (ISR latch at segment load)
} rate_trace_t;

// Deep-dive fields (written by st_prep_buffer, main-loop context) to localize the
// ~170x on-wire rate error: which of step_per_mm / cruise speed / programmed rate /
// segment-step-count is wrong. Floats stored x1000 for integer-only printing.
typedef struct {
  uint32_t step_per_mm_x1000;  // prep.step_per_mm * 1000
  uint32_t max_speed_x1000;    // prep.maximum_speed * 1000 (cruise speed, mm/min)
  uint32_t prog_rate_x1000;    // pl_block->programmed_rate * 1000 (mm/min)
  uint32_t rapid_rate_x1000;   // pl_block->rapid_rate * 1000 (nominal-speed clamp ceiling)
  uint32_t n_step;             // steps to execute in this segment
  uint32_t dt_us;              // segment execution time (microseconds)
  uint32_t steps_remaining;    // prep.steps_remaining (block steps left, pre-segment)
  uint32_t mm_remaining_x1000; // mm_remaining * 1000 (block mm left, post-segment)
  uint32_t cycles;             // cycles value the prep JUST computed (uint32)
  uint32_t denom_x1000;        // inv_rate denominator (last_n - step_dist) * 1000
  uint8_t  head;               // segment_buffer_head at prep time (write slot)
  uint8_t  tail;               // segment_buffer_tail at prep time (ISR read slot)
} rate_trace_dbg_t;

extern volatile rate_trace_t rate_trace_snap;    // latest segment timing (written by the TIM2 ISR)
extern volatile rate_trace_dbg_t rate_trace_dbg; // latest prep inputs (written by st_prep_buffer)
extern volatile uint8_t rate_trace_request;    // set by the RX ISR on '`'; consumed by serial_read()
extern volatile uint8_t rate_trace_has;        // set by the TIM2 ISR after the first latch
#endif /* DBG_RATE_TRACE */

#endif /* RATE_TRACE_GD32_H */