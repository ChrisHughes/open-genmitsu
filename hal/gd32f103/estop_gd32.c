/*
  estop_gd32.c — E-stop (PB2) emergency-stop input for GD32F103 (port surface).

  WHY THIS EXISTS
  The operator reported that the E-stop does nothing while the machine runs.
  Root cause: there was NO code path that reads the E-stop pin during operation.
  grbl 1.1h detects limits via an AVR pin-change interrupt (ISR(LIMIT_INT_vect));
  on this port those PCINT writes are absorbed inert (cpu_map_gd32.h) and the
  promised "poll path" was never built. grbl 1.1h also has NO dedicated E-stop
  pin concept at all (limits.c even warns against putting E-stop on the limit
  pins). So nothing ever observed PB2.

  DESIGN (owner bench-verified 2026-12-10: ACTIVE-LOW, press = FALLING edge)
  - The operator's live actuation test on the machine showed the E-stop press
    pulls PB2 LOW: rest = HIGH (held by the board pull-up), pressed = LOW (the
    E-stop opto/driver pulls to GND on actuation). So the E-stop is ACTIVE-LOW:
    PRESSED = PB2 LOW = a FALLING edge, RELEASED = PB2 HIGH.
    NOTE: this supersedes the 2026-12-07 pin reading recorded in
    docs/bench_evidence.md ("rest 0 / actuated 1, pressed = HIGH"), which did not
    match the machine's real behavior. The owner's actuation test is authoritative
    — that reading had the polarity backwards, which is why the e-stop only
    tripped on release (the rising edge) instead of on press.
  - We arm EXTI line 2 on PB2 FALLING-edge. On that edge estop_engaged() confirms
    PB2 is LOW, then we call mc_reset() — grbl's system kill (motion_control.c):
    it sets EXEC_RESET, stops spindle/coolant, and st_go_idle() de-energises the
    motors when in a motion state. The reset loop then re-inits into STATE_ALARM
    (homing enabled), which the operator clears with $X/$H. That is the documented
    "stop + latch + manual clear" behavior, and mc_reset() is the same function
    grbl's own limit ISR calls from interrupt context, so the pattern is
    established (and ISR-safe).

  CORRECTNESS NOTES
  - EXTI_PD is cleared BEFORE enabling, and re-confirmed each entry, so enabling
    cannot fire a spurious immediate alarm on a pin already HIGH.
  - mc_reset() may internally delay_ms() (st_go_idle's stepper-idle lock). That
    polls the free-running SysTick COUNTFLAG (system_gd32f103.c), which runs
    independently of this ISR, so it is safe from here. The stepper timers keep
    running, so the motors keep getting pulses during the (<= $1 ms) lock — the
    same bounded behavior as grbl's own limit ISR.
  - PRIMASK is saved/restored around the dispatch (same convention as
    serial_gd32.c): Cortex-M3 does not auto-restore PRIMASK on ISR exit, and
    grbl's critical sections in mc_reset() cannot restore it on this port.
  - Gated to Cortex-M (__arm__ && __thumb__) so the host unit test compiles the
    same file with a stubbed ISR body.

  Part of open-genmitsu. GPLv3.
*/
#include "grbl.h"          /* pulls config.h + cpu_map_gd32.h (board pin map) */
#include "estop_gd32.h"
#include "gpio_gd32f103.h" /* gpio_port_t + gpio_read */

/* Port/pin come from board_config.h (machine-specific; spec 10 §4c). */
static const gpio_port_t estop_port = (gpio_port_t)BOARD_ESTOP_PORT;
static const uint32_t    estop_pin  = BOARD_ESTOP_PIN;

/* True while the E-stop is engaged (pin reads its actuated level). Owner-verified
   polarity (2026-12-10): rest HIGH / pressed LOW (active-low), so engaged ==
   pin LOW. */
static bool estop_engaged(void)
{
  return !gpio_read(estop_port, estop_pin);
}

/* Arm EXTI line 2 on the E-stop pin, falling-edge (active-low press). Idempotent. */
void estop_init(void)
{
  /* AFIO: select the E-stop port for EXTI line 2. GD32 splits STM32's single
     EXTICR into AFIO_EXTISS0..3; line 2 lives in EXTISS0 EXTI2_SS[3:0] (bits
     11:8). UM §7.5: 0b0001 = PB2. Preserve the other lines' selections. */
  uint32_t sel;
  switch (BOARD_ESTOP_PORT) {
    case 'A': sel = 0x0UL; break;   /* EXTI2_SS = PA2 */
    case 'B': sel = 0x1UL; break;   /* EXTI2_SS = PB2 */
    case 'C': sel = 0x2UL; break;   /* EXTI2_SS = PC2 */
    default:  return;               /* unsupported port: fail safe, no arm */
  }
  /* Clear exactly EXTI2_SS [11:8] and write the port select, preserving every
     other EXTI line's selection. 0xFFFFF0FF masks out bits [11:8] only. */
  AFIO_EXTISS0 = (AFIO_EXTISS0 & 0xFFFFF0FFUL) | (sel << 8);

  EXTI_FTEN |=  (1UL << 2);         /* falling edge triggers line 2           */
  EXTI_PD   =   (1UL << 2);         /* clear any stale pending BEFORE enabling */
  EXTI_INTEN |= (1UL << 2);         /* unmask line 2 interrupt                 */

  /* EXTI2 = IRQ 9 (< 32) -> NVIC bank 0. Clear any pending, then enable. */
  NVIC_ICPR0 = (1UL << EXTI2_IRQn);
  NVIC_ISER0 = (1UL << EXTI2_IRQn);
}

#if defined(__arm__) && defined(__thumb__)
void EXTI2_IRQHandler(void)
{
  uint32_t primask;
  __asm volatile ("mrs %0, PRIMASK" : "=r" (primask) :: "memory");

  EXTI_PD = (1UL << 2);             /* acknowledge (write-1-to-clear) line 2  */

  if (estop_engaged()) {
    /* E-stop pressed -> grbl's system kill: EXEC_RESET + spindle/coolant stop +
       st_go_idle() (de-energise motors when in motion). The reset loop then
       re-inits into STATE_ALARM; operator clears with $X/$H. */
    mc_reset();
  }
  /* else: spurious pending (pin already back HIGH) — nothing to do; re-armed for
     the next falling (pressed) edge. */

  __asm volatile ("msr PRIMASK, %0" :: "r" (primask) : "memory");
}
#else
/* Host unit test: the real ISR body touches grbl/mc_reset + PRIMASK asm. Provide
   a stub that exercises nothing here (the host test drives the logic via the
   estop_* helpers + register stubs, not this vector). */
void EXTI2_IRQHandler(void) { }
#endif