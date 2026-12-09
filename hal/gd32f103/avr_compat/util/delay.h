/* AVR-compat shim: busy-wait delays. On GD32 these map to systick/timer in the
   hal layer; stubs for the size probe. Part of open-genmitsu. GPLv3. */
#ifndef OPEN_GENMITSU_AVRCOMPAT_DELAY_H
#define OPEN_GENMITSU_AVRCOMPAT_DELAY_H
/* F_CPU = the GD32 system clock. grbl's nuts_bolts.h derives
   TICKS_PER_MICROSECOND = F_CPU/1e6, and stepper.c's AMASS levels use F_CPU, so
   this MUST be the real CPU/timer clock for step timing to be correct. GD32F103
   runs at 72 MHz (HSE 8 MHz x PLL9; system_gd32f103.c SystemInit) and the APB1
   timer clock is x2 (APB1 prescaler != 1), so TIM2/TIM3 tick at 72 MHz too.
   Was 8 MHz — a size-probe placeholder that would have made the M2(b) stepper
   timing 9x off; fixed for M2(b). The _delay_* stubs below do not use F_CPU;
   system_gd32f103.c computes baud/SysTick from SystemCoreClock, not F_CPU. */
#ifndef F_CPU
#define F_CPU 72000000UL
#endif
/* _delay_us: NO-OP by design for the v1 build — tree-grep shows no caller in
   the linked set (grbl's delay_us in nuts_bolts.c is unreferenced; limits/
   report/stepper use delay_ms). Revisit if a caller ever lands. */
static inline void _delay_us(double us) { (void)us; }
/* _delay_ms: REAL busy-wait via the SysTick primitive (system_gd32f103.c).
   grbl's delay_ms/delay_sec (G4 dwell, safety-door delays) route through here,
   so dwell/suspend timing is genuine on GD32. Calls the og_systick_* primitive
   directly — NOT delay_ms — so grbl's strong delay_ms cannot recurse. */
#include <stdint.h>
extern void og_systick_delay_ms(uint32_t ms);
static inline void _delay_ms(double ms) { og_systick_delay_ms((uint32_t)ms); }
#endif
