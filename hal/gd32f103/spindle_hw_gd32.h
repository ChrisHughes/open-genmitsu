/*
  spindle_hw_gd32.h — GD32F103 spindle/laser PWM HARDWARE layer (M2(c), A19).

  Split out of spindle_gd32.c so the TIM1/PA8 register bring-up has a SINGLE
  source of truth that does NOT depend on grbl. The grbl-facing driver
  (spindle_gd32.c: settings/sys/protocol state machine) calls into this layer;
  the `make spindletest` bench image calls it directly to exercise the real
  hardware init on the bench WITHOUT linking grbl. Either way the exact same
  register sequence runs — no copy-paste drift between test and product.

  Geometry / polarity live here (board_config.h knobs + spindle_gd32.h TIM1
  constants). This is the MCU port surface; it reads the board profile but adds
  no board logic of its own (spec 10 §4b/§4c).

  Part of open-genmitsu. GPLv3.
*/
#ifndef SPINDLE_HW_GD32_H
#define SPINDLE_HW_GD32_H

#include <stdint.h>

#include "spindle_gd32.h"    /* SPINDLE_TIM_PSC / SPINDLE_TIM_ARR + PWM constants */
#include "board_config.h"    /* BOARD_SPINDLE_PWM_PORT / _PIN / _PWM_INVERT */

/* Bring up TIM1 CH1 PWM on the spindle pin (board_config BOARD_SPINDLE_PWM_*):
   clock + AF pin, 1 kHz carrier (PSC/ARR), PWM mode 1 + preload, output enable,
   MOE (advanced-timer main output enable — required for TIM1 to reach the pin),
   CCR1=0 (duty 0 = OFF), then start the counter. Idempotent-safe to call once
   at boot. Leaves the spindle OFF (duty 0). Polarity per BOARD_SPINDLE_PWM_INVERT
   (0 = active-high default; 1 = active-low — both keep duty 0 = load OFF). */
void spindle_gd32_hw_init(void);

/* Write the capture/compare duty directly (CCR1, 0..SPINDLE_TIM_ARR). Preloaded
   (OC1PE), so it latches at the period boundary -> glitch-free. This is the one
   place the duty register is written by the product + bench paths. */
void spindle_gd32_set_duty(uint32_t ccr);

#endif /* SPINDLE_HW_GD32_H */