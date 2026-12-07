/*
  test_gpio_pure.c — host unit tests for the pure GPIO helpers (no registers).

  Verifies the CRL/CRH nibble encodings and the pin-field update used by
  gpio_configure() — the correctness-critical part of the M1 IO layer that can
  be validated without hardware (air_assist test pattern).

  Part of open-genmitsu. GPLv3.
*/
#include <stdio.h>
#include <stdint.h>

#include "gpio_gd32f103.h"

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

static void test_mode_nibbles(void)
{
  printf("test_mode_nibbles\n");
  /* CRL/CRH nibble = CNF<<2 | MODE (STM32F103/GD32F103-identical). */
  CHECK(gpio_mode_nibble(GPIO_MODE_INPUT)     == 0x4, "INPUT floating = 0x4 (MODE=00,CNF=01)");
  CHECK(gpio_mode_nibble(GPIO_MODE_INPUT_PU)  == 0x8, "INPUT_PU = 0x8 (MODE=00,CNF=10)");
  CHECK(gpio_mode_nibble(GPIO_MODE_INPUT_PD)  == 0x8, "INPUT_PD = 0x8 (same nibble; ODR selects pull)");
  CHECK(gpio_mode_nibble(GPIO_MODE_OUTPUT_PP) == 0x3, "OUTPUT_PP = 0x3 (MODE=11,CNF=00)");
  CHECK(gpio_mode_nibble(GPIO_MODE_OUTPUT_OD) == 0x7, "OUTPUT_OD = 0x7 (MODE=11,CNF=01)");
  CHECK(gpio_mode_nibble(GPIO_MODE_AF_PP)     == 0xB, "AF_PP = 0xB (MODE=11,CNF=10)");
  CHECK(gpio_mode_nibble(GPIO_MODE_AF_OD)     == 0xF, "AF_OD = 0xF (MODE=11,CNF=11)");
}

static void test_crl_crh_apply(void)
{
  printf("test_crl_crh_apply\n");
  /* Pin 0 -> CRL bits [3:0]. */
  CHECK(gpio_crl_crh_apply(0x00000000UL, 0, 0xB) == 0x0000000BUL, "pin0 nibble at [3:0]");
  /* Pin 7 -> CRL bits [31:28]; other nibbles preserved. */
  CHECK(gpio_crl_crh_apply(0x00000000UL, 7, 0x3) == 0x30000000UL, "pin7 nibble at [31:28]");
  CHECK(gpio_crl_crh_apply(0xFFFFFFFFUL, 7, 0x3) == 0x3FFFFFFFUL, "pin7 replace preserves others");
  /* Pin 3 -> CRL bits [15:12]. */
  CHECK(gpio_crl_crh_apply(0x00000000UL, 3, 0x8) == 0x00008000UL, "pin3 nibble at [15:12]");
  /* Pin 8/15 -> CRH (function uses pin&7; caller picks CRL vs CRH). */
  CHECK(gpio_crl_crh_apply(0x00000000UL, 8, 0xB)  == 0x0000000BUL, "pin8 -> CRH bits [3:0]");
  CHECK(gpio_crl_crh_apply(0x00000000UL, 15, 0x8) == 0x80000000UL, "pin15 -> CRH bits [31:28]");
  /* Replace-only semantics: an existing nibble is overwritten, never OR'd. */
  CHECK(gpio_crl_crh_apply(0x000000FFUL, 0, 0x3) == 0x000000F3UL, "replace not OR");
}

int main(void)
{
  printf("== gpio pure-helper unit tests (host) ==\n");
  test_mode_nibbles();
  test_crl_crh_apply();
  printf("-- %d/%d checks passed --\n", g_checks - g_failed, g_checks);
  return g_failed ? 1 : 0;
}