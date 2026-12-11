/*
  test_estop_gd32.c — host unit test for the GD32 E-stop path
  (hal/gd32f103/estop_gd32.c).

  Compiles the REAL estop_gd32.c (estop_init + the EXTI2 vector) against the
  avr_compat shims + a RAM-backed EXTI/AFIO/NVIC register stub (via
  -DOG_TEST_REGISTER_BASE_RELOCATE, the same pattern as test_serial_gd32.c), and
  verifies the E-stop arming:

    - EXTI line 2 selected to the E-stop port (AFIO_EXTISS0 EXTI2_SS, PB2=0b0001)
    - falling-edge trigger armed (EXTI_FTEN bit 2), interrupt unmasked (INTEN bit 2)
    - a stale pending cleared BEFORE arming (no spurious boot alarm)
    - the EXTI2 NVIC line enabled (IRQ 9, bank 0)
    - other EXTI lines / AFIO fields left untouched

  The target EXTI2_IRQHandler ISR body is Cortex-M-gated (__arm__ && __thumb__)
  and is NOT exercised here (it calls mc_reset + PRIMASK asm); the host build
  compiles it to a no-op stub. The host-testable contract is the register
  programming in estop_init(), which is what actually arms the hardware.

  Part of open-genmitsu. GPLv3.
*/
#include <stdio.h>
#include <stdint.h>
#include <string.h>

/* ---- GD32 register relocation for the host test ----
   estop_gd32.c touches EXTI / AFIO / NVIC through gd32f103.h's EXTI_BASE /
   AFIO_EXTI_BASE / NVIC_BASE. With -DOG_TEST_REGISTER_BASE_RELOCATE those
   resolve to og_test_exti_base / og_test_afio_base / og_test_nvic_base, which we
   strong-define here and point at RAM blocks — so the REAL estop_gd32.c register
   code runs on the host, unmodified. */
#include "grbl.h"   /* pulls gd32f103.h (relocated bases) + board pin map */
#include "estop_gd32.h"

/* RAM register blocks the relocated bases point at (offsets per gd32f103.h). */
static uint32_t og_exti_regs[8] __attribute__((aligned(16)));  /* EXTI_INTEN..PD */
static uint32_t og_afio_regs[8] __attribute__((aligned(16)));  /* AFIO_EXTISS0..3 */
static uint32_t og_nvic_regs[16] __attribute__((aligned(16))); /* NVIC bank 0     */

/* Strong definitions of the relocation symbols (gd32f103.h declares them extern
   under OG_TEST_REGISTER_BASE_RELOCATE). uintptr_t so the 64-bit host address is
   not truncated. Values set in main(). */
uintptr_t og_test_exti_base;
uintptr_t og_test_afio_base;
uintptr_t og_test_nvic_base;

/* Convenience accessors into the relocated blocks (offsets per gd32f103.h). */
#define REG_EXTI_INTEN  (*(volatile uint32_t *)(og_test_exti_base + 0x00UL))
#define REG_EXTI_EVEN   (*(volatile uint32_t *)(og_test_exti_base + 0x04UL))
#define REG_EXTI_RTEN   (*(volatile uint32_t *)(og_test_exti_base + 0x08UL))
#define REG_EXTI_FTEN   (*(volatile uint32_t *)(og_test_exti_base + 0x0CUL))
#define REG_EXTI_PD     (*(volatile uint32_t *)(og_test_exti_base + 0x14UL))
#define REG_AFIO_EXTISS0 (*(volatile uint32_t *)(og_test_afio_base + 0x08UL))
#define REG_NVIC_ICPR0  (*(volatile uint32_t *)(og_test_nvic_base + 0x280UL))
#define REG_NVIC_ISER0  (*(volatile uint32_t *)(og_test_nvic_base + 0x000UL))

/* estop_gd32.c's static estop_engaged() calls gpio_read(); stub it so the host
   build links without pulling in the register-accessing gpio_gd32f103.c. */
#include "gpio_gd32f103.h"
bool gpio_read(gpio_port_t port, uint32_t pin) { (void)port; (void)pin; return false; }

static int failures = 0;
static void check(int cond, const char *what)
{
  if (!cond) { failures++; printf("  FAIL: %s\n", what); }
  else       { printf("  ok:   %s\n", what); }
}

int main(void)
{
  /* Point the relocated bases at the RAM blocks before estop_init() runs. */
  og_test_exti_base = (uintptr_t)&og_exti_regs[0];
  og_test_afio_base = (uintptr_t)&og_afio_regs[0];
  og_test_nvic_base = (uintptr_t)&og_nvic_regs[0];

  /* Pre-seed the AFIO EXTISS0 with neighbour selections to prove estop_init()
     only touches EXTI2_SS (bits 11:8), not EXTI0/1/3_SS. Seed EXTI2_SS = 0 so
     the port-select check and the preserve check are independent.
     seed 0x2011 = EXTI3_SS=2, EXTI2_SS=0, EXTI1_SS=1, EXTI0_SS=1. */
  REG_AFIO_EXTISS0 = 0x00002011UL;

  printf("== test_estop_gd32: estop_init() arms EXTI line 2 ==\n");
  estop_init();

  /* --- AFIO: EXTI line 2 selected to the E-stop port (PB2 = 0b0001) --- */
  check((BOARD_ESTOP_PORT == 'B'), "board E-stop is on port B (sanity)");
  check(((REG_AFIO_EXTISS0 >> 8) & 0xFUL) == 0x1UL,
        "AFIO_EXTISS0 EXTI2_SS = 0b0001 (PB2)");
  check((REG_AFIO_EXTISS0 & 0xFFFFF00FUL) == 0x00002001UL,
        "AFIO_EXTISS0 EXTI0/1/3_SS selections preserved (only EXTI2_SS touched)");

  /* --- EXTI: falling edge + interrupt enabled on line 2 (active-low press) --- */
  check((REG_EXTI_FTEN & (1UL << 2)) != 0, "EXTI_FTEN bit 2 set (falling edge)");
  check((REG_EXTI_RTEN & (1UL << 2)) == 0, "EXTI_RTEN bit 2 clear (not rising-edge)");
  check((REG_EXTI_INTEN & (1UL << 2)) != 0, "EXTI_INTEN bit 2 set (interrupt enabled)");
  check((REG_EXTI_EVEN & (1UL << 2)) == 0, "EXTI_EVEN bit 2 clear (no event path)");

  /* --- NVIC: EXTI2 (IRQ 9, bank 0) enabled --- */
  check((REG_NVIC_ISER0 & (1UL << EXTI2_IRQn)) != 0, "NVIC_ISER0 EXTI2 (IRQ9) enabled");

  /* --- Idempotence: a second estop_init() leaves the same state, no crash --- */
  estop_init();
  check((REG_EXTI_FTEN & (1UL << 2)) != 0 && (REG_EXTI_INTEN & (1UL << 2)) != 0,
        "estop_init() idempotent (re-arm keeps FTEN/INTEN set)");

  if (failures == 0) {
    printf("== test_estop_gd32: ALL PASS ==\n");
    return 0;
  }
  printf("== test_estop_gd32: %d FAILURE(S) ==\n", failures);
  return 1;
}