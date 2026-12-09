/* AVR-compat shim: interrupt control. On GD32 cli()/sei() map to the Cortex-M3
   PRIMASK (inline-asm CPSID/CPSIE — this toolchain ships newlib only, no CMSIS
   coreside_cm3.h, so the intrinsics __disable_irq/__enable_irq are unavailable);
   SREG maps to og_compat_sreg, which main.c's port pre-loads with the Cortex-M3
   mask so grbl's `sreg=SREG; cli(); ...; SREG=sreg;` critical sections
   (system.c / mc_reset / serial RX ISR) genuinely save+restore the
   interrupt-disable state on Cortex-M3. Part of open-genmitsu. GPLv3. */
#ifndef OPEN_GENMITSU_AVRCOMPAT_INTERRUPT_H
#define OPEN_GENMITSU_AVRCOMPAT_INTERRUPT_H
/* Cortex-M3 PRIMASK save/restore: cli() disables interrupts (CPSID i), sei()
   enables them (CPSIE i); SREG (the og_compat_sreg byte) carries the saved
   PRIMASK so `sreg=SREG; cli(); ...; SREG=sreg;` is a true interrupt-state
   save/restore. main.c's port must pre-load og_compat_sreg with the Cortex-M3
   mask (0xFF) so the restore path leaves interrupts in the intended state. */
static inline void cli(void) { __asm volatile ("cpsid i" ::: "memory"); }
static inline void sei(void) { __asm volatile ("cpsie i" ::: "memory"); }
/* grbl's AVR status register, used by critical sections (`sreg=SREG; cli();
   ...; SREG=sreg;`). On Cortex-M3 this is the PRIMASK-bearing byte; pre-load
   it with the Cortex-M3 mask (0xFF) in the port's boot path (main.c). */
extern volatile uint8_t og_compat_sreg;
#define SREG og_compat_sreg
/* ISR(vect) -> a plain function; the body is portable grbl code and the vector
   name is used only as a concatenated token (need not be defined). On-target the
   hal/gd32f103 layer wires real NVIC vector handlers to these. */
#define ISR(vect) void avr_isr_##vect(void)
#endif
