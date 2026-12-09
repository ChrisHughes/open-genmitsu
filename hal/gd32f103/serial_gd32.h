/*
  serial_gd32.h — GD32F103 host-serial port surface (M2(c)).

  The grbl-facing API is grbl's own serial.h (serial_init / serial_write /
  serial_read / serial_reset_read_buffer / serial_get_*_buffer_*), pulled in via
  grbl.h. This header only declares the ISR entry points that
  startup_gd32f103.s wires into the USART1 vector slot (the ISR(vect) shim turns
  grbl's ISR(SERIAL_RX)/ISR(SERIAL_UDRE) into plain functions named
  avr_isr_SERIAL_RX / avr_isr_SERIAL_UDRE), plus the uart1_init() bring-up this
  layer reuses from hal/gd32f103/uart_gd32f103.c.

  Part of open-genmitsu. GPLv3.
*/
#ifndef SERIAL_GD32_H
#define SERIAL_GD32_H

#include <stdint.h>

/* USART1 RX-not-empty ISR (realtime dispatch + RX ring-buffer write). */
void avr_isr_SERIAL_RX(void);
/* USART1 TX-buffer-empty ISR (TX ring-buffer streaming). */
void avr_isr_SERIAL_UDRE(void);
/* USART1 bring-up (clocks / PA9-TX / PA10-RX / BRR / UE|TE|RE). */
void uart1_init(uint32_t baud);

#endif /* SERIAL_GD32_H */