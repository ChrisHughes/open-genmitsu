/*
  iotest_main.c — M1 IO-layer bench test firmware (GD32F103 3018-ProVer-V2).

  Validates the GPIO layer + board pin map on the bench BEFORE grbl integration
  (SD-flash iterations are expensive; prove IO first — build plan M1).

  - Reports raw pin levels every 500 ms: limits X/Y/Z (PB6/7/8), E-stop (PB4),
    probe (PC0), air-assist (PA11). Toggle the switches/E-stop by hand and watch
    the bits change = bench test T3 (partial) pin identification.
  - BOP/BC self-test on the air-assist pin: empirical confirmation of the GD32
    set/clear register layout + the JTAG/SWD pin release (ledger A10).
  - Serial commands (polled RX, USART1 115200): 'h' help, 'a' toggle air-assist,
    's' run self-test.

  Read-only by default: no motion, no step pulses. Part of open-genmitsu. GPLv3.
*/
#include <stdint.h>
#include <stdbool.h>

#include "gd32f103.h"
#include "gpio_gd32f103.h"
#include "board_init.h"
#include "board_config.h"

void uart1_init(uint32_t baud);
void uart1_send_string(const char *s);
int uart1_available(void);
int uart1_getc(void);
void delay_ms(uint32_t ms);

static gpio_port_t P(char c) { return (gpio_port_t)c; }

static void send_bool(bool v) { uart1_send_string(v ? "1" : "0"); }

static void send_u32(uint32_t v)
{
  char buf[11];
  int i = 10;
  buf[10] = '\0';
  do { buf[--i] = (char)('0' + (v % 10)); v /= 10; } while (v);
  uart1_send_string(&buf[i]);
}

static void send_hex32(uint32_t v)
{
  static const char H[] = "0123456789ABCDEF";
  char buf[9];
  int i;
  uart1_send_string("0x");
  for (i = 0; i < 8; i++) {
    buf[7 - i] = H[(v >> (4 * i)) & 0xFUL];
  }
  buf[8] = '\0';
  uart1_send_string(buf);
}

static void report_pins(void)
{
  uart1_send_string("X:"); send_bool(gpio_read(P(BOARD_LIMIT_X_PORT), BOARD_LIMIT_X_PIN));
  uart1_send_string(" Y:"); send_bool(gpio_read(P(BOARD_LIMIT_Y_PORT), BOARD_LIMIT_Y_PIN));
  uart1_send_string(" Z:"); send_bool(gpio_read(P(BOARD_LIMIT_Z_PORT), BOARD_LIMIT_Z_PIN));
  uart1_send_string(" ES:"); send_bool(gpio_read(P(BOARD_ESTOP_PORT), BOARD_ESTOP_PIN));
  uart1_send_string(" PR:"); send_bool(gpio_read(P(BOARD_PROBE_PORT), BOARD_PROBE_PIN));
  uart1_send_string(" AIR:"); send_bool(gpio_read(P(BOARD_AIR_ASSIST_PORT), BOARD_AIR_ASSIST_PIN));
  uart1_send_string("\r\n");
}

/* Empirical BOP/BC check (ledger A10): set -> pin must read 1, clear -> 0.
   Leaves the air-assist pin LOW (relay off) when done. */
static void selftest_bop_bc(void)
{
  char ps[2] = { (char)BOARD_AIR_ASSIST_PORT, '\0' };
  uart1_send_string("[selftest] GD32 BOP(set)/BC(clear) on P");
  uart1_send_string(ps);
  send_u32(BOARD_AIR_ASSIST_PIN);
  uart1_send_string("\r\n");

  gpio_configure(P(BOARD_AIR_ASSIST_PORT), BOARD_AIR_ASSIST_PIN, GPIO_MODE_OUTPUT_PP);

  gpio_set(P(BOARD_AIR_ASSIST_PORT), BOARD_AIR_ASSIST_PIN);
  bool after_set = gpio_read(P(BOARD_AIR_ASSIST_PORT), BOARD_AIR_ASSIST_PIN);
  uart1_send_string("  BOP set  -> pin reads "); send_bool(after_set);
  uart1_send_string(after_set ? "  OK (1 = set works)\r\n"
                              : "  FAIL (0 — BOP semantics inverted? ledger A10)\r\n");

  gpio_clear(P(BOARD_AIR_ASSIST_PORT), BOARD_AIR_ASSIST_PIN);
  bool after_clear = gpio_read(P(BOARD_AIR_ASSIST_PORT), BOARD_AIR_ASSIST_PIN);
  uart1_send_string("  BC clear -> pin reads "); send_bool(after_clear);
  uart1_send_string(after_clear ? "  FAIL (1 — BC did not clear? ledger A10)\r\n"
                                : "  OK (0 = clear works)\r\n");
  uart1_send_string(after_set && !after_clear
                      ? "[selftest] RESULT: PASS — GD32 BOP/BC layout confirmed (A10)\r\n"
                      : "[selftest] RESULT: FAIL — see lines above (ledger A10)\r\n");
}

/* Print the AFIO_MAPR readback after the JTAG/SWD release: did the SWJ_CFG write
   take? PB4 (E-stop) and PA15 (Y-dir) are JTAG pins — if the release did not take,
   the ES bit stays stuck under NJTRST ownership (internal pull-up -> reads 1) no
   matter what the button does. Diagnostic for the 2026-12-07 bench report
   ("ES does not work"); ledger A10. */
static void report_swj_release(void)
{
  uint32_t mapr = AFIO_MAPR;
  uint32_t swj = (mapr >> 24) & 0x7UL;
  uart1_send_string("[diag] AFIO_MAPR="); send_hex32(mapr);
  uart1_send_string(" SWJ_CFG(bits 26:24)="); send_u32(swj);
  uart1_send_string(swj == 0x3UL
      ? "  OK (011 = JTAG-DP+SW-DP off; PB4/PA15 free)\r\n"
      : "  CHECK (expected 011 — release may not have taken; A10)\r\n");
}

static void poll_rx(void)
{
  while (uart1_available()) {
    int c = uart1_getc();
    if (c == 'a') {
      bool cur = gpio_read(P(BOARD_AIR_ASSIST_PORT), BOARD_AIR_ASSIST_PIN);
      gpio_write(P(BOARD_AIR_ASSIST_PORT), BOARD_AIR_ASSIST_PIN, !cur);
      uart1_send_string("[cmd] air-assist -> "); send_bool(!cur); uart1_send_string("\r\n");
    } else if (c == 's') {
      selftest_bop_bc();
    } else if (c == 'h') {
      uart1_send_string("[help] 'a' toggle air | 's' BOP/BC self-test | 500 ms pin report\r\n");
    }
  }
}

int main(void)
{
  uart1_init(115200);
  board_init_io();

  uart1_send_string("\r\n=== open-genmitsu IO test (M1) ===\r\n");
  uart1_send_string("GD32F103 @ 72 MHz | raw pin levels | 'h'=help 'a'=air 's'=selftest\r\n");
  report_swj_release();
  selftest_bop_bc();

  for (;;) {
    for (uint32_t slice = 0; slice < 10; slice++) {
      delay_ms(50);
      poll_rx();
    }
    report_pins();
  }
  return 0; /* not reached */
}