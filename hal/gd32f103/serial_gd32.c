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
#include "rate_trace_gd32.h" /* DBG_RATE_TRACE: on-wire step-rate readout (diagnostic only) */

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

#ifdef DBG_RATE_TRACE
/* On-wire step-rate diagnostic state (docs/spec/16). rate_trace_snap/has are
   written by the TIM2 step ISR (stepper_gd32.c); rate_trace_request is set by the
   RX ISR below and consumed by serial_read() (main-loop context), which emits the
   snapshot through the normal TX ring. Compiled out unless -DDBG_RATE_TRACE. */
volatile rate_trace_t rate_trace_snap;
volatile uint8_t rate_trace_request = 0;
volatile uint8_t rate_trace_has = 0;
#endif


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


#ifdef DBG_RATE_TRACE
// --- On-wire step-rate trace emit (docs/spec/16) -----------------------------
// Runs in serial_read() (main-loop busy-spin), i.e. main-program context, so the
// serial_write() ring pushes below are race-free (single producer) and the bytes
// drain asynchronously via the TXE ISR — the step ISR is never blocked. Tiny
// self-contained formatters (no print.h dependency). Compiled out unless
// -DDBG_RATE_TRACE (`make firmware_rt`).
static void rt_put(uint32_t v) {
  char b[10]; uint8_t i = 0;
  if (v == 0) { serial_write('0'); return; }
  while (v && i < sizeof(b)) { b[i++] = (char)('0' + (v % 10)); v /= 10; }
  while (i) { serial_write((uint8_t)b[--i]); }
}
static void rt_str(const char *s) { while (*s) { serial_write((uint8_t)*s++); } }
static void rt_putf1000(uint32_t v) { // print v/1000 with 3 decimal places
  rt_put(v / 1000u); rt_str(".");
  uint32_t f = v % 1000u;
  if (f < 10u) { rt_str("00"); } else if (f < 100u) { rt_str("0"); }
  rt_put(f);
}
static void rate_trace_emit(void) {
  rate_trace_t s = rate_trace_snap;   // stable local copy for formatting
  if (!rate_trace_has) { rt_str("RT idle (no motion yet)\r\n"); return; }
  // hz = F_CPU / ((arr+1)*(psc+1)*2^am) = actual microstep rate on the wire.
  uint32_t denom = ((uint32_t)s.arr + 1u) * ((uint32_t)s.psc + 1u) * (1u << s.amass);
  uint32_t hz = denom ? ((uint32_t)F_CPU / denom) : 0u;
  rt_str("RT cpt="); rt_put(s.cpt);
  rt_str(" arr=");   rt_put(s.arr);
  rt_str(" psc=");   rt_put(s.psc);
  rt_str(" am=");    rt_put(s.amass);
  rt_str(" hz=");    rt_put(hz);
  rate_trace_dbg_t d = rate_trace_dbg; // stable local copy (written by st_prep_buffer)
  rt_str(" spm=");  rt_putf1000(d.step_per_mm_x1000);   // step_per_mm
  rt_str(" spd=");  rt_putf1000(d.max_speed_x1000);     // cruise speed (mm/min)
  rt_str(" pr=");   rt_putf1000(d.prog_rate_x1000);     // programmed_rate (mm/min)
  rt_str(" rr=");   rt_putf1000(d.rapid_rate_x1000);    // rapid_rate clamp ceiling
  rt_str(" nst=");  rt_put(d.n_step);                   // steps in segment
  rt_str(" dt_us="); rt_put(d.dt_us);                   // segment time (us)
  rt_str(" sr=");   rt_put(d.steps_remaining);          // steps remaining in block
  rt_str(" mm=");   rt_putf1000(d.mm_remaining_x1000);  // mm remaining in block
  rt_str(" cyc=");  rt_put(d.cycles);                   // cycles the prep computed
  rt_str(" den=");  rt_putf1000(d.denom_x1000);         // inv_rate denominator
  rt_str(" enst="); rt_put(s.n_step);                   // EXECUTED segment n_step
  rt_str(" hd=");   rt_put(d.head);                     // buffer write slot at prep
  rt_str(" tl=");   rt_put(d.tail);                     // ISR read slot at prep
  rt_str("\r\n");
}
#endif

/* ---- panel UI integration hooks (panel milestone; see serial_gd32.h) ----
   The idle hook turns grbl's own idle spin (protocol_main_loop's serial_read
   calls while the RX ring is empty) into the panel UI's cooperative clock —
   no grbl edits. serial_inject_line puts UI-generated G-code lines into the
   RX ring, the exact path host input takes, so grbl's parsing + alarm
   lockout apply unchanged. Both run in main-loop context; with no hook
   registered and no injection, behavior is identical to the verbatim grbl
   ring layer. */
static void (*g_serial_idle_hook)(void *user) = NULL;
static void *g_serial_idle_hook_user = NULL;

void serial_set_idle_hook(void (*fn)(void *user), void *user)
{
  g_serial_idle_hook = fn;
  g_serial_idle_hook_user = user;
}

void serial_inject_line(const char *s)
{
  if (s == NULL) { return; }

  /* The RX ring has two producers (this + the RX ISR), so the head/tail
     exchange is PRIMASK-guarded on the target — the same technique the
     USART1 dispatcher uses (grbl's SREG/cli shims cannot restore PRIMASK on
     this port; see the USART1_IRQHandler comment above). Host unit test:
     single-threaded, guard compiles out. */
#if defined(__arm__) && defined(__thumb__)
  uint32_t primask;
  __asm volatile ("mrs %0, PRIMASK" : "=r" (primask) :: "memory");
  __asm volatile ("cpsid i" ::: "memory");
#endif

  while (*s != '\0') {
    uint8_t next_head = serial_rx_buffer_head + 1;
    if (next_head == RX_RING_BUFFER) { next_head = 0; }
    if (next_head == serial_rx_buffer_tail) { break; } /* ring full: drop the rest */
    serial_rx_buffer[serial_rx_buffer_head] = (uint8_t)*s++;
    serial_rx_buffer_head = next_head;
  }
  /* Terminate the line so protocol_main_loop's EOL check fires. If the ring
     filled mid-line, the newline is dropped too (the partial line then merges
     with whatever comes next — acceptable for best-effort UI injection; the
     glue logs nothing here, the host stream itself shows the effect). */
  {
    uint8_t next_head = serial_rx_buffer_head + 1;
    if (next_head == RX_RING_BUFFER) { next_head = 0; }
    if (next_head != serial_rx_buffer_tail) {
      serial_rx_buffer[serial_rx_buffer_head] = '\n';
      serial_rx_buffer_head = next_head;
    }
  }

#if defined(__arm__) && defined(__thumb__)
  __asm volatile ("msr PRIMASK, %0" :: "r" (primask) : "memory");
#endif
}


// Fetches the first byte in the serial read buffer. Called by main program.
uint8_t serial_read()
{
#ifdef DBG_RATE_TRACE
  // Diagnostic: a '`' from the host (set by the RX ISR) requests the on-wire
  // step-rate trace. Emit it here (main-loop context) before servicing the read.
  if (rate_trace_request) { rate_trace_request = 0; rate_trace_emit(); }
#endif
  uint8_t tail = serial_rx_buffer_tail; // Temporary serial_rx_buffer_tail (to optimize for volatile)
  if (serial_rx_buffer_head == tail) {
    // Ring empty: this is grbl's idle spin — give the panel UI its cooperative
    // clock here (bounded, non-blocking; see serial_set_idle_hook). Incoming
    // bytes still buffer via the RX ISR while the hook runs.
    if (g_serial_idle_hook != NULL) { g_serial_idle_hook(g_serial_idle_hook_user); }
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

  #ifdef DBG_RATE_TRACE
    // '`' (0x60) is not a grbl command. Intercept it before the realtime switch /
    // RX buffering so grbl never sees it, and request a one-shot wire-rate trace.
    // The emit runs in serial_read() (main-loop context — race-free with
    // serial_write's single-producer TX ring). See rate_trace_gd32.h / spec 16.
    if (data == '`') { rate_trace_request = 1; return; }
  #endif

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
// The UDRE body is GATED on TBEIE (the GD32 twin of grbl's UDRIE0). TXE is set
// whenever the shift register is empty — including when idle with the TX ring
// empty — so routing on the bare TXE bit fired a spurious UDRE on every RX
// interrupt: it emitted a stale buffer byte AND advanced tail past head, so the
// ring read "full" and the next serial_write() spun forever. That is the Candle2
// soft-reset dead-end (0x18 -> RXNE ISR -> spurious UDRE -> the re-init's
// report_init_message() hung). Gating on TBEIE reproduces grbl's two-vector
// semantics: the UDRE body only runs when serial_write() armed it with data.
// A condition not set in this snapshot keeps its interrupt line asserted, so the
// NVIC re-enters here and it is handled on the next pass. RX is serviced first to
// drain DR promptly and avoid an overrun.
//
// PRIMASK save/restore around the dispatch. Cortex-M3 does NOT auto-save/restore
// PRIMASK on exception entry/exit, and grbl's critical sections
// (`uint8_t sreg = SREG; cli(); ...; SREG = sreg;`) cannot restore it on this
// port: `SREG` maps to the og_compat_sreg shadow byte, so `SREG = sreg` is a
// plain store that never writes the PRIMASK register — `cli()` (CPSID i) leaves
// PRIMASK=1 stranded. The 0x18 soft-reset path runs exactly one such critical
// section inside this ISR (RXNE -> mc_reset -> system_set_exec_state_flag), so
// without this bracket the ISR would return with PRIMASK=1 and every later
// interrupt — including the TXE that drains the re-init banner — would be dead.
// Saving PRIMASK on entry and restoring it on exit makes this ISR leave the
// interrupt state exactly as it found it (PRIMASK=0 for a maskable vector).
// Gated to the Cortex-M target: the host unit test compiles this same file, and
// `__arm__`/`__thumb__` are only defined for the arm-none-eabi -mthumb build.
void USART1_IRQHandler(void)
{
#if defined(__arm__) && defined(__thumb__)
  uint32_t primask;
  __asm volatile ("mrs %0, PRIMASK" : "=r" (primask) :: "memory");
#endif
  uint32_t sr = USART1_SR;
  uint32_t cr1 = USART1_CR1;
  if (sr & USART_SR_RXNE) { avr_isr_SERIAL_RX(); }
  if ((sr & USART_SR_TXE) && (cr1 & USART_CR1_TBEIE)) { avr_isr_SERIAL_UDRE(); }
#if defined(__arm__) && defined(__thumb__)
  __asm volatile ("msr PRIMASK, %0" :: "r" (primask) : "memory");
#endif
}