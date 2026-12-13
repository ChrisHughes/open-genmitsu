/*
  test_serial_gd32.c — host unit test for the GD32 host-serial port
  (hal/gd32f103/serial_gd32.c, M2(c)).

  Compiles the REAL serial_gd32.c (grbl serial.c ring buffer + the GD32 USART1
  RX/TX ISRs) against the avr_compat shims + a tiny GD32-register stub, then
  exercises the actual serial functions: the RX/TX ring-buffer logic, the
  realtime-command dispatch in the RX ISR, and the TX streaming in the UDRE ISR.
  No hardware — the GD32 USART1 registers are a RAM-backed stub.

  Part of open-genmitsu. GPLv3.
*/
#include <stdio.h>
#include <stdint.h>
#include <string.h>

/* ---- GD32 register relocation for the host test ----
   serial_gd32.c accesses the USART1 / NVIC registers through gd32f103.h's
   USART1_BASE / NVIC_BASE. With -DOG_TEST_REGISTER_BASE_RELOCATE those resolve
   to the og_test_usart1_base / og_test_nvic_base symbols, which we strong-define
   here and initialise (in main) to point at a RAM register block — so the REAL
   serial_gd32.c register code runs on the host, unmodified. */
#include "grbl.h"   /* pulls gd32f103.h (relocated USART1_BASE / NVIC_BASE) */

/* RAM register block the relocated bases point at. */
#define OG_REG_BLOCK_SIZE 64
static uint32_t og_reg_block[OG_REG_BLOCK_SIZE] __attribute__((aligned(16)));
/* Strong definitions of the relocation symbols (gd32f103.h declares them extern
   under OG_TEST_REGISTER_BASE_RELOCATE). Values set in main() to &og_reg_block.
   uintptr_t (not uint32_t) so the 64-bit host address is not truncated. */
uintptr_t og_test_usart1_base;   /* USART1 SR/DR/BRR/CR1 base */
uintptr_t og_test_nvic_base;     /* NVIC bank-1 stubs base */

/* Convenience accessors into the relocated USART1 block (offsets per gd32f103.h). */
#define REG_USART1_SR   (*(volatile uint32_t *)(og_test_usart1_base + 0x00UL))
#define REG_USART1_DR   (*(volatile uint32_t *)(og_test_usart1_base + 0x04UL))
#define REG_USART1_CR1  (*(volatile uint32_t *)(og_test_usart1_base + 0x0CUL))

/* uart1_init is reused from uart_gd32f103.c (not compiled here); stub it. */
void uart1_init(uint32_t baud) { (void)baud; }
system_t sys;
volatile uint8_t sys_rt_exec_state = 0;
volatile uint8_t sys_rt_exec_motion_override = 0;
volatile uint8_t sys_rt_exec_accessory_override = 0;
int g_mc_reset_calls = 0;
void mc_reset(void) { g_mc_reset_calls++; }
void system_set_exec_state_flag(uint8_t mask) { sys_rt_exec_state |= mask; }
void system_set_exec_motion_override_flag(uint8_t mask) { sys_rt_exec_motion_override |= mask; }
void system_set_exec_accessory_override_flag(uint8_t mask) { sys_rt_exec_accessory_override |= mask; }

#include "serial_gd32.h"

static int g_checks = 0;
static int g_failed = 0;
#define CHECK(cond, msg) \
  do { \
    g_checks++; \
    if (!(cond)) { \
      g_failed++; \
      printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, msg); \
    } \
  } while (0)

/* Feed one byte through the RX ISR (simulate the hardware setting RBNE + DR). */
static void rx_feed(uint8_t data)
{
  REG_USART1_DR = data;
  REG_USART1_SR = USART_SR_RXNE;
  avr_isr_SERIAL_RX();
}

/* Ring-buffer logic: serial_write / serial_read / counts / reset.
   grbl semantics: serial_get_rx_buffer_available() = FREE space (= RX_BUFFER_SIZE
   when empty); serial_get_rx_buffer_count() = USED bytes. */
static void test_ring_buffer(void)
{
  printf("test_ring_buffer\n");
  /* Phase 1 — empty state (head==tail==0). */
  CHECK(serial_read() == SERIAL_NO_DATA, "empty rx -> SERIAL_NO_DATA");
  CHECK(serial_get_rx_buffer_available() == RX_BUFFER_SIZE, "empty rx: available = RX_BUFFER_SIZE (free)");
  CHECK(serial_get_rx_buffer_count() == 0, "empty rx: count = 0 (used)");
  CHECK(serial_get_tx_buffer_count() == 0, "empty tx count = 0");

  /* Phase 2 — fill to capacity from the clean state, then confirm overflow drops. */
  for (int i = 0; i < RX_BUFFER_SIZE; i++) { rx_feed((uint8_t)('a' + (i % 26))); }
  CHECK(serial_get_rx_buffer_available() == 0, "rx full: available = 0");
  CHECK(serial_get_rx_buffer_count() == RX_BUFFER_SIZE, "rx full: count = RX_BUFFER_SIZE");
  rx_feed('Z'); /* one past full must be dropped */
  CHECK(serial_get_rx_buffer_available() == 0, "rx overflow: available stays 0");
  CHECK(serial_get_rx_buffer_count() == RX_BUFFER_SIZE, "rx overflow: count stays full");

  /* Phase 3 — drain and verify FIFO order. */
  for (int i = 0; i < RX_BUFFER_SIZE; i++) {
    uint8_t expect = (uint8_t)('a' + (i % 26));
    CHECK(serial_read() == expect, "rx drains in FIFO order");
  }
  CHECK(serial_read() == SERIAL_NO_DATA, "rx empty after full drain");

  /* Phase 4 — TX buffer: serial_write queues; the UDRE ISR streams it out. */
  serial_write('X');
  serial_write('Y');
  CHECK(serial_get_tx_buffer_count() == 2, "two bytes queued in tx");
  CHECK((REG_USART1_CR1 & USART_CR1_TBEIE) != 0, "serial_write arms TBEIE");
  avr_isr_SERIAL_UDRE(); /* sends 'X' */
  CHECK((REG_USART1_DR & 0xFF) == 'X', "UDRE ISR sent first byte");
  CHECK(serial_get_tx_buffer_count() == 1, "tx count decremented");
  avr_isr_SERIAL_UDRE(); /* sends 'Y', drains */
  CHECK((REG_USART1_DR & 0xFF) == 'Y', "UDRE ISR sent second byte");
  CHECK(serial_get_tx_buffer_count() == 0, "tx drained");
  CHECK((REG_USART1_CR1 & USART_CR1_TBEIE) == 0, "TBEIE cleared when tx drained");

  /* Phase 5 — serial_reset_read_buffer discards pending RX bytes (functional). */
  rx_feed('q'); rx_feed('w');
  serial_reset_read_buffer();
  CHECK(serial_read() == SERIAL_NO_DATA, "reset_read_buffer drains rx -> NO_DATA");
}

/* Realtime-command dispatch in the RX ISR. */
static void test_realtime_dispatch(void)
{
  printf("test_realtime_dispatch\n");
  sys_rt_exec_state = 0; g_mc_reset_calls = 0;

  rx_feed(CMD_RESET);
  CHECK(g_mc_reset_calls == 1, "CMD_RESET invokes mc_reset()");

  rx_feed(CMD_STATUS_REPORT);
  CHECK((sys_rt_exec_state & EXEC_STATUS_REPORT) != 0, "'?' sets EXEC_STATUS_REPORT");

  rx_feed(CMD_CYCLE_START);
  CHECK((sys_rt_exec_state & EXEC_CYCLE_START) != 0, "'~' sets EXEC_CYCLE_START");

  rx_feed(CMD_FEED_HOLD);
  CHECK((sys_rt_exec_state & EXEC_FEED_HOLD) != 0, "'!' sets EXEC_FEED_HOLD");

  /* Extended-ASCII override (feed coarse+) sets the motion override flag. */
  sys_rt_exec_motion_override = 0;
  rx_feed(CMD_FEED_OVR_COARSE_PLUS);
  CHECK((sys_rt_exec_motion_override & EXEC_FEED_OVR_COARSE_PLUS) != 0, "feed-ovr+ sets motion override");

  /* A normal g-code char must NOT set any exec flag — it goes to the RX buffer. */
  sys_rt_exec_state = 0;
  uint8_t before = serial_get_rx_buffer_count();
  rx_feed('G');
  CHECK(serial_get_rx_buffer_count() == (uint8_t)(before + 1), "g-code char buffered (count+1), not dispatched");
  CHECK((sys_rt_exec_state & (EXEC_STATUS_REPORT|EXEC_CYCLE_START|EXEC_FEED_HOLD|EXEC_RESET)) == 0,
        "g-code char sets no exec flag");
}

/* USART1_IRQHandler dispatcher: the single M3 vector for IRQ 37. grbl's AVR core
   has TWO USART vectors (RX + UDRE); M3 has one per peripheral IRQ, so the
   dispatcher must read STAT and route RXNE -> RX body, TXE -> UDRE body. */
static void test_dispatcher(void)
{
  printf("test_dispatcher\n");

  /* Start from clean buffers. */
  serial_reset_read_buffer();                 /* RX empty */
  while (serial_get_tx_buffer_count() > 0) {  /* drain any TX (safety) */
    REG_USART1_SR = USART_SR_TXE;
    USART1_IRQHandler();
  }
  CHECK(serial_get_rx_buffer_count() == 0, "dispatcher: rx empty at start");
  CHECK(serial_get_tx_buffer_count() == 0, "dispatcher: tx empty at start");

  /* RXNE alone -> RX body buffers the byte. */
  REG_USART1_DR = 'R';
  REG_USART1_SR = USART_SR_RXNE;
  USART1_IRQHandler();
  CHECK(serial_get_rx_buffer_count() == 1, "dispatcher: RXNE -> RX body buffers byte");
  CHECK(serial_read() == 'R', "dispatcher: RXNE byte correct");

  /* TXE alone -> UDRE body; queued bytes stream out one per call. */
  serial_write('M');
  serial_write('N');
  CHECK(serial_get_tx_buffer_count() == 2, "dispatcher: 2 bytes queued");
  REG_USART1_SR = USART_SR_TXE;
  USART1_IRQHandler();
  CHECK((REG_USART1_DR & 0xFF) == 'M', "dispatcher: TXE -> UDRE sends first byte");
  CHECK(serial_get_tx_buffer_count() == 1, "dispatcher: tx 2->1");
  REG_USART1_SR = USART_SR_TXE;
  USART1_IRQHandler();
  CHECK((REG_USART1_DR & 0xFF) == 'N', "dispatcher: TXE -> UDRE sends second byte");
  CHECK(serial_get_tx_buffer_count() == 0, "dispatcher: tx drained");
  CHECK((REG_USART1_CR1 & USART_CR1_TBEIE) == 0, "dispatcher: TBEIE cleared on drain");

  /* RXNE + TXE together -> both bodies run. */
  serial_write('Q');
  REG_USART1_DR = 'B';
  REG_USART1_SR = USART_SR_RXNE | USART_SR_TXE;
  USART1_IRQHandler();
  CHECK(serial_get_rx_buffer_count() == 1, "dispatcher: RXNE+TXE -> RX ran");
  CHECK(serial_read() == 'B', "dispatcher: RXNE+TXE -> RX byte correct");
  CHECK((REG_USART1_DR & 0xFF) == 'Q', "dispatcher: RXNE+TXE -> UDRE ran");
  CHECK(serial_get_tx_buffer_count() == 0, "dispatcher: RXNE+TXE -> tx drained");

  /* No flags set -> no body runs, no side effects. */
  REG_USART1_SR = 0;
  uint8_t rx_before = serial_get_rx_buffer_count();
  USART1_IRQHandler();
  CHECK(serial_get_rx_buffer_count() == rx_before, "dispatcher: no flags -> no side effect");
}

/* REGRESSION — the Candle2 soft-reset dead-end (the 0x18 hang). When an RX
   interrupt arrives while the transmitter is IDLE (TXE set, TBEIE disarmed, TX
   ring empty), the dispatcher must NOT run the UDRE body. Pre-fix, routing on the
   bare TXE bit fired a spurious UDRE that emitted a stale buffer byte and advanced
   tail past head, so the ring read "full" and the next serial_write() spun forever
   (the re-init's report_init_message() never printed -> silent board). */
static void test_spurious_udre_regression(void)
{
  printf("test_spurious_udre_regression\n");
  /* Clean idle-transmitter state: drain any leftover TX, empty RX, TBEIE disarmed. */
  while (serial_get_tx_buffer_count() > 0) {
    REG_USART1_CR1 |= USART_CR1_TBEIE;
    REG_USART1_SR = USART_SR_TXE;
    USART1_IRQHandler();
  }
  serial_reset_read_buffer();
  REG_USART1_CR1 &= ~USART_CR1_TBEIE;
  CHECK(serial_get_tx_buffer_count() == 0, "regression: tx empty at start");
  CHECK((REG_USART1_CR1 & USART_CR1_TBEIE) == 0, "regression: TBEIE disarmed at start");

  /* The exact Candle2 condition: an RX byte arrives while the transmitter is IDLE
     (TXE set, TBEIE disarmed, TX ring empty) — e.g. the 0x18 soft-reset byte. */
  REG_USART1_DR = 'B';   /* bufferable g-code char (<=0x7F, not a realtime cmd) */
  REG_USART1_SR = USART_SR_RXNE | USART_SR_TXE;
  USART1_IRQHandler();

  /* RX body must still run (the byte is buffered for the main loop). */
  CHECK(serial_get_rx_buffer_count() == 1, "regression: RX body ran despite idle TXE");
  CHECK(serial_read() == 'B', "regression: RX byte buffered correctly");
  /* UDRE body must NOT run: ring tail untouched. Pre-fix it advanced tail past
     head on the empty ring, so the ring read "full" and serial_write spun. */
  CHECK(serial_get_tx_buffer_count() == 0, "regression: tx ring not corrupted");
  CHECK((REG_USART1_CR1 & USART_CR1_TBEIE) == 0, "regression: TBEIE stays disarmed");

  /* The payoff: with the ring intact, serial_write must NOT spin. Guarded so a
     regression fails cleanly instead of hanging the suite. */
  if (serial_get_tx_buffer_count() == 0) {
    serial_write('Z');
    CHECK(serial_get_tx_buffer_count() == 1, "regression: serial_write succeeds post-RX (no hang)");
  } else {
    CHECK(0, "regression: tx ring corrupted -> serial_write would hang");
  }
}

/* ---- panel UI integration: idle hook + RX-ring injection (panel milestone) ---- */
static int g_hook_calls = 0;
static int g_hook_user_seen = -1;
static void test_hook_fn(void *user) { g_hook_calls++; g_hook_user_seen = (int)(intptr_t)user; }

static void test_inject_and_idle_hook(void)
{
  printf("test_inject_and_idle_hook\n");

  /* Idle hook: fires on the EMPTY path of serial_read() only, with the user
     pointer, and can be removed with NULL. */
  g_hook_calls = 0; g_hook_user_seen = -1;
  serial_set_idle_hook(test_hook_fn, (void *)(intptr_t)42);
  CHECK(serial_read() == SERIAL_NO_DATA, "empty rx -> NO_DATA (with hook)");
  CHECK(g_hook_calls == 1, "hook fired once on empty read");
  CHECK(g_hook_user_seen == 42, "hook received the user pointer");

  rx_feed('A');
  CHECK(serial_read() == 'A', "rx feeds through with hook registered");
  CHECK(g_hook_calls == 1, "hook does NOT fire when data was available");
  CHECK(serial_read() == SERIAL_NO_DATA, "empty again -> NO_DATA");
  CHECK(g_hook_calls == 2, "hook fired again on the next empty read");

  serial_set_idle_hook(NULL, NULL);
  CHECK(serial_read() == SERIAL_NO_DATA, "empty rx -> NO_DATA (hook removed)");
  CHECK(g_hook_calls == 2, "removed hook no longer fires");

  /* Injection: line + automatic '\n' lands in the ring, drains FIFO. */
  serial_inject_line("$J=G91 X1.00 F1200");
  {
    const char *expect = "$J=G91 X1.00 F1200\n";
    for (const char *p = expect; *p != '\0'; p++) {
      CHECK(serial_read() == (uint8_t)*p, "injected line drains in order incl. newline");
    }
    CHECK(serial_read() == SERIAL_NO_DATA, "ring empty after injected line drains");
  }

  /* FIFO with pending host data: host byte first, then the injected line. */
  rx_feed('q');
  serial_inject_line("G92.1");
  CHECK(serial_read() == 'q', "pending host byte stays ahead of injection");
  CHECK(serial_read() == 'G', "injected line follows");
  for (int i = 0; i < 4; i++) { (void)serial_read(); } /* 92.1 */
  CHECK(serial_read() == '\n', "injected line terminated");
  CHECK(serial_read() == SERIAL_NO_DATA, "ring empty");

  /* NULL inject: no-op, no crash, ring untouched. (available(), not the
     deprecated count() — grbl's count() has an inherited off-by-one when
     head < tail; it is unused by grbl itself.) */
  serial_inject_line(NULL);
  CHECK(serial_get_rx_buffer_available() == RX_BUFFER_SIZE, "NULL inject is a no-op");

  /* Ring full: injection drops (best-effort, documented) and does not corrupt. */
  for (int i = 0; i < RX_BUFFER_SIZE; i++) { rx_feed((uint8_t)('a' + (i % 26))); }
  CHECK(serial_get_rx_buffer_available() == 0, "rx filled to capacity");
  serial_inject_line("ABC");
  CHECK(serial_get_rx_buffer_available() == 0, "full ring: injection dropped, still full");
  /* Drain, then a fresh inject works again. */
  for (int i = 0; i < RX_BUFFER_SIZE; i++) { (void)serial_read(); }
  serial_inject_line("Hi");
  CHECK(serial_read() == 'H', "post-drain inject works");
  CHECK(serial_read() == 'i', "post-drain inject works (2)");
  CHECK(serial_read() == '\n', "post-drain inject newline");
  CHECK(serial_read() == SERIAL_NO_DATA, "ring empty after post-drain inject");

  /* Partial fit: a line longer than the free space is truncated at the ring
     boundary (documented best-effort); the ring stays consistent. Feed 126
     bytes leaving 2 free slots, inject a 10-char line: exactly 2 chars land,
     the rest (and the newline) drop. Drain order: the 126 pre-existing bytes
     first, then the 2 injected. */
  serial_reset_read_buffer();
  for (int i = 0; i < RX_BUFFER_SIZE - 2; i++) { rx_feed((uint8_t)('z')); }
  CHECK(serial_get_rx_buffer_available() == 2, "2 free slots left");
  serial_inject_line("0123456789");
  int zseen = 0;
  uint8_t c;
  /* NB: this loop consumes the first non-'z' byte — assert on `c`, don't
     re-read it (re-reading would shift every following expectation). */
  while ((c = serial_read()) == 'z') { zseen++; }
  CHECK(zseen == RX_BUFFER_SIZE - 2, "pre-existing bytes drain first (126)");
  CHECK(c == '0', "first injected char landed in free slot");
  CHECK(serial_read() == '1', "second injected char landed in free slot");
  CHECK(serial_read() == SERIAL_NO_DATA, "rest of line + newline dropped at ring boundary");
}

int main(void)
{
  /* Point the relocated register bases at the RAM block before any ISR runs. */
  og_test_usart1_base = (uintptr_t)&og_reg_block[0];
  og_test_nvic_base   = (uintptr_t)&og_reg_block[16];
  printf("== serial_gd32 host unit tests ==\n");
  test_ring_buffer();
  test_realtime_dispatch();
  test_dispatcher();
  test_spurious_udre_regression();
  test_inject_and_idle_hook();
  printf("-- %d/%d checks passed --\n", g_checks - g_failed, g_checks);
  return g_failed ? 1 : 0;
}