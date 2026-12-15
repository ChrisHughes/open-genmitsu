/*
  mpg_gd32.h — GD32F103 glue for the MPG pendant: EXTI1-driven quadrature
  counter + selection-dial line sampling. See features/mpg/mpg.h (the pure
  decode core) and estop_gd32.c (the EXTI template this mirrors).

  Wiring (bench-resolved 2026-12-12, owner mpgtest spike — spec 04 §4c/§4d):
    wheel:  PA0 = A, PA1 = B  (EXTI line 1 on PA1, both edges, IRQ7)
    axis:   PC13 = X, PC14 = Y, PC15 = Z      (one-hot, ACTIVE-LOW)
    step:   PB4 = x1, PA12 = x10, PB5 = x100  (one-hot, ACTIVE-LOW)

  Stock parity = MPG_DECODE_1X (count on the B falling edge, sign from A;
  spec 00 audit). 4X would also need EXTI0 (PA0) armed — see mpg_gd32.c.

  BOARD FACTS COME FROM board_config.h ONLY (spec 10 §4c — HAL strategy;
  owner reminder 2026-12-12: another GD32 board may wire the pendant
  totally differently):
    - the EXTI line-1 source is derived from BOARD_MPG_B_PORT (never a
      hardcoded port — a board wiring B elsewhere still arms correctly);
    - BOARD_MPG_ACTIVE_LOW normalizes the selection-line polarity to the
      decoder's active-low contract (a VCC-wired dial board sets 0);
    - BOARD_MPG_DIR_INVERT flips the count sign so +1 = clockwise
      (bench-verified 2026-12-12: the core convention counted CW negative
      on this board's wiring);
    - features/mpg itself is pin-free: it decodes levels, nothing else.
      A board with a different pendant changes board_config.h and/or the
      decode functions — never this glue's structure.

  STATUS (this increment): observability only — the counter + selection are
  exposed for the bench log (ui_machine_gd32 idle hook). Jog emission
  (motion) is the next increment and rides the existing three-layer alarm
  gating + the RX-ring inject path.

  Part of open-genmitsu. GPLv3.
*/
#ifndef MPG_GD32_H
#define MPG_GD32_H

#include <stdint.h>
#include "mpg.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Arm the pendant inputs: PA0/PA1 + the six selection lines as pull-up
   inputs, EXTI line 1 on PA1 both edges (stock parity), NVIC IRQ7. Call
   after board_init_io() (it frees PB4/NJTRST) and after sei() — same
   convention as estop_init(); EXTI_PD is cleared before arming, so a pin
   already at an active level cannot raise a spurious count at boot.
   Idempotent. */
void mpg_gd32_init(void);

/* Signed wheel-count delta since the previous call. Wrap-safe (unsigned
   difference); any caller cadence bounds the magnitude far below 2^31.
   No edge is ever lost: the ISR keeps a cumulative counter, this only
   reports what arrived since the last call. */
int32_t mpg_gd32_take_delta(void);

/* Cumulative unsigned wheel count (observability; wraps naturally). */
uint32_t mpg_gd32_raw_count(void);

/* Sample the six selection lines NOW -> axis (MPG_AXIS_* / MPG_AXIS_NONE)
   and multiplier (1/10/100, 0 = none selected). Direct GPIO reads: the
   lines are slow mechanical contacts, no interrupts needed. Either output
   pointer may be NULL. */
void mpg_gd32_sample_selection(int *axis, int *mult);

#ifdef __cplusplus
}
#endif

#endif /* MPG_GD32_H */