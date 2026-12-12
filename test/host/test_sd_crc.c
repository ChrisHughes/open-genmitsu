/*
  test_sd_crc.c — host unit test for sd_gd32.c's pure CRC helpers.

  sd_gd32.c's only external dependency is the spi2_* API (the CRC helpers are
  pure arithmetic). We stub those here so sd_gd32.c links on the host — the same
  pattern test_eeprom_gd32 uses to stub flash_gd32 — then exercise sd_crc7 /
  sd_cmd_crc against the SD Physical Layer Spec's fixed command-CRC vectors.

  This is the regression guard for the CRC-7 feedback-bit bug found on the bench
  2026-12-10: the feedback read `crc >> 7` instead of `crc >> 6`, but the register
  is masked to 7 bits, so bit 7 is always 0 and the CRC's own MSB feedback was
  silently dropped (CMD0 computed 0x01 instead of 0x95). It slipped through only
  because no host test existed despite sd_gd32.h's "host-unit-tested" claim.
*/
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>
#include "spi_gd32.h"   /* spi2_* prototypes — stubbed below */
#include "sd_gd32.h"    /* sd_crc7 / sd_cmd_crc under test   */

/* ---- stubs: sd_gd32.c's SPI2 deps (never reached by the CRC paths) ---- */
void spi2_init(uint32_t psc)             { (void)psc; }
void spi2_set_psc(uint32_t psc)          { (void)psc; }
void spi2_cs(bool assert)                { (void)assert; }
uint8_t spi2_xfer(uint8_t tx)            { (void)tx; return 0xFFu; }
void spi2_write(const uint8_t *tx, size_t n)         { (void)tx; (void)n; }
void spi2_read(uint8_t *rx, size_t n)                { (void)rx; (void)n; }
void spi2_write_read(const uint8_t *tx, uint8_t *rx, size_t n) { (void)tx; (void)rx; (void)n; }

/* ---- tiny check harness ---- */
static int g_checks = 0, g_fail = 0;
static void check_u32(const char *what, uint32_t exp, uint32_t act)
{
  g_checks++;
  if (exp == act) {
    printf("  ok:   %s = 0x%08X\n", what, (unsigned)act);
  } else {
    printf("  FAIL: %s = 0x%08X (want 0x%08X)\n", what, (unsigned)act, (unsigned)exp);
    g_fail++;
  }
}

int main(void)
{
  printf("== sd_gd32 CRC helpers (host) ==\n");

  /* SD-spec fixed command-CRC bytes (CRC7<<1 | stop-bit): CMD0/arg0 -> 0x95,
     CMD8/0x1AA -> 0x87 (sd_gd32.h + SD Physical Layer Simplified Spec). These
     two are the regression guard: the >>7 bug gave 0x01 / 0xF5. */
  check_u32("sd_cmd_crc(CMD0, 0)",     0x95u, sd_cmd_crc(0, 0));
  check_u32("sd_cmd_crc(CMD8, 0x1AA)", 0x87u, sd_cmd_crc(8, 0x1AA));

  /* Invariant: CRC-7 with init 0 over an all-zero frame stays 0x00. */
  {
    uint8_t zero[5] = { 0, 0, 0, 0, 0 };
    check_u32("sd_crc7(5 x 0x00)", 0x00u, sd_crc7(zero, 5));
  }

  printf("-- %d/%d checks passed --\n", g_checks - g_fail, g_checks);
  return g_fail ? 1 : 0;
}