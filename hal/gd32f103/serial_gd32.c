/*
  serial_gd32.c — GD32F103 host-serial port of grbl's serial.c (M2(c)).

  grbl 1.1h serial.c is a thin, mostly-portable ring-buffer layer: the only
  AVR-coupled pieces are serial_init() (AVR UBRR/UCSR registers), the
  ISR(SERIAL_UDRE) transmit ISR (UDR0 / UCSR0B), and ISR(SERIAL_RX) (UDR0).
  Everything else — the RX/TX ring buffers, serial_read/serial_write, the
  realtime-command dispatch, and serial_reset_read_buffer — is pure C.

  This file reproduces those ring buffers VERBATIM (host-testable: the pure
  logic compiles standalone) and replaces the three AVR pieces with GD32
  USART1 (host UART, PA9/PA10, 115200 8N1):
    - serial_init():      reuse uart1_init() (clocks/pins/BRR/UE|TE|RE), then arm
                          the RXNE interrupt + the USART1 NVIC line (IRQ 37, bank 1).
                          TBEIE is armed per-byte by serial_write(), like grbl.
    - avr_isr_SERIAL_RX:  the ISR(SERIAL_RX) body — realtime-command dispatch +
                          RX ring-buffer write (reads USART1_DR).
    - avr_isr_SERIAL_UDRE: the ISR(SERIAL_UDRE) body — TX ring-buffer streaming
                          (writes USART1_DR, clears TBEIE when drained).
    - USART1_IRQHandler:  the single M3 vector for IRQ 37; reads STAT and routes to
                          the RX / UDRE bodies above (grbl has two AVR vectors).
  startup_gd32f103.s points vector 53 (IRQ 37) at USART1_IRQHandler (weak default
  = Default_Handler, so banner/iotest, which link no serial, still resolve).

  Part of open-genmitsu. GPLv3.
*/
#include "grbl.h"          /* pulls config.h (CMD_* macros) + cpu_map_gd32.h */
#include "serial_gd32.h"

/* GD32F103 host UART bring-up (clocks / PA9-TX / PA10-RX / BRR / UE|TE|RE).
   Reused from the banner/iotest path (hal/gd32f103/uart_gd32f103.c). */
void uart1_init(uint32_t baud);

/* ---- RX/TX ring buffers (verbatim from grbl serial.c) ---- */
#define RX_RING_BUFFER (RX_BUFFER_SIZE+1)
#define TX_RING_BUFFER (TX_BUFFER_SIZE+1)

uint8_t serial_rx_buffer[RX_RING_BUFFER];
uint8_t serial_rx_buffer_head = 0;
volatile uint8_t serial_rx_buffer_tail = 0;

uint8_t serial_tx_buffer[TX_RING_BUFFER];
uint8_t serial_tx_buffer_head = 0;
volatile uint8_t serial_tx_buffer_tail = 0;


// Returns the number of bytes available in the RX serial buffer.
uint8_t serial_get_rx_buffer_available()
{
  uint8_t rtail = serial_rx_buffer_tail; // Copy to limit multiple calls to volatile
  if (serial_rx_buffer_head >= rtail) { return(RX_BUFFER_SIZE - (serial_rx_buffer_head-rtail)); }
  return((rtail-serial_rx_buffer_head-1));
}


// Returns the number of bytes used in the RX serial buffer.
// NOTE: Deprecated. Not used unless classic status reports are enabled in config.h.
uint8_t serial_get_rx_buffer_count()
{
  uint8_t rtail = serial_rx_buffer_tail; // Copy to limit multiple calls to volatile
  if (serial_rx_buffer_head >= rtail) { return(serial_rx_buffer_head-rtail); }
  return (RX_BUFFER_SIZE - (rtail-serial_rx_buffer_head));
}


// Returns the number of bytes used in the TX serial buffer.
uint8_t serial_get_tx_buffer_count()
{
  uint8_t ttail = serial_tx_buffer_tail; // Copy to limit multiple calls to volatile
  if (serial_tx_buffer_head >= ttail) { return(serial_tx_buffer_head-ttail); }
  return (TX_RING_BUFFER - (ttail-serial_tx_buffer_head));
}


// Setup serial baud rate and interrupts. (GD32 replacement for grbl's AVR
// serial_init: reuse the proven uart1_init bring-up, then arm the RXNE/TXE
// interrupts + the USART1 NVIC line.)
void serial_init()
{
  uart1_init(BAUD_RATE);
  // Arm the RX-not-empty interrupt ONLY — grbl enables RXCIE0 here, NOT UDRIE0.
  // The TX-buffer-empty interrupt (TBEIE) is armed per-byte by serial_write(),
  // mirroring grbl's UDRIE0; arming it here with an empty TX buffer would fire a
  // spurious TXE interrupt at once (TXE is set at reset) and stream garbage. The
  // RXNE interrupt also fires on overrun (RBNEIE covers ORERR), so a lost byte
  // still re-syncs the reader via the ORERR clear in avr_isr_SERIAL_RX.
  USART1_CR1 |= USART_CR1_RBNEIE;
  // USART1 = IRQ 37 (>= 32) -> NVIC bank 1. Clear any pending, then enable.
  NVIC_ICPR1 = (1UL << (USART1_IRQn - 32UL));
  NVIC_ISER1 = (1UL << (USART1_IRQn - 32UL));
}


// Writes one byte to the TX serial buffer. Called by main program.
void serial_write(uint8_t data) {
  // Calculate next head
  uint8_t next_head = serial_tx_buffer_head + 1;
  if (next_head == TX_RING_BUFFER) { next_head = 0; }

  // Wait until there is space in the buffer
  while (next_head == serial_tx_buffer_tail) {
    if (sys_rt_exec_state & EXEC_RESET) { return; } // Only check for abort to avoid an endless loop.
  }

  // Store data and advance head
  serial_tx_buffer[serial_tx_buffer_head] = data;
  serial_tx_buffer_head = next_head;

  // Enable TXE interrupt to make sure tx-streaming is running
  USART1_CR1 |= USART_CR1_TBEIE;
}
// TX-buffer-empty interrupt (grbl ISR(SERIAL_UDRE)): stream one byte from the
// TX ring buffer to USART1_DR; stop when drained.
void avr_isr_SERIAL_UDRE(void)
{
  uint8_t tail = serial_tx_buffer_tail; // Temporary serial_tx_buffer_tail (to optimize for volatile)

  // Send a byte from the buffer
  USART1_DR = serial_tx_buffer[tail];

  // Update tail position
  tail++;
  if (tail == TX_RING_BUFFER) { tail = 0; }

  serial_tx_buffer_tail = tail;

  // Turn off TXE interrupt to stop tx-streaming if this concludes the transfer
  if (tail == serial_tx_buffer_head) { USART1_CR1 &= ~USART_CR1_TBEIE; }
}


// Fetches the first byte in the serial read buffer. Called by main program.
uint8_t serial_read()
{
  uint8_t tail = serial_rx_buffer_tail; // Temporary serial_rx_buffer_tail (to optimize for volatile)
  if (serial_rx_buffer_head == tail) {
    return SERIAL_NO_DATA;
  } else {
    uint8_t data = serial_rx_buffer[tail];

    tail++;
    if (tail == RX_RING_BUFFER) { tail = 0; }
    serial_rx_buffer_tail = tail;

    return data;
  }
}


// RX-not-empty interrupt (grbl ISR(SERIAL_RX)): realtime-command dispatch +
// RX ring-buffer write. Verbatim from grbl serial.c; UDR0 -> USART1_DR.
void avr_isr_SERIAL_RX(void)
{
  uint8_t data = (uint8_t)USART1_DR;
  uint8_t next_head;

  if (USART1_SR & USART_SR_ORERR) {
    // Overrun: reading DR above cleared RBNE; the STAT read here + DR read clear
    // ORERR (GD32: read STAT then DATA). Drop the byte to re-sync the stream.
    (void)USART1_SR;
  }

  // Pick off realtime command characters directly from the serial stream. These characters are
  // not passed into the main buffer, but these set system state flag bits for realtime execution.
  switch (data) {
    case CMD_RESET:         mc_reset(); break; // Call motion control reset routine.
    case CMD_STATUS_REPORT: system_set_exec_state_flag(EXEC_STATUS_REPORT); break; // Set as true
    case CMD_CYCLE_START:   system_set_exec_state_flag(EXEC_CYCLE_START); break; // Set as true
    case CMD_FEED_HOLD:     system_set_exec_state_flag(EXEC_FEED_HOLD); break; // Set as true
    default :
      if (data > 0x7F) { // Real-time control characters are extended ACSII only.
        switch(data) {
          case CMD_SAFETY_DOOR:   system_set_exec_state_flag(EXEC_SAFETY_DOOR); break; // Set as true
          case CMD_JOG_CANCEL:
            if (sys.state & STATE_JOG) { // Block all other states from invoking motion cancel.
              system_set_exec_state_flag(EXEC_MOTION_CANCEL);
            }
            break;
          #ifdef DEBUG
            case CMD_DEBUG_REPORT: {uint8_t sreg = SREG; cli(); bit_true(sys_rt_exec_debug,EXEC_DEBUG_REPORT); SREG = sreg;} break;
          #endif
          case CMD_FEED_OVR_RESET: system_set_exec_motion_override_flag(EXEC_FEED_OVR_RESET); break;
          case CMD_FEED_OVR_COARSE_PLUS: system_set_exec_motion_override_flag(EXEC_FEED_OVR_COARSE_PLUS); break;
          case CMD_FEED_OVR_COARSE_MINUS: system_set_exec_motion_override_flag(EXEC_FEED_OVR_COARSE_MINUS); break;
          case CMD_FEED_OVR_FINE_PLUS: system_set_exec_motion_override_flag(EXEC_FEED_OVR_FINE_PLUS); break;
          case CMD_FEED_OVR_FINE_MINUS: system_set_exec_motion_override_flag(EXEC_FEED_OVR_FINE_MINUS); break;
          case CMD_RAPID_OVR_RESET: system_set_exec_motion_override_flag(EXEC_RAPID_OVR_RESET); break;
          case CMD_RAPID_OVR_MEDIUM: system_set_exec_motion_override_flag(EXEC_RAPID_OVR_MEDIUM); break;
          case CMD_RAPID_OVR_LOW: system_set_exec_motion_override_flag(EXEC_RAPID_OVR_LOW); break;
          case CMD_SPINDLE_OVR_RESET: system_set_exec_accessory_override_flag(EXEC_SPINDLE_OVR_RESET); break;
          case CMD_SPINDLE_OVR_COARSE_PLUS: system_set_exec_accessory_override_flag(EXEC_SPINDLE_OVR_COARSE_PLUS); break;
          case CMD_SPINDLE_OVR_COARSE_MINUS: system_set_exec_accessory_override_flag(EXEC_SPINDLE_OVR_COARSE_MINUS); break;
          case CMD_SPINDLE_OVR_FINE_PLUS: system_set_exec_accessory_override_flag(EXEC_SPINDLE_OVR_FINE_PLUS); break;
          case CMD_SPINDLE_OVR_FINE_MINUS: system_set_exec_accessory_override_flag(EXEC_SPINDLE_OVR_FINE_MINUS); break;
          case CMD_SPINDLE_OVR_STOP: system_set_exec_accessory_override_flag(EXEC_SPINDLE_OVR_STOP); break;
          case CMD_COOLANT_FLOOD_OVR_TOGGLE: system_set_exec_accessory_override_flag(EXEC_COOLANT_FLOOD_OVR_TOGGLE); break;
          #ifdef ENABLE_M7
            case CMD_COOLANT_MIST_OVR_TOGGLE: system_set_exec_accessory_override_flag(EXEC_COOLANT_MIST_OVR_TOGGLE); break;
          #endif
        }
        // Throw away any unfound extended-ASCII character by not passing it to the serial buffer.
      } else { // Write character to buffer
        next_head = serial_rx_buffer_head + 1;
        if (next_head == RX_RING_BUFFER) { next_head = 0; }

        // Write data to buffer unless it is full.
        if (next_head != serial_rx_buffer_tail) {
          serial_rx_buffer[serial_rx_buffer_head] = data;
          serial_rx_buffer_head = next_head;
        }
      }
  }
}


void serial_reset_read_buffer()
{
  serial_rx_buffer_tail = serial_rx_buffer_head;
}


// USART1 global interrupt (IRQ 37) — the single Cortex-M3 vector for the host
// UART. grbl's AVR core has TWO USART vectors (USART_RX_vect + USART_UDRE_vect);
// M3 gives one per peripheral IRQ, so this dispatcher reads the GD32 STAT register
// once and routes to the matching handler body:
//   RBNE/RXNE -> avr_isr_SERIAL_RX    (grbl ISR(SERIAL_RX), armed by RXCIE0)
//   TXE       -> avr_isr_SERIAL_UDRE  (grbl ISR(SERIAL_UDRE), armed by UDRIE0)
// A condition not set in this snapshot keeps its interrupt line asserted, so the
// NVIC re-enters here and it is handled on the next pass. RX is serviced first to
// drain DR promptly and avoid an overrun.
void USART1_IRQHandler(void)
{
  uint32_t sr = USART1_SR;
  if (sr & USART_SR_RXNE) { avr_isr_SERIAL_RX(); }
  if (sr & USART_SR_TXE)  { avr_isr_SERIAL_UDRE(); }
}