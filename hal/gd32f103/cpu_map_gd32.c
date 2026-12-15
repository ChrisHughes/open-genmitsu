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
/* Absorbs grbl COOLANT_FLOOD_PORT writes (M8 flood). The physical PA11
   air-assist / direction-reverse relay is owned by air_assist_gd32 (atomic
   BOP/BC); grbl's coolant_control tracks flood state here so coolant_get_state()
   stays correct (status reports + the air-assist M8_FOLLOW input) without
   RMW-writing the GPIOA register the stepper ISR also uses. */
volatile uint32_t og_compat_coolant_shadow = 0;
/* SREG stand-in: the byte grbl's `sreg = SREG` reads and `SREG = sreg` writes.
   NOTE: a bare `SREG = sreg` byte store CANNOT write the Cortex-M3 PRIMASK
   register, so it must never be relied on to restore the interrupt state. The
   real critical-section save/restore is done by og_crit_enter()/og_crit_exit()
   (avr_compat/avr/interrupt.h) inside the forked system_gd32.c handlers — the
   only place grbl's AVR `sreg=SREG; cli(); ...; SREG=sreg;` idiom used to live.
   This byte is kept in sync by cli()/sei() and remains as the SREG sink so the
   vendored grbl.h / any stray SREG reference still compiles. Initial value 0 =
   interrupts enabled (CPSIE i in main_gd32.c). */
volatile uint8_t og_compat_sreg = 0;