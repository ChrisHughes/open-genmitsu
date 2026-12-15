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
#include "cpu_map_gd32.h"   /* the REAL LIMIT_PIN/LIMIT_MASK/*_LIMIT_BIT macros
                               (ledger A18) — the spike must test the exact
                               expressions limits.c:80 computes, not a copy */

void uart1_init(uint32_t baud);
void uart1_send_string(const char *s);
void uart1_send_byte(char c);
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

/* Boot diagnostics for the ES/PR investigation (2026-12-07 bench report:
   ES+PR stuck at 1). Rules out, in order: clock gating (RCC readback),
   JTAG release not taking (MAPR readback), config writes not sticking
   (CRL nibble readback for PB4/PC0). Ledger A10. */
static void report_boot_diagnostics(void)
{
  uart1_send_string("[diag] RCC_APB2ENR="); send_hex32(RCC_APB2ENR);
  uart1_send_string("  (bits 0=AFIO 2=IOPA 3=IOPB 4=IOPC 14=USART1)\r\n");

  uint32_t pcfo = AFIO_PCF0;
  uint32_t swj = (pcfo >> 24) & 0x7UL;
  uart1_send_string("[diag] AFIO_PCF0="); send_hex32(pcfo);
  uart1_send_string("  SWJ_CFG(26:24)="); send_u32(swj);
  uart1_send_string(swj == 0x2UL ? "  OK (010 = JTAG-DP off; PA15/PB3/PB4 free)\r\n"
                   : swj == 0x4UL ? "  OK (100 = all debug pins free)\r\n"
                   : swj == 0x1UL ? "  OK (001 = NJTRST off; PB4 free)\r\n"
                   : swj == 0x0UL ? "  CHECK (000 = reset default; PB4 held by NJTRST PU!)\r\n"
                                   : "  CHECK (forbidden encoding?! UM Table 7-3)\r\n");

  uint32_t nib_pb4 = (GPIOB_CRL >> 16) & 0xFUL;   /* PB4 -> CRL bits [19:16] */
  uart1_send_string("[diag] PB4 CRL nibble="); send_u32(nib_pb4);
  uart1_send_string(nib_pb4 == 0x8UL ? "  OK (0x8 pull-up input)\r\n"
                                     : "  CHECK (expected 0x8)\r\n");

  uint32_t nib_pc0 = GPIOC_CRL & 0xFUL;           /* PC0 -> CRL bits [3:0]  */
  uart1_send_string("[diag] PC0 CRL nibble="); send_u32(nib_pc0);
  uart1_send_string(nib_pc0 == 0x8UL ? "  OK (0x8 pull-up input)\r\n"
                                     : "  CHECK (expected 0x8)\r\n");
}

/* 'j' — SWJ_CFG encoding sweep (ledger A10). Writes each candidate encoding
   (000..011), reads it back, re-asserts the PB4 input config, and samples ES
   for 3 s — TAP the E-stop once per window. The encoding whose window reports
   "ES CHANGED" is the one that actually frees PB4 on THIS GD32 (the bench is
   the oracle; an RM0008/GD32-UM cross-check can follow). Ends restoring 011.
   Safe: only MAPR bits 26:24 are touched; no motion; JTAG/SWD unused on this
   bench (recovery = ROM bootloader over USART1). */
static void sweep_swj(void)
{
  /* GD32 UM Rev3.0 Table 7-3: the only legal SWJ_CFG encodings are
     000/001/010/100 ("Other: Forbidden" — 011 writes are ignored; that is
     what broke the STM32-style release). HOLD the E-stop through each window
     (a momentary tap can alias between the 500 ms samples). */
  static const uint32_t encs[4] = { 0x0UL, 0x1UL, 0x2UL, 0x4UL };
  uart1_send_string("[swj] SWJ_CFG sweep (UM Table 7-3): HOLD E-stop through each 3 s window\r\n");
  for (unsigned i = 0; i < 4; i++) {
    uint32_t e = encs[i];
    AFIO_PCF0 = (AFIO_PCF0 & ~AFIO_PCF0_SWJ_MASK) | (e << 24);
    uint32_t rb = (AFIO_PCF0 >> 24) & 0x7UL;
    gpio_configure(GPIO_PORT_B, BOARD_ESTOP_PIN, GPIO_MODE_INPUT_PU);
    bool last = gpio_read(GPIO_PORT_B, BOARD_ESTOP_PIN);
    bool changed = false;
    uart1_send_string("[swj] enc="); send_u32(e);
    uart1_send_string(" readback="); send_u32(rb);
    uart1_send_string(" ES="); send_bool(last);
    uart1_send_string(" -> window 3 s, HOLD E-stop NOW\r\n");
    for (int t = 0; t < 6; t++) {
      delay_ms(500);
      bool now = gpio_read(GPIO_PORT_B, BOARD_ESTOP_PIN);
      if (now != last) { changed = true; last = now; }
    }
    uart1_send_string("[swj] enc="); send_u32(e);
    uart1_send_string(changed
        ? "  ** ES CHANGED — this encoding frees PB4! **\r\n"
        : "  ES unchanged in window\r\n");
  }
  gpio_release_debug_pins();   /* restore the best documented release encoding */
  gpio_configure(GPIO_PORT_B, BOARD_ESTOP_PIN, GPIO_MODE_INPUT_PU);
  uart1_send_string("[swj] sweep done; release re-applied\r\n");
}

/* 'u' — pull test for the stuck inputs (ES/PB4, PR/PC0): read each pin with
   pull-up, then pull-down, input config. A free, undriven pin follows the
   config (PU=1, PD=0); a pin held high by an external driver OR by NJTRST
   ownership stays 1 in both. Discriminates "input circuit not reaching the
   pin" from "pin held high". Non-destructive (inputs only). 2026-12-07. */
static void pull_test(void)
{
  uart1_send_string("[pull] ES(PB4)/PR(PC0): pull-up vs pull-down\r\n");

  gpio_configure(GPIO_PORT_B, BOARD_ESTOP_PIN, GPIO_MODE_INPUT_PU);
  bool es_pu = gpio_read(GPIO_PORT_B, BOARD_ESTOP_PIN);
  gpio_configure(GPIO_PORT_B, BOARD_ESTOP_PIN, GPIO_MODE_INPUT_PD);
  bool es_pd = gpio_read(GPIO_PORT_B, BOARD_ESTOP_PIN);
  uart1_send_string("[pull] ES(PB4): PU="); send_bool(es_pu);
  uart1_send_string(" PD="); send_bool(es_pd);
  uart1_send_string(es_pu && !es_pd ? "  -> pin FREE + undriven (input circuit not reaching PB4)\r\n"
                   : (es_pu && es_pd) ? "  -> pin HELD HIGH (external driver, or NJTRST ownership)\r\n"
                                      : "  -> unexpected\r\n");

  gpio_configure(GPIO_PORT_C, BOARD_PROBE_PIN, GPIO_MODE_INPUT_PU);
  bool pr_pu = gpio_read(GPIO_PORT_C, BOARD_PROBE_PIN);
  gpio_configure(GPIO_PORT_C, BOARD_PROBE_PIN, GPIO_MODE_INPUT_PD);
  bool pr_pd = gpio_read(GPIO_PORT_C, BOARD_PROBE_PIN);
  uart1_send_string("[pull] PR(PC0): PU="); send_bool(pr_pu);
  uart1_send_string(" PD="); send_bool(pr_pd);
  uart1_send_string(pr_pu && !pr_pd ? "  -> pin FREE + undriven (probe circuit not reaching PC0)\r\n"
                    : (pr_pu && pr_pd) ? "  -> pin HELD HIGH (external driver)\r\n"
                                       : "  -> unexpected\r\n");

  /* restore the normal pull-up configs */
  gpio_configure(GPIO_PORT_B, BOARD_ESTOP_PIN, GPIO_MODE_INPUT_PU);
  gpio_configure(GPIO_PORT_C, BOARD_PROBE_PIN, GPIO_MODE_INPUT_PU);
}

/* 'x' — aux-enable experiment: spec 04 flags PB9 ("aux output — 2nd CS?
   power?") and PB1 ("aux output candidate (buzzer/relay?)") as low-confidence
   vendor-driven outputs. If the E-stop/probe input stage has an enable the
   stock fw asserts (and we don't), ES/PR come alive at the right combination.
   Drives both pins through all 4 levels, reporting ES/PR after each. The
   vendor fw configures PB9/PB1 as outputs (FUN_0801473C / FUN_08015544), so
   this is vendor-consistent; no motion risk (neither is a step line we pulse;
   PB1 is the provisional X-dir candidate — held steady, no pulses). */
static void enable_test(void)
{
  uart1_send_string("[en] PB9/PB1 enable sweep — watch ES/PR (press E-stop any time)\r\n");
  gpio_configure(GPIO_PORT_B, 9, GPIO_MODE_OUTPUT_PP);   /* spec 04: PB9 aux/"power?" */
  gpio_configure(GPIO_PORT_B, 1, GPIO_MODE_OUTPUT_PP);   /* spec 04: PB1 aux candidate */
  for (unsigned combo = 0; combo < 4; combo++) {
    bool pb1 = (combo & 0x1UL) != 0;
    bool pb9 = (combo & 0x2UL) != 0;
    gpio_write(GPIO_PORT_B, 1, pb1);
    gpio_write(GPIO_PORT_B, 9, pb9);
    delay_ms(50);
    uart1_send_string("[en] PB1="); send_bool(pb1);
    uart1_send_string(" PB9="); send_bool(pb9);
    uart1_send_string("  ES="); send_bool(gpio_read(GPIO_PORT_B, BOARD_ESTOP_PIN));
    uart1_send_string(" PR="); send_bool(gpio_read(GPIO_PORT_C, BOARD_PROBE_PIN));
    uart1_send_string("\r\n");
    delay_ms(400);
  }
  gpio_write(GPIO_PORT_B, 1, false);
  gpio_write(GPIO_PORT_B, 9, false);
  uart1_send_string("[en] sweep done; PB1/PB9 left low\r\n");
}

/* 'p' — probe/E-stop pin hunt: configure candidate pins as pull-up inputs and
   report their levels. Run once at rest, then again while holding the probe
   (and/or E-stop) actuated; a pin whose level flips is the signal. Candidates:
   PC0 (documented probe pin — baseline), PC1..PC3, PA0, PA1, PB0, PB3 (spec 04
   unresolved/aux pins). board_init_io() restores the profile config afterwards.
   Inputs only — safe whatever these pins connect to (no driving). */
static void pin_hunt(void)
{
  static const struct { char port; uint32_t pin; const char *name; } cands[] = {
    { 'C', 0, "PC0" }, { 'C', 1, "PC1" }, { 'C', 2, "PC2" }, { 'C', 3, "PC3" },
    { 'A', 0, "PA0" }, { 'A', 1, "PA1" }, { 'B', 0, "PB0" }, { 'B', 3, "PB3" },
  };
  uart1_send_string("[hunt] candidate pin levels (PU inputs) — actuate, then run again\r\n");
  for (unsigned i = 0; i < sizeof(cands) / sizeof(cands[0]); i++) {
    gpio_configure((gpio_port_t)cands[i].port, cands[i].pin, GPIO_MODE_INPUT_PU);
    uart1_send_string("[hunt] "); uart1_send_string(cands[i].name);
    uart1_send_string("="); send_bool(gpio_read((gpio_port_t)cands[i].port, cands[i].pin));
    uart1_send_string("\r\n");
  }
  board_init_io();   /* restore profile config (outputs idle-low, etc.) */
  uart1_send_string("[hunt] done; board_init config restored\r\n");
}

/* 'e' — E-stop pin test. Owner traced the E-stop opto to PB1 (2026-12-07), but
   spec 04 §3 says PB4 (binary + live-observed stock-fw spam). Reads BOTH (plus
   PB3/PB9, adjacent JTAG/aux candidates) as pull-up inputs and samples every
   500 ms for ~6 s — ACTUATE the E-stop during the window; whichever pin's bit
   flips is the real E-stop on this board. Note: PB1 is driven as an OUTPUT by
   board_init (X-dir candidate); this test reconfigures it as an INPUT for the
   measurement (no contention with the opto), then board_init_io() restores it.
   Inputs only — safe. */
static void estop_test(void)
{
  static const struct { char port; uint32_t pin; const char *name; } cands[] = {
    { 'B', 4, "PB4" },   /* spec 04 §3: E-stop (binary + live-observed)   */
    { 'B', 1, "PB1" },   /* owner trace 2026-12-07: E-stop opto           */
    { 'B', 3, "PB3" },   /* JTDO / aux (spec 04, low confidence)          */
    { 'B', 9, "PB9" },   /* aux output candidate (spec 04, low confidence)*/
  };
  uart1_send_string("[estop] PB4(spec)/PB1(owner)/PB3/PB9 as inputs — ACTUATE E-STOP now (6 s window)\r\n");
  for (unsigned i = 0; i < sizeof(cands) / sizeof(cands[0]); i++) {
    gpio_configure((gpio_port_t)cands[i].port, cands[i].pin, GPIO_MODE_INPUT_PU);
  }
  for (int t = 0; t < 12; t++) {           /* 12 × 500 ms = 6 s window */
    uart1_send_string("[estop] ");
    for (unsigned i = 0; i < sizeof(cands) / sizeof(cands[0]); i++) {
      uart1_send_string(cands[i].name);
      uart1_send_string("=");
      send_bool(gpio_read((gpio_port_t)cands[i].port, cands[i].pin));
      uart1_send_string(" ");
    }
    uart1_send_string("\r\n");
    delay_ms(500);
  }
  board_init_io();   /* restore profile config (PB1 -> X-dir output, etc.) */
  uart1_send_string("[estop] done; board_init config restored\r\n");
}

/* ---- Limit-switch read spike (owner bench 2026-12-13, finding #2) --------
   The Y limit never triggered during $H and the platform crashed. Before
   touching any homing logic, prove the READ path end-to-end on the real
   board, stage by stage:
     S1 idr    = GPIOB_IDR bit (register truth, read directly)
     S2 raw    = gpio_read() (the driver path the firmware uses)
     S3 shift  = (GPIOB_IDR >> LIMIT_SHIFT) bit — the EXACT LIMIT_PIN
                 expression limits.c:80 computes (uint8 shift-compat, A18)
     S4 grbl   = the axis-bit result limits_get_state() would return
                 (with $5=1 there is NO invert — limits.c:84 is skipped —
                 so the raw level IS the triggered state; mapping via
                 get_limit_pin_mask = 1<<X/Y/Z_LIMIT_BIT, settings.c:335)
   All four are logged together on every edge: a disagreement names the
   broken stage (raw!=idr => gpio port-decode bug; shift!=raw => LIMIT_SHIFT/
   mapping bug; wrong axis letter => axis-attribution bug). If all axes
   transition cleanly when actuated, the pin/read path is PROVEN and finding
   #2 reduces to homing direction / switch placement (needs the vendor's real
   $23). Owner actuates each switch by hand. PSU MUST BE ON — the limit opto
   stage is rail-powered (BENCH_DEBUGGING §3: "normal 0 -> triggered 1").
   Expected per actuation: raw 0->1 TRIGGERED, release -> 0. Read-only:
   inputs only, no motion, no step pulses. */
static const struct { char letter; char port; uint32_t pin; uint32_t bit; } k_lim[3] = {
  { 'X', BOARD_LIMIT_X_PORT, BOARD_LIMIT_X_PIN, X_LIMIT_BIT },
  { 'Y', BOARD_LIMIT_Y_PORT, BOARD_LIMIT_Y_PIN, Y_LIMIT_BIT },
  { 'Z', BOARD_LIMIT_Z_PORT, BOARD_LIMIT_Z_PIN, Z_LIMIT_BIT },
};
static bool    g_lim_seen[3];   /* at least one observed transition per axis */
static uint8_t g_lim_prev[3];   /* last raw level per axis (edge detection) */

/* One axis, full chain. event=true tags it as an edge event. `bit` is the
   axis's X/Y/Z_LIMIT_BIT (the position get_limit_pin_mask indexes into the
   shifted view); `axis_idx` is the grbl axis index (the bit limits_get_state
   SETS in its output). On this board they coincide (0/1/2) but are kept
   separate so the spike tests the real mapping, not an assumption. */
static void lim_axis_dump(char letter, char port, uint32_t pin,
                          uint32_t bit, uint8_t axis_idx, bool event)
{
  bool     raw   = gpio_read(P(port), pin);              /* S2 driver path */
  uint32_t idr   = (GPIOB_IDR >> pin) & 1UL;             /* S1 register    */
  /* S3: the exact bit limits.c:80+88 tests — (IDR >> LIMIT_SHIFT) indexed by
     the axis's LIMIT_BIT == IDR bit (LIMIT_SHIFT + bit). */
  uint32_t shift = (GPIOB_IDR >> (LIMIT_SHIFT + bit)) & 1UL;
  bool agree = (raw == (idr != 0)) && (raw == (shift != 0));
  uart1_send_string("[lim] ");
  uart1_send_string(event ? "EVENT " : "state ");
  uart1_send_byte(letter);                               /* 1-char axis id  */
  uart1_send_string(": raw="); send_bool(raw);
  uart1_send_string(" idr="); send_u32(idr);
  uart1_send_string(" shift="); send_u32(shift);
  uart1_send_string(" -> grbl bit"); send_u32(axis_idx);
  uart1_send_string("="); send_bool(raw);  /* $5=1: no invert (limits.c:84) */
  uart1_send_string(agree ? " [" : " [**STAGE MISMATCH**] [");
  uart1_send_string(raw ? "TRIGGERED]" : "released]");
  uart1_send_string("\r\n");
}

/* Boot diagnostics: the config the chain depends on, then the initial state. */
static void lim_boot_diag(void)
{
  uart1_send_string("[limdiag] === LIMIT READ SPIKE (finding #2) ===\r\n");
  uart1_send_string("[limdiag] PSU MUST BE ON (rail-powered opto stage).\r\n");
  uart1_send_string("[limdiag] Actuate each switch by hand (X,Y,Z): expect\r\n");
  uart1_send_string("[limdiag]   EVENT raw 0->1 TRIGGERED, release -> 0.\r\n");
  uint32_t enr = RCC_APB2ENR;
  uart1_send_string("[limdiag] RCC_APB2ENR="); send_hex32(enr);
  uart1_send_string(" IOPBEN(bit3)="); send_bool((enr >> 3) & 1UL);
  uart1_send_string(((enr >> 3) & 1UL) ? " OK\r\n"
                                       : " **FAIL: GPIOB clock off**\r\n");
  uint32_t pb6 = (GPIOB_CRL >> 24) & 0xFUL;  /* PB6 -> CRL bits [27:24] */
  uint32_t pb7 = (GPIOB_CRL >> 28) & 0xFUL;  /* PB7 -> CRL bits [31:28] */
  uint32_t pb8 = GPIOB_CRH & 0xFUL;          /* PB8 -> CRH bits [3:0]   */
  uart1_send_string("[limdiag] config PB6="); send_u32(pb6);
  uart1_send_string(" PB7="); send_u32(pb7);
  uart1_send_string(" PB8="); send_u32(pb8);
  uart1_send_string(" (expect 0x8 pull-up input each) ");
  uart1_send_string((pb6 == 8 && pb7 == 8 && pb8 == 8) ? "OK\r\n"
                                                       : "**CHECK**\r\n");
  uart1_send_string("[limdiag] LIMIT_SHIFT="); send_u32(LIMIT_SHIFT);
  uart1_send_string(" (GPIOB_IDR>>6: bit0=PB6/X bit1=PB7/Y bit2=PB8/Z)\r\n");
  for (unsigned i = 0; i < 3; i++) {
    lim_axis_dump(k_lim[i].letter, k_lim[i].port, k_lim[i].pin,
                  k_lim[i].bit, (uint8_t)i, false);
    g_lim_prev[i] = gpio_read(P(k_lim[i].port), k_lim[i].pin);
  }
  uart1_send_string("[limdiag] initial state above; edges log live; 'l'=full dump\r\n");
}

/* Edge detection — called from the 50 ms slice loop. */
static void lim_edge_check(void)
{
  for (unsigned i = 0; i < 3; i++) {
    uint8_t now = gpio_read(P(k_lim[i].port), k_lim[i].pin);
    if (now != g_lim_prev[i]) {
      g_lim_seen[i] = true;
      lim_axis_dump(k_lim[i].letter, k_lim[i].port, k_lim[i].pin,
                    k_lim[i].bit, (uint8_t)i, true);
      g_lim_prev[i] = now;
    }
  }
}

/* 'l' — on-demand full dump + per-axis verdict. */
static void lim_full_dump(void)
{
  uart1_send_string("[lim] full chain — mask = what limits_get_state() returns\r\n");
  for (unsigned i = 0; i < 3; i++) {
    lim_axis_dump(k_lim[i].letter, k_lim[i].port, k_lim[i].pin,
                  k_lim[i].bit, (uint8_t)i, false);
  }
  uint32_t mask = (GPIOB_IDR >> LIMIT_SHIFT) & LIMIT_MASK;  /* $5=1: verbatim */
  uart1_send_string("[lim] mask bits X="); send_bool(mask & 1UL);
  uart1_send_string(" Y="); send_bool((mask >> 1) & 1UL);
  uart1_send_string(" Z="); send_bool((mask >> 2) & 1UL);
  uart1_send_string(" (1=triggered)\r\n");
  uart1_send_string("[lim] actuated at least once: X="); send_bool(g_lim_seen[0]);
  uart1_send_string(" Y="); send_bool(g_lim_seen[1]);
  uart1_send_string(" Z="); send_bool(g_lim_seen[2]);
  uart1_send_string("\r\n");
  uart1_send_string("[lim] NOTE: assumes $5=1 (board seed). If $$ shows $5=0,\r\n");
  uart1_send_string("[lim]   grbl inverts (limits.c:84) and triggered reads 0.\r\n");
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
    } else if (c == 'j') {
      sweep_swj();
    } else if (c == 'p') {
      pin_hunt();
    } else if (c == 'e') {
      estop_test();
    } else if (c == 'u') {
      pull_test();
    } else if (c == 'x') {
      enable_test();
    } else if (c == 'l') {
      lim_full_dump();
    } else if (c == 'r') {
      /* Software reset (NVIC AIRCR SYSRESETREQ): reruns the FULL boot chain
         (vendor bootloader -> app) WITHOUT touching USB power, so `mon`
         captures the boot output live. Bench dev aid: this board has no
         reset button, and a power-cycle re-enumerates the CH340 (~1 s) long
         after the boot-time diagnostics have printed. Use: `mon 60 r`. */
      uart1_send_string("[cmd] software reset — boot chain rerunning\r\n");
      delay_ms(5);
      AIRCR = AIRCR_VECTKEY | AIRCR_SYSRESETREQ;
      for (;;) { /* not reached — the reset takes effect within cycles */ }
    } else if (c == 'h') {
      uart1_send_string("[help] 'a' air | 's' self-test | 'j' SWJ | 'e' estop-pin | 'u' pull | 'x' enable | 'p' hunt | 'l' LIMIT SPIKE | 'r' reset | 500 ms pin report\r\n");
    }
  }
}

int main(void)
{
  uart1_init(115200);
  board_init_io();

  uart1_send_string("\r\n=== open-genmitsu IO test (M1) ===\r\n");
  uart1_send_string("GD32F103 @ 72 MHz | raw pin levels | 'h'=help 'a'=air 's'=selftest 'j'=swj 'e'=estop 'u'=pull 'x'=enable 'p'=hunt 'l'=LIMIT SPIKE 'r'=reset\r\n");
  report_boot_diagnostics();
  selftest_bop_bc();
  lim_boot_diag();

  for (;;) {
    for (uint32_t slice = 0; slice < 10; slice++) {
      delay_ms(50);
      poll_rx();
      lim_edge_check();          /* limit-spike edges log within ~50 ms */
    }
    report_pins();
  }
  return 0; /* not reached */
}