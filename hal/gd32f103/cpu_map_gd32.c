/*
  cpu_map_gd32.c — definitions backing the grbl cpu_map GPIO-compat layer
  (hal/gd32f103/cpu_map_gd32.h, ledger A18).

  These are the inert sinks that absorb grbl's DDR / PCINT writes (real pin
  direction + limit/e-stop handling are owned by board_init() and the M2(c)
  main-loop poll path) plus the SREG stand-in used by system.c's critical
  sections. Compiled into the real firmware; the `make size` probe compiles the
  grbl sources without linking, so the externs resolve at link time only here.

  Part of open-genmitsu. GPLv3.
*/
#include <stdint.h>

/* Absorbs grbl XXX_DDR writes (direction is owned by board_init; see A18). */
volatile uint32_t og_compat_ddr_shadow = 0;
/* Absorbs grbl PCICR / PCMSK writes (no AVR PCINT on GD32; limits are polled). */
volatile uint32_t og_compat_pcint_shadow = 0;
/* SREG stand-in for system.c's `sreg=SREG; cli(); ...; SREG=sreg;` critical
   sections. M2(a) = compile milestone: this is a benign placeholder. M2(c) must
   wire real Cortex-M3 critical sections (PRIMASK save/restore via the HAL) so
   sys_rt_exec_* read-modify-writes are genuinely interrupt-protected. */
volatile uint8_t og_compat_sreg = 0;