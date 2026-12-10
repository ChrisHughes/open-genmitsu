/* AVR-compat shim: interrupt control. On GD32 cli()/sei() map to the Cortex-M3
   PRIMASK (inline-asm CPSID/CPSIE — this toolchain ships newlib only, no CMSIS
    coreside_cm3.h, so __disable_irq/__enable_irq are unavailable).

    THE CRITICAL-SECTION PROBLEM (and why a shadow byte is NOT enough):
    grbl's critical-section idiom is
        uint8_t sreg = SREG; cli(); ...; SREG = sreg;
    On AVR this saves+restores the I-bit through the status register. On
    Cortex-M3 the interrupt state lives in the PRIMASK *register*, and a plain
    byte store (`SREG = sreg`) CANNOT write it. So if `cli()` masks via `cpsid i`
    and the restore is just a byte store, PRIMASK stays 1 after EVERY critical
    section — every later interrupt (USART1 TX that drains a status report, the
    TIM2 stepper ISR) is dead. That is the Candle2 lockup: '?' ->
    report_realtime_status() queues the report, then
    system_clear_exec_state_flag(EXEC_STATUS_REPORT) strands PRIMASK=1, the TXE
    ISR never fires, the report never leaves, and the port goes deaf. '$H' hits
    the same wall via the TIM2 stepper ISR.

    A macro CANNOT fix this: `SREG = sreg` is an assignment, and no C construct
    (statement-expression, cleanup attribute, register variable) is both a valid
    assignment target AND runs code on write. Verified empirically against the
    project toolchain (arm-none-eabi-gcc 14.3). So the fix lives in the ONE
    place that can run code on the restore path: the critical-section functions
    themselves. Those are the 8 system_set/clear_exec_* handlers in grbl
    system.c — the ONLY compiled grbl file that uses SREG/cli()/sei() (all other
    core files: 0 uses; serial.c is already replaced by serial_gd32.c). We fork
    system.c to hal/gd32f103/system_gd32.c and give those 8 functions a true
    PRIMASK save/restore via og_crit_enter()/og_crit_exit() below, leaving the
    submodule untouched (NO-EDIT policy, docs/PROVENANCE_grbl.md).

    og_compat_sreg remains as the shadow byte grbl's `sreg = SREG` reads, kept in
    sync by cli()/sei() so the forked handlers (and any stray SREG use) still
    behave. Part of open-genmitsu. GPLv3. */
#ifndef OPEN_GENMITSU_AVRCOMPAT_INTERRUPT_H
#define OPEN_GENMITSU_AVRCOMPAT_INTERRUPT_H
/* Cortex-M3 PRIMASK save/restore. og_compat_sreg is the saved-interrupt-state
   byte grbl's `sreg=SREG; ...; SREG=sreg;` reads/writes; cli()/sei() keep it in
   sync with the live PRIMASK so the restore path is genuine. */
extern volatile uint8_t og_compat_sreg;
#define SREG og_compat_sreg
#if defined(__arm__) && defined(__thumb__)
/* Save the live PRIMASK into og_compat_sreg, then mask (CPSID i). The byte now
   holds the state grbl captured in `sreg`, so a later `SREG = sreg` store is a
   no-op on the real interrupt state (which CPSID just set) — correct. */
static inline void cli(void)
{
  uint32_t pm;
  __asm volatile ("mrs %0, PRIMASK" : "=r" (pm) :: "memory");
  og_compat_sreg = (uint8_t)(pm & 1u);
  __asm volatile ("cpsid i" ::: "memory");
}
/* Re-enable (CPSIE i) and refresh og_compat_sreg so a subsequent `sreg=SREG`
   read reflects the now-enabled state. */
static inline void sei(void)
{
  __asm volatile ("cpsie i" ::: "memory");
  og_compat_sreg = 0;
}
/* TRUE critical-section primitives for the forked system_gd32.c handlers.
   og_crit_enter() returns the pre-mask PRIMASK (0/1) and masks; og_crit_exit(pm)
   restores PRIMASK from that value with `msr`. Unlike the `SREG = sreg` byte
   store, this genuinely writes the PRIMASK register, so the interrupt state is
   preserved across the critical section on every path (including early return).
   Gated to Cortex-M; the host build keeps them as benign no-ops. */
static inline uint32_t og_crit_enter(void)
{
  uint32_t pm;
  __asm volatile ("mrs %0, PRIMASK" : "=r" (pm) :: "memory");
  __asm volatile ("cpsid i" ::: "memory");
  return pm & 1u;
}
static inline void og_crit_exit(uint32_t pm)
{
  __asm volatile ("msr PRIMASK, %0" :: "r" (pm) : "memory");
}
#else
/* Host build (unit tests): no PRIMASK; keep the byte as a benign placeholder so
   the critical-section code compiles and the pure logic is still exercised. */
static inline void cli(void) { }
static inline void sei(void) { }
static inline uint32_t og_crit_enter(void) { return 0; }
static inline void og_crit_exit(uint32_t pm) { (void)pm; }
#endif
/* ISR(vect) -> a plain function; the body is portable grbl code and the vector
   name is used only as a concatenated token (need not be defined). On-target the
   hal/gd32f103 layer wires real NVIC vector handlers to these. */
#define ISR(vect) void avr_isr_##vect(void)
#endif
