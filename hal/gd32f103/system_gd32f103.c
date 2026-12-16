/*
 * system_gd32f103.c — GD32F103 clock/system init for open-genmitsu.
 *
 * Brings the chip to 72 MHz (HSE 8 MHz × PLL9), sets flash wait states, points
 * VTOR at the app-slot vector table, and starts a 1 ms polling SysTick used by
 * delay_ms(). Called from Reset_Handler before main().
 *
 * A10 (ledger): GD32F103 ≈ STM32F103 for RCC/FLASH. Flash latency 2 WS @72 MHz
 * uses the RM0008 binary encoding (LATENCY[2:0]=0b010), NOT ST's bit-mask
 * FLASH_ACR_LATENCY_x CMSIS macros. Confirm vs the GD32 UM on the bench.
 *
 * Part of open-genmitsu. GPLv3.
 */
#include "gd32f103.h"

uint32_t SystemCoreClock = 8000000UL;   /* HSI default; SystemInit sets 72 MHz */

/* Rough busy-loop timeout for clock-ready waits (~100 ms+ at 8-72 MHz). */
#define CLK_TIMEOUT 200000UL

void SystemInit(void)
{
  /* Point the vector table at this image (app slot @ 0x08006800). */
  SCB_VTOR = APP_VECTOR_BASE;

  uint32_t t;
  int hse_ok = 0, pll_ok = 0, sw_ok = 0;

  /* Try HSE. (SYSCLK is still HSI 8 MHz until we switch.) */
  RCC_CR |= RCC_CR_HSEON;
  for (t = 0; t < CLK_TIMEOUT; t++) {
    if (RCC_CR & RCC_CR_HSERDY) { hse_ok = 1; break; }
  }

  if (hse_ok) {
    /* Flash latency 2 WS for 72 MHz — set BEFORE raising the clock. */
    FLASH_ACR = (FLASH_ACR & ~FLASH_ACR_LATENCY_MASK) | FLASH_ACR_LATENCY_2WS;
    /* PLL = HSE × 9 = 72 MHz. APB1 = HCLK/2 = 36 MHz. APB2 = HCLK = 72 MHz. */
    RCC_CFGR = RCC_CFGR_PLLSRC_HSE | RCC_CFGR_PLLMULL9
             | RCC_CFGR_PPRE1_DIV2 | RCC_CFGR_PPRE2_DIV1;
    RCC_CR |= RCC_CR_PLLON;
    for (t = 0; t < CLK_TIMEOUT; t++) {
      if (RCC_CR & RCC_CR_PLLRDY) { pll_ok = 1; break; }
    }
    if (pll_ok) {
      /* Switch SYSCLK to PLL; wait until active (SWS = PLL). */
      RCC_CFGR |= RCC_CFGR_SW_PLL;
      for (t = 0; t < CLK_TIMEOUT; t++) {
        if ((RCC_CFGR & 0xCUL) == RCC_CFGR_SWS_PLL) { sw_ok = 1; break; }
      }
    }
  }

  if (sw_ok) {
    SystemCoreClock = 72000000UL;
  } else {
    /* Fallback: HSI 8 MHz, no PLL. USART1 BRR is computed from SystemCoreClock,
       so the link runs at the wrong baud (~8.5% error at 115200) => garbled but
       PRESENT output. That is the diagnostic signal that HSE/PLL did not come up
       (e.g. crystal ≠ 8 MHz or absent) — never a silent hang. */
    SystemCoreClock = 8000000UL;
    RCC_CFGR &= ~0x3UL;                 /* SW = HSI (clear bits[1:0]) */
  }

  /* SysTick: 1 ms, processor-clock source, polling via COUNTFLAG (no IRQ). */
  SysTick_LOAD = (SystemCoreClock / 1000UL) - 1UL;
  SysTick_VAL  = 0;
  SysTick_CTRL = SYSTICK_CTRL_CLKSOURCE | SYSTICK_CTRL_ENABLE;
}

/* Busy-wait delay primitive (SysTick COUNTFLAG polling). Named og_systick_*
   because grbl's nuts_bolts.c owns the delay_ms/delay_us/delay_sec API (its
   delay_ms -> _delay_ms shim -> THIS primitive; no recursion). */
void og_systick_delay_ms(uint32_t ms)
{
  while (ms--) {
    while ((SysTick_CTRL & SYSTICK_CTRL_COUNTFLAG) == 0) { }
    /* Reading SysTick_CTRL above clears COUNTFLAG on the way out. */
  }
}

/* Weak: the firmware link also pulls grbl's strong nuts_bolts delay_ms (same
   timing: it loops _delay_ms(1) -> og_systick_delay_ms), which then wins and
   this wrapper is dropped; the banner/iotest images have no nuts_bolts.o, so
   they keep using it. Signature matches grbl's nuts_bolts.h uint16_t EXACTLY —
   a uint32_t here is an ODR mismatch that LTO flags (-Wlto-type-mismatch,
   "code may be misoptimized"). Every caller passes a small value (<=1000 ms;
   stepper_idle_lock_time is a uint8), so uint16_t is lossless. */
__attribute__((weak)) void delay_ms(uint16_t ms)
{
  og_systick_delay_ms(ms);
}