/*
  serial_gd32.h — GD32F103 host-serial port surface (M2(c)).

  The grbl-facing API is grbl's own serial.h (serial_init / serial_write /
  serial_read / serial_reset_read_buffer / serial_get_*_buffer_*), pulled in via
  grbl.h. This header declares the USART1 vector entry point that
  startup_gd32f103.s wires into vector slot 53 (IRQ 37) — USART1_IRQHandler, the
  single Cortex-M3 dispatcher that reads STAT and routes to the two grbl ISR
  bodies (avr_isr_SERIAL_RX / avr_isr_SERIAL_UDRE, produced by the ISR(vect)
  shim) — plus the uart1_init() bring-up this layer reuses from
  hal/gd32f103/uart_gd32f103.c.

  Part of open-genmitsu. GPLv3.
*/
#ifndef SERIAL_GD32_H
#define SERIAL_GD32_H

#include <stdint.h>

/* USART1 RX-not-empty ISR (realtime dispatch + RX ring-buffer write). */
void avr_isr_SERIAL_RX(void);
/* USART1 TX-buffer-empty ISR (TX ring-buffer streaming). */
void avr_isr_SERIAL_UDRE(void);
/* USART1 global interrupt (IRQ 37) — the single Cortex-M3 vector for the host
   UART. Reads STAT and routes to avr_isr_SERIAL_RX (RXNE) / avr_isr_SERIAL_UDRE
   (TXE). startup_gd32f103.s points vector 53 here (weak default = Default_Handler,
   so banner/iotest, which link no serial, still resolve). */
void USART1_IRQHandler(void);
/* USART1 bring-up (clocks / PA9-TX / PA10-RX / BRR / UE|TE|RE). */
void uart1_init(uint32_t baud);

/* ---- panel UI integration hooks (panel milestone; spec 19 §5) ----
   Two additions on this port file, both main-loop-context, both documented
   in ui_machine_gd32.c / spec 19 §5. Neither changes grbl-facing behavior:
   with no hook registered and no injection, serial_read/serial_write behave
   exactly as the verbatim grbl ring layer. */

/* Idle hook: called from serial_read() whenever the RX ring is empty — i.e.
   inside grbl's own idle spin ("this is also where Grbl idles while waiting
   for something to do", grbl protocol.c). That gives the panel UI a
   cooperative clock without editing grbl. The hook MUST be bounded and
   non-blocking: it runs between every polled character, and while it runs
   incoming bytes still buffer in the RX ring via the RX ISR. NULL removes
   the hook. */
void serial_set_idle_hook(void (*fn)(void *user), void *user);

/* Inject one G-code line into the RX ring — the exact path host input takes,
   so grbl's parsing, line handling, and alarm lockout apply unchanged to
   UI-generated commands. A '\n' is appended automatically (grbl processes
   the line at EOL). Constraints:
     - printable ASCII only; grbl realtime characters (0x18, '!', '~', '?',
       0x80+) are intercepted by the RX ISR, not the ring, and must not be
       injected (UI realtime intents go through the EXEC flags instead).
     - best-effort: if the ring is full the remainder (and the newline) is
       dropped — UI lines are short; a full ring means something else is
       streaming faster than we inject.
     - the RX ring has two producers (this + the RX ISR), so the write is
       PRIMASK-guarded on the Cortex-M target (host unit test: single-thread,
       guard compiles out). */
void serial_inject_line(const char *s);

#endif /* SERIAL_GD32_H */