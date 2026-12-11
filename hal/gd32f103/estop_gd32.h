/*
  estop_gd32.h — E-stop (PB2) emergency-stop input for GD32F103.

  The E-stop input on PB2 is ACTIVE-LOW (owner bench-verified 2026-12-10: a press
  pulls PB2 LOW = falling edge; the board pull-up holds it HIGH at rest). The
  reaction stops motion + latches an alarm until the operator releases and clears
  it (spec 04 §3; docs/BENCH_DEBUGGING.md §3). grbl 1.1h has NO
  dedicated E-stop pin concept — its limit ISR only covers the limit pins and is
  compiled but inert on this port (no AVR PCINT; cpu_map_gd32.h). This module
  supplies the missing E-stop detection natively:

    estop_init()  arm EXTI line 2 (falling edge) on PB2;
    EXTI2_IRQHandler()  on a pressed (falling) edge, mc_reset() = grbl's kill.

  mc_reset() (grbl motion_control.c) sets EXEC_RESET, stops spindle/coolant and
  calls st_go_idle() to de-energise the motors; the reset loop then re-inits
  into STATE_ALARM (homing enabled) which the operator clears with $X/$H. That is
  exactly the documented "stop + latch + manual clear" E-stop behavior, and
  mc_reset() is the same function grbl's own limit ISR calls from interrupt
  context, so the pattern is established.

  Part of open-genmitsu. GPLv3.
*/
#ifndef ESTOP_GD32_H
#define ESTOP_GD32_H

/* Configure PB2 (BOARD_ESTOP_*) as EXTI line 2, falling-edge (active-low press),
   and enable the EXTI2 NVIC line. Call once at init (after board_init_io
   configured PB2 as a pull-up input). Idempotent. */
void estop_init(void);

/* The Cortex-M3 vector for IRQ 9 (EXTI line 2). Declared here; the strong
   definition in estop_gd32.c overrides the startup's weak Default_Handler. */
void EXTI2_IRQHandler(void);

#endif /* ESTOP_GD32_H */