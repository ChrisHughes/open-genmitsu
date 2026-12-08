/* AVR-compat shim: interrupt control. On GD32 cli()/sei() map to NVIC
   __disable_irq()/__enable_irq() in the hal layer; stubs for the size probe.
   Part of open-genmitsu. GPLv3. */
#ifndef OPEN_GENMITSU_AVRCOMPAT_INTERRUPT_H
#define OPEN_GENMITSU_AVRCOMPAT_INTERRUPT_H
static inline void cli(void) { }
static inline void sei(void) { }
/* grbl's AVR status register, used by system.c critical sections
   (`sreg=SREG; cli(); ...; SREG=sreg;`). Stand-in for M2(a) (compile); backed by
   og_compat_sreg in cpu_map_gd32.c. M2(c) wires real Cortex-M3 PRIMASK
   save/restore so those sections are genuinely interrupt-protected. */
extern volatile uint8_t og_compat_sreg;
#define SREG og_compat_sreg
/* ISR(vect) -> a plain function; the body is portable grbl code and the vector
   name is used only as a concatenated token (need not be defined). On-target the
   hal/gd32f103 layer wires real NVIC vector handlers to these. */
#define ISR(vect) void avr_isr_##vect(void)
#endif
