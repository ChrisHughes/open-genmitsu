/*
 * gd32f103.h — GD32F103 (STM32F103-compatible) register definitions for the
 * open-genmitsu lean port layer. Register/bit values are sourced from the ST
 * CMSIS STM32F1xx device header (public chip doc), NOT from memory — e.g.
 * RCC_CFGR_PPRE1_DIV2 = 0x400 and FLASH_ACR latency are bit-position encodings
 * that are easy to get wrong.
 *
 * A10 (ledger): GD32F103 is designed register-compatible with STM32F103 for the
 * peripherals used here (RCC, FLASH, GPIO, USART, SysTick). Verify against the
 * GD32F103 user manual if the bench test misbehaves.
 *
 * GPIO set/clear — GD32 layout (2026-12-07): GD32F103 exposes atomic set/clear as
 * BOP (offset 0x10: writing 1 to bit n SETS pin n) and BC (offset 0x14: writing
 * 1 to bit n CLEARS pin n) — NOT STM32's BRR/BSRR. The 0x10 semantics are
 * INVERTED vs STM32 (STM32's BRR clears; GD32's BOP sets), and STM32's BSRR upper
 * half (reset) has no GD32 counterpart. The earlier STM32-style GPIOA_BRR/GPIOA_BSRR
 * defs were removed (unused; misleading). Empirical confirmation: `make iotest`
 * self-test on the bench (ledger A10).
 *
 * Part of open-genmitsu. GPLv3.
 */
#ifndef GD32F103_H
#define GD32F103_H

#include <stdint.h>

/* ---- Core system control ---- */
#define SCS_BASE             0xE000E000UL
#define SysTick_BASE         (SCS_BASE + 0x0010UL)
#define SCB_BASE             (SCS_BASE + 0x0D00UL)
#define SCB_VTOR             (*(volatile uint32_t *)(SCB_BASE + 0x08UL))

#define SysTick_CTRL         (*(volatile uint32_t *)(SysTick_BASE + 0x00UL))
#define SysTick_LOAD         (*(volatile uint32_t *)(SysTick_BASE + 0x04UL))
#define SysTick_VAL          (*(volatile uint32_t *)(SysTick_BASE + 0x08UL))
#define SYSTICK_CTRL_ENABLE    (1UL << 0)
#define SYSTICK_CTRL_TICKINT   (1UL << 1)
#define SYSTICK_CTRL_CLKSOURCE (1UL << 2)
#define SYSTICK_CTRL_COUNTFLAG (1UL << 16)

/* Application interrupt/reset control (SCS) — software system reset. */
#define AIRCR              (*(volatile uint32_t *)(SCS_BASE + 0x0D0CUL))
#define AIRCR_VECTKEY      (0x05FAUL << 16)
#define AIRCR_SYSRESETREQ  (1UL << 2)

/* ---- RCC (clock control) ---- */
#define RCC_BASE             0x40021000UL
#define RCC_CR               (*(volatile uint32_t *)(RCC_BASE + 0x00UL))
#define RCC_CFGR             (*(volatile uint32_t *)(RCC_BASE + 0x04UL))
#define RCC_APB2ENR          (*(volatile uint32_t *)(RCC_BASE + 0x18UL))
#define RCC_APB1ENR          (*(volatile uint32_t *)(RCC_BASE + 0x1CUL))

#define RCC_CR_HSION         (1UL << 0)
#define RCC_CR_HSIRDY        (1UL << 1)
#define RCC_CR_HSEON         (1UL << 16)
#define RCC_CR_HSERDY        (1UL << 17)
#define RCC_CR_PLLON         (1UL << 24)
#define RCC_CR_PLLRDY        (1UL << 25)

#define RCC_CFGR_SW_PLL      (0x2UL)          /* SW[1:0]=10: PLL as system clock */
#define RCC_CFGR_SWS_PLL     (0x8UL)          /* SWS[3:2]=10: PLL used           */
#define RCC_CFGR_PPRE1_DIV2  (0x400UL)        /* APB1 = HCLK/2 = 36 MHz          */
#define RCC_CFGR_PPRE2_DIV1  (0x000UL)        /* APB2 = HCLK   = 72 MHz          */
#define RCC_CFGR_PLLSRC_HSE  (0x1UL << 16)    /* PLL source = HSE                */
#define RCC_CFGR_PLLMULL9    (0x7UL << 18)    /* PLL multiplier = 9              */

#define RCC_APB2ENR_AFIOEN   (1UL << 0)
#define RCC_APB2ENR_IOPAEN   (1UL << 2)
#define RCC_APB2ENR_IOPBEN   (1UL << 3)
#define RCC_APB2ENR_IOPCEN   (1UL << 4)
#define RCC_APB2ENR_USART1EN (1UL << 14)
#define RCC_APB2ENR_TIM1EN   (1UL << 11)   /* TIM1 advanced timer — spindle/laser PWM (A19) */

/* ---- AFIO (remap / JTAG-SWD pin ownership) ----
   GD32F10x UM Rev3.0 (owner-provided public chip doc; kept OUT of git per
   owner directive — .gitignore *.pdf): §7.4.3 Table 7-3, §7.5.9 AFIO_PCF0
   (offset 0x04 — GD32's name for STM32's AFIO_MAPR), §10.2.2, §7.3.1.

   PB3/PB4/PA13/PA14/PA15 are held by JTAG/SWD at reset (SWJ_CFG=000); PB4
   (this board's E-stop) defaults to "NJTRST in PU mode" (§7.3.1) — it reads 1
   forever until released. GD32 SWJ_CFG[2:0] encoding (Table 7-3) DIFFERS from
   STM32F103 — and "Other" values are FORBIDDEN (writes ignored; that is why
   STM32's 011 never took on this chip):
     000 JTAG-DP+SW-DP enabled (reset): all 5 debug pins held
     001 JTAG-DP+SW-DP enabled, without NJTRST: PB4 released (NJTRST tied to 1)
     010 JTAG-DP disabled, SW-DP enabled: PA15/PB3/PB4 released
     100 JTAG-DP+SW-DP disabled: all 5 released
   This board needs PA15 (stepper enable) + PB3 (probe) released (both are
   JTAG pins at reset); E-stop is PB2 (a plain GPIO). -> prefer 010, then 100,
   then 001. gpio_release_debug_pins() tries them
   in order with readback. */
#define AFIO_BASE            0x40010000UL
#define AFIO_PCF0            (*(volatile uint32_t *)(AFIO_BASE + 0x04UL))
#define AFIO_PCF0_SWJ_MASK   (0x7UL << 24)
#define AFIO_PCF0_SWJ_ALL_ON      (0x0UL << 24)  /* 000 reset: debug pins held  */
#define AFIO_PCF0_SWJ_NO_NJTRST   (0x1UL << 24)  /* 001: PB4 released           */
#define AFIO_PCF0_SWJ_JTAG_OFF    (0x2UL << 24)  /* 010: PA15/PB3/PB4 released  */
#define AFIO_PCF0_SWJ_ALL_OFF     (0x4UL << 24)  /* 100: all 5 released         */
/* NOTE: 011 and above are FORBIDDEN on GD32 (Table 7-3 "Other: Forbidden"). */

/* ---- FLASH / FMC (wait states) ---- */
#define FLASH_ACR            (*(volatile uint32_t *)0x40022000UL)
/* RM0008: LATENCY[2:0] is the binary wait-state count. 72 MHz needs 2 WS = 0b010.
   (ST CMSIS FLASH_ACR_LATENCY_x are bit masks, NOT wait-state counts — do not
   use them here.) GD32: confirm 2 WS @72 MHz vs the GD32 UM (ledger A10). */
#define FLASH_ACR_LATENCY_2WS (0x2UL)
#define FLASH_ACR_LATENCY_MASK (0x7UL)

/* ---- FMC (flash controller) — GD32F10x UM §2.4, base 0x40022000 ----
   Offset 0x00 is the wait-state register (FLASH_ACR above; the UM calls it
   FMC_WS, WSCNT[2:0] — 2 WS @72 MHz = 0b010, confirming FLASH_ACR_LATENCY_2WS).
   The settings/EEPROM page driver (flash_gd32.c / eeprom_gd32.c) uses the
   KEY0/STAT0/CTL0/ADDR0 registers below. GD32 names differ from STM32's
   FLASH_KEYR/FLASH_SR/FLASH_CR/FLASH_AR but the offsets/sequence match RM0008. */
#define FMC_BASE              0x40022000UL
#define FMC_KEY0              (*(volatile uint32_t *)(FMC_BASE + 0x04UL))
#define FMC_STAT0             (*(volatile uint32_t *)(FMC_BASE + 0x0CUL))
#define FMC_CTL0              (*(volatile uint32_t *)(FMC_BASE + 0x10UL))
#define FMC_ADDR0             (*(volatile uint32_t *)(FMC_BASE + 0x14UL))
/* FMC_KEY0 unlock sequence (UM §2.3.3): two writes clear the CTL0 LK bit. */
#define FMC_KEY0_UNLOCK1      0x45670123UL
#define FMC_KEY0_UNLOCK2      0xCDEF89ABUL
/* FMC_CTL0 command/control bits (UM §2.4.5; reset value 0x80 = LK set). */
#define FMC_CTL0_PG           (1UL << 0)   /* main-flash program command      */
#define FMC_CTL0_PER          (1UL << 1)   /* main-flash page-erase command   */
#define FMC_CTL0_MER          (1UL << 2)   /* main-flash mass-erase command   */
#define FMC_CTL0_START        (1UL << 6)   /* send erase command (self-clears)*/
#define FMC_CTL0_LK           (1UL << 7)   /* lock FMC_CTL0                   */
/* FMC_STAT0 status bits (UM §2.4.4). */
#define FMC_STAT0_BUSY        (1UL << 0)   /* operation in progress           */
#define FMC_STAT0_PGERR       (1UL << 2)   /* program to a non-erased address */
#define FMC_STAT0_WPERR       (1UL << 4)   /* erase/program on a protected page */
#define FMC_STAT0_ENDF        (1UL << 5)   /* end of operation (write-1-clear)*/

/* ---- GPIOA / GPIOB / GPIOC ----
   Identical register offsets across ports. GD32 set/clear = BOP/BC (see note
   above): BOP[15:0] = set bits, BC[15:0] = clear bits (atomic, no read-modify-
   write). IDR = input level; ODR = output level (also selects pull-up/down on
   inputs configured as pull-up/down). CRL = pins 0-7, CRH = pins 8-15 (4 bits
   per pin: MODE[1:0] + CNF[3:2]... i.e. nibble = CNF<<2 | MODE). */
#define GPIOA_BASE           0x40010800UL
#define GPIOA_CRL            (*(volatile uint32_t *)(GPIOA_BASE + 0x00UL))
#define GPIOA_CRH            (*(volatile uint32_t *)(GPIOA_BASE + 0x04UL))
#define GPIOA_IDR            (*(volatile uint32_t *)(GPIOA_BASE + 0x08UL))
#define GPIOA_ODR            (*(volatile uint32_t *)(GPIOA_BASE + 0x0CUL))
#define GPIOA_BOP            (*(volatile uint32_t *)(GPIOA_BASE + 0x10UL))
#define GPIOA_BC             (*(volatile uint32_t *)(GPIOA_BASE + 0x14UL))

#define GPIOB_BASE           0x40010C00UL
#define GPIOB_CRL            (*(volatile uint32_t *)(GPIOB_BASE + 0x00UL))
#define GPIOB_CRH            (*(volatile uint32_t *)(GPIOB_BASE + 0x04UL))
#define GPIOB_IDR            (*(volatile uint32_t *)(GPIOB_BASE + 0x08UL))
#define GPIOB_ODR            (*(volatile uint32_t *)(GPIOB_BASE + 0x0CUL))
#define GPIOB_BOP            (*(volatile uint32_t *)(GPIOB_BASE + 0x10UL))
#define GPIOB_BC             (*(volatile uint32_t *)(GPIOB_BASE + 0x14UL))

#define GPIOC_BASE           0x40011000UL
#define GPIOC_CRL            (*(volatile uint32_t *)(GPIOC_BASE + 0x00UL))
#define GPIOC_CRH            (*(volatile uint32_t *)(GPIOC_BASE + 0x04UL))
#define GPIOC_IDR            (*(volatile uint32_t *)(GPIOC_BASE + 0x08UL))
#define GPIOC_ODR            (*(volatile uint32_t *)(GPIOC_BASE + 0x0CUL))
#define GPIOC_BOP            (*(volatile uint32_t *)(GPIOC_BASE + 0x10UL))
#define GPIOC_BC             (*(volatile uint32_t *)(GPIOC_BASE + 0x14UL))

/* ---- TIM2 / TIM3 (APB1 general-purpose timers) — M2(b) stepper ----
   Vendor-decoded roles (spec 05, dirty-agent pass): TIM2 = STEP-RATE generator
   (PSC=0 -> 72 MHz tick; ARR rewritten per move = period-1; its update IRQ fires
   at the step rate and emits one step), TIM3 = STEP-PULSE-WIDTH one-shot (CCR2 =
   $0 us x clock/1e6 = 720 ticks @ 10 us; clears the step bits + disables itself).
   Register offsets + bit encodings from the ST CMSIS STM32F1xx header (public
   chip doc); base addresses cross-checked vs the vendor addresses in spec 05
   (TIM2 ARR 0x4000002C, TIM3 CCR2 0x40000438). APB1 = HCLK/2 = 36 MHz, but the
   APB1 timer clock is x2 when the APB1 prescaler != 1 (RM0008 §7.2 / clock tree),
   so TIM2/TIM3 tick at 72 MHz — matching the vendor PSC=0 design. GD32 is
   register-compatible with STM32F103 here (ledger A10). ---- */
#define TIM2_BASE             0x40000000UL
#define TIM2_CR1              (*(volatile uint32_t *)(TIM2_BASE + 0x00UL))
#define TIM2_CR2              (*(volatile uint32_t *)(TIM2_BASE + 0x04UL))
#define TIM2_SMCR             (*(volatile uint32_t *)(TIM2_BASE + 0x08UL))
#define TIM2_DIER             (*(volatile uint32_t *)(TIM2_BASE + 0x0CUL))
#define TIM2_SR               (*(volatile uint32_t *)(TIM2_BASE + 0x10UL))
#define TIM2_EGR              (*(volatile uint32_t *)(TIM2_BASE + 0x14UL))
#define TIM2_CCMR1            (*(volatile uint32_t *)(TIM2_BASE + 0x18UL))
#define TIM2_CCMR2            (*(volatile uint32_t *)(TIM2_BASE + 0x1CUL))
#define TIM2_CCER             (*(volatile uint32_t *)(TIM2_BASE + 0x20UL))
#define TIM2_CNT              (*(volatile uint32_t *)(TIM2_BASE + 0x24UL))
#define TIM2_PSC              (*(volatile uint32_t *)(TIM2_BASE + 0x28UL))
#define TIM2_ARR              (*(volatile uint32_t *)(TIM2_BASE + 0x2CUL))
#define TIM2_RCR              (*(volatile uint32_t *)(TIM2_BASE + 0x30UL))
#define TIM2_CCR1             (*(volatile uint32_t *)(TIM2_BASE + 0x34UL))
#define TIM2_CCR2             (*(volatile uint32_t *)(TIM2_BASE + 0x38UL))
#define TIM2_CCR3             (*(volatile uint32_t *)(TIM2_BASE + 0x3CUL))
#define TIM2_CCR4             (*(volatile uint32_t *)(TIM2_BASE + 0x40UL))

#define TIM3_BASE             0x40000400UL
#define TIM3_CR1              (*(volatile uint32_t *)(TIM3_BASE + 0x00UL))
#define TIM3_CR2              (*(volatile uint32_t *)(TIM3_BASE + 0x04UL))
#define TIM3_SMCR             (*(volatile uint32_t *)(TIM3_BASE + 0x08UL))
#define TIM3_DIER             (*(volatile uint32_t *)(TIM3_BASE + 0x0CUL))
#define TIM3_SR               (*(volatile uint32_t *)(TIM3_BASE + 0x10UL))
#define TIM3_EGR              (*(volatile uint32_t *)(TIM3_BASE + 0x14UL))
#define TIM3_CCMR1            (*(volatile uint32_t *)(TIM3_BASE + 0x18UL))
#define TIM3_CCMR2            (*(volatile uint32_t *)(TIM3_BASE + 0x1CUL))
#define TIM3_CCER             (*(volatile uint32_t *)(TIM3_BASE + 0x20UL))
#define TIM3_CNT              (*(volatile uint32_t *)(TIM3_BASE + 0x24UL))
#define TIM3_PSC              (*(volatile uint32_t *)(TIM3_BASE + 0x28UL))
#define TIM3_ARR              (*(volatile uint32_t *)(TIM3_BASE + 0x2CUL))
#define TIM3_RCR              (*(volatile uint32_t *)(TIM3_BASE + 0x30UL))
#define TIM3_CCR1             (*(volatile uint32_t *)(TIM3_BASE + 0x34UL))
#define TIM3_CCR2             (*(volatile uint32_t *)(TIM3_BASE + 0x38UL))
#define TIM3_CCR3             (*(volatile uint32_t *)(TIM3_BASE + 0x3CUL))
#define TIM3_CCR4             (*(volatile uint32_t *)(TIM3_BASE + 0x40UL))

/* ---- TIM1 (APB2 advanced-control timer) — spindle/laser PWM (ledger A19) ----
   Vendor-decoded (spec 05): TIM1 CH1 on PA8, base 0x40012C00 (CCR1 = 0x40012C34,
   cross-checked), fixed 1 kHz carrier (PSC = 71 -> 1 MHz tick; ARR = 999); the
   vendor fw uses PWM mode 2. TIM1 is an ADVANCED timer: unlike TIM2/TIM3 its
   outputs require BDTR.MOE (main output enable) to reach the pin. Register
   offsets from the ST CMSIS STM32F1xx header (public chip doc); GD32 is
   register-compatible here (ledger A10). TIM1 needs no IRQ (PWM only). ---- */
#define TIM1_BASE             0x40012C00UL
#define TIM1_CR1              (*(volatile uint32_t *)(TIM1_BASE + 0x00UL))
#define TIM1_CR2              (*(volatile uint32_t *)(TIM1_BASE + 0x04UL))
#define TIM1_SMCR             (*(volatile uint32_t *)(TIM1_BASE + 0x08UL))
#define TIM1_DIER             (*(volatile uint32_t *)(TIM1_BASE + 0x0CUL))
#define TIM1_SR               (*(volatile uint32_t *)(TIM1_BASE + 0x10UL))
#define TIM1_EGR              (*(volatile uint32_t *)(TIM1_BASE + 0x14UL))
#define TIM1_CCMR1            (*(volatile uint32_t *)(TIM1_BASE + 0x18UL))
#define TIM1_CCMR2            (*(volatile uint32_t *)(TIM1_BASE + 0x1CUL))
#define TIM1_CCER             (*(volatile uint32_t *)(TIM1_BASE + 0x20UL))
#define TIM1_CNT              (*(volatile uint32_t *)(TIM1_BASE + 0x24UL))
#define TIM1_PSC              (*(volatile uint32_t *)(TIM1_BASE + 0x28UL))
#define TIM1_ARR              (*(volatile uint32_t *)(TIM1_BASE + 0x2CUL))
#define TIM1_RCR              (*(volatile uint32_t *)(TIM1_BASE + 0x30UL))
#define TIM1_CCR1             (*(volatile uint32_t *)(TIM1_BASE + 0x34UL))
#define TIM1_CCR2             (*(volatile uint32_t *)(TIM1_BASE + 0x38UL))
#define TIM1_CCR3             (*(volatile uint32_t *)(TIM1_BASE + 0x3CUL))
#define TIM1_CCR4             (*(volatile uint32_t *)(TIM1_BASE + 0x40UL))
#define TIM1_BDTR             (*(volatile uint32_t *)(TIM1_BASE + 0x44UL))

/* Timer bit encodings (ST CMSIS STM32F1xx). CEN/UDIS/URS/OPM/ARPE = CR1;
   UIE = DIER update-interrupt enable; UIF = SR update-interrupt flag;
   UG/CCxG = EGR software event generation. */
#define TIM_CR1_CEN           (1UL << 0)   /* counter enable                      */
#define TIM_CR1_UDIS          (1UL << 1)   /* update disable (suppress update evt)*/
#define TIM_CR1_URS           (1UL << 2)   /* only overflow sets UIF when UDIS=1  */
#define TIM_CR1_OPM           (1UL << 3)   /* one-pulse mode (stop at update)     */
#define TIM_CR1_ARPE          (1UL << 7)   /* auto-reload preload enable          */
#define TIM_DIER_UIE          (1UL << 0)   /* update interrupt enable             */
#define TIM_SR_UIF            (1UL << 0)   /* update interrupt flag               */
#define TIM_EGR_UG            (1UL << 0)   /* update generation (software trigger)*/
#define TIM_EGR_CC2G          (1UL << 2)   /* capture/compare 2 generation        */

/* TIM1 PWM channel encodings (ST CMSIS STM32F1xx). OC1M PWM mode 1 = 110;
   OC1PE = output compare preload (duty latches at the period boundary ->
   glitch-free per-segment updates). CC1E = CH1 output enable; CC1P = 0 ->
   active-high. MOE (BDTR bit 15) is the advanced-timer main output enable —
   REQUIRED for TIM1 CH1 to drive PA8 (the classic advanced-timer gotcha). */
#define TIM_CCMR1_OC1M_PWM1   (0x6UL << 4) /* OC1M[2:0] = 110: PWM mode 1          */
#define TIM_CCMR1_OC1PE       (1UL << 3)   /* OC1 output compare preload enable    */
#define TIM_CCER_CC1E         (1UL << 0)   /* CH1 output active                    */
#define TIM_CCER_CC1P         (1UL << 1)   /* CH1 polarity (0 = active-high)       */
#define TIM_BDTR_MOE          (1UL << 15)  /* main output enable (advanced timer)  */

/* RCC APB1 peripheral clock enables for the stepper timers (+ TIM4, the vendor
   tick / polled e-stop timer, for completeness). */
#define RCC_APB1ENR_TIM2EN    (1UL << 0)
#define RCC_APB1ENR_TIM3EN    (1UL << 1)
#define RCC_APB1ENR_TIM4EN    (1UL << 2)

/* NVIC IRQ numbers. External IRQ n lives at vector-table index 16+n; cross-checked
   vs spec 05 (TIM2 = VT[44] -> IRQ 28, TIM3 = VT[45] -> IRQ 29). */
#define TIM2_IRQn             28
#define TIM3_IRQn             29
#define TIM4_IRQn             30
/* USART1 host UART. GD32F10x UM Table 6-2 (Interrupt vector table): the host
   UART is GD32's "USART0" @ 0x40013800 (= STM32F103 "USART1", the banner-proven
   PA9/PA10 link) and its global interrupt = IRQ 37 (vector index 53, offset
   0xD4) — identical to STM32F103 USART1_IRQn. NOTE: GD32 names its APB2 USART
   "USART0" (not "USART1"); GD32 "USART1"@0x40004400 is STM32 "USART2". IRQ 37
   >= 32 -> its enable/pending live in NVIC BANK 1 (ISER1/ICER1/ISPR1/ICPR1
   below), NOT the bank-0 ISER0 the stepper (IRQ28/29) uses. */
#define USART1_IRQn           37
/* EXTI line 2 = the E-stop input (PB2) on this board. GD32F10x UM Table 6-2
   (interrupt vector table): EXTI line2 = IRQ 8 (vector index 24) — NOT IRQ 9,
   which is EXTI line3. Cross-check: spec 00 records the vendor MPG on EXTI1 =
   IRQ7, so EXTI2 = IRQ8. IRQ 8 < 32 -> NVIC bank 0. */
#define EXTI2_IRQn            8

/* NVIC (Cortex-M3 system-control space) — interrupt enable / pending / priority.
   ISER/ICER/ISPR/ICPR are 32-bit banks; IRQ n (< 32) lives in bank 0. IPR is
   byte-addressed (one byte per IRQ). GD32F103 implements 4 priority bits, so a
   preemption priority `p` is written as (p << 4) into the IRQ's IPR byte. Used
   by the stepper engine (M2(b)): TIM3 (pulse-reset) is given a HIGHER priority
   (numerically lower) than TIM2 (step-rate) so the step pulse always terminates
   on time even while the step ISR is mid-Bresenham. SysTick is polling-only
   (system_gd32f103.c), so it never competes with the stepper IRQs. */
#ifdef OG_TEST_REGISTER_BASE_RELOCATE
extern uintptr_t og_test_nvic_base;    /* strong in test -> RAM stub base */
#define NVIC_BASE             og_test_nvic_base
#else
#define NVIC_BASE             0xE000E100UL
#endif
#define NVIC_ISER0            (*(volatile uint32_t *)(NVIC_BASE + 0x000UL))
#define NVIC_ICER0            (*(volatile uint32_t *)(NVIC_BASE + 0x080UL))
#define NVIC_ISPR0            (*(volatile uint32_t *)(NVIC_BASE + 0x100UL))
#define NVIC_ICPR0            (*(volatile uint32_t *)(NVIC_BASE + 0x280UL))
/* NVIC bank 1 (IRQ 32..63): USART1 (IRQ 38) enable/clear live here. */
#define NVIC_ISER1            (*(volatile uint32_t *)(NVIC_BASE + 0x004UL))
#define NVIC_ICER1            (*(volatile uint32_t *)(NVIC_BASE + 0x084UL))
#define NVIC_ISPR1            (*(volatile uint32_t *)(NVIC_BASE + 0x104UL))
#define NVIC_ICPR1            (*(volatile uint32_t *)(NVIC_BASE + 0x284UL))
#define NVIC_IPR(n)           (*(volatile uint8_t *)(0xE000E400UL + (n)))

/* ---- USART1 (APB2) ----
   The peripheral base addresses are macro-relocatable for host unit tests: with
   -DOG_TEST_REGISTER_BASE_RELOCATE they resolve to the og_test_usart1_base /
   og_test_nvic_base symbols (strong-defined in the test to a RAM stub), so the
   REAL serial_gd32.c register code runs on the host. On target the macro path is
   taken and the real GD32F103 addresses are used (no variable, no .data cost). */
#ifdef OG_TEST_REGISTER_BASE_RELOCATE
extern uintptr_t og_test_usart1_base;  /* strong in test_serial_gd32.c -> RAM */
#define USART1_BASE          og_test_usart1_base
#else
#define USART1_BASE          0x40013800UL
#endif
#define USART1_SR            (*(volatile uint32_t *)(USART1_BASE + 0x00UL))
#define USART1_DR            (*(volatile uint32_t *)(USART1_BASE + 0x04UL))
#define USART1_BRR           (*(volatile uint32_t *)(USART1_BASE + 0x08UL))
#define USART1_CR1           (*(volatile uint32_t *)(USART1_BASE + 0x0CUL))

#define USART_SR_RXNE        (1UL << 5)
#define USART_SR_TC          (1UL << 6)
#define USART_SR_TXE         (1UL << 7)
#define USART_SR_IDLE        (1UL << 4)
#define USART_SR_ORERR       (1UL << 3)   /* overrun error (RXNE not cleared before next frame) */
#define USART_CR1_RE         (1UL << 2)
#define USART_CR1_TE         (1UL << 3)
#define USART_CR1_UE         (1UL << 13)
/* USART_CTL0 interrupt/enable bits (GD32F10x UM 16.4.4 = ST STM32F103 CR1):
   RBNEIE = RXNE interrupt enable, TBEIE = TXE interrupt enable, TCIE = TC
   interrupt enable, IDLEIE = IDLE-line interrupt enable. */
#define USART_CR1_RBNEIE     (1UL << 5)
#define USART_CR1_TBEIE      (1UL << 7)
#define USART_CR1_TCIE       (1UL << 6)
#define USART_CR1_IDLEIE     (1UL << 4)

/* ---- EXTI (external interrupt / event controller) — GD32F10x UM §6.6,
   base 0x40010400. GD32 register names differ from STM32's EXTI (EXTI_IMASK
   -> EXTI_INTEN, EXTI_EXTICR -> AFIO_EXTISSx); offsets/semantics match RM0008.
   Used ONLY by the E-stop path (estop_gd32.c): E-stop PB2 = EXTI line 2.
   Bases are macro-relocatable for host unit tests (same pattern as USART1 /
   NVIC above): with -DOG_TEST_REGISTER_BASE_RELOCATE they resolve to
   og_test_exti_base / og_test_afio_base (strong-defined in the test). ---- */
#ifdef OG_TEST_REGISTER_BASE_RELOCATE
extern uintptr_t og_test_exti_base;    /* EXTI block base  -> RAM stub in test */
extern uintptr_t og_test_afio_base;    /* AFIO block base  -> RAM stub in test */
#define EXTI_BASE             og_test_exti_base
#define AFIO_EXTI_BASE        og_test_afio_base
#else
#define EXTI_BASE             0x40010400UL
#define AFIO_EXTI_BASE        AFIO_BASE
#endif
#define EXTI_INTEN            (*(volatile uint32_t *)(EXTI_BASE + 0x00UL)) /* interrupt mask (STM32 IMASK) */
#define EXTI_EVEN             (*(volatile uint32_t *)(EXTI_BASE + 0x04UL)) /* event mask (STM32 EMASK)    */
#define EXTI_RTEN             (*(volatile uint32_t *)(EXTI_BASE + 0x08UL)) /* rising-edge trigger enable  */
#define EXTI_FTEN             (*(volatile uint32_t *)(EXTI_BASE + 0x0CUL)) /* falling-edge trigger enable */
#define EXTI_PD               (*(volatile uint32_t *)(EXTI_BASE + 0x14UL)) /* pending (write-1-to-clear)  */
/* AFIO EXTI source selection. GD32 splits STM32's single EXTICR into four
   registers (AFIO_EXTISS0..3, offsets 0x08/0x0C/0x10/0x14). Line 2 selects
   EXTISS0 EXTI2_SS[3:0] (bits 11:8). UM §7.5: EXTI2_SS 0b0001 = PB2, 0b0000 =
   PA2, 0b0010 = PC2, ... ("Other configurations are reserved"). */
#define AFIO_EXTISS0          (*(volatile uint32_t *)(AFIO_EXTI_BASE + 0x08UL))

/* ---- SPI2 (APB1) — SD-card slot on SPI1/PB12..15 (this board) ----
   GD32 naming (UM §18 / memory map): the peripheral at 0x40003800 is GD32
   "SPI1 / I2S1"; it is STM32F103's "SPI2". PB12..15 are its default AF pins
   (NSS/SCK/MISO/MOSI) — MCU-fixed, not board choices. Register offsets + bit
   encodings from the GD32F10x UM Rev3.0 §18.5 (public chip doc, owner-provided;
   kept out of git per .gitignore *.pdf):
     SPI_CTL0 @0x00, SPI_CTL1 @0x04, SPI_STAT @0x08 (reset 0x02), SPI_DATA @0x0C.
   GD32≠STM32 (ledger A10): status flags are RBNE(bit0)/TBE(bit1)/TRANS(bit7),
   NOT STM32's RXNE/TXE/BSY names — same bit positions, GD32 names. CTL0 is
   bit-compatible with STM32 CR1 (SPIEN=bit6, PSC[2:0]=bits5:3, MSTMOD=bit2,
   CKPL=bit1, CKPH=bit0) plus SWNSSEN/SWNSS (bits9/8). NOTE: the dirty-agent
   decode (spec 17 §2) reported "SR bit1 RXNE / bit2 TXE" — OFF BY ONE vs the UM
   (RBNE=bit0, TBE=bit1); the UM is authoritative here. Clock-enable =
   RCC_APB1ENR bit14 (GD32 "SPI1EN"; STM32 "SPI2EN"). Bases macro-relocatable
   for host unit tests (same pattern as USART1/EXTI). */
#ifdef OG_TEST_REGISTER_BASE_RELOCATE
extern uintptr_t og_test_spi2_base;    /* SPI2 block base -> RAM stub in test */
#define SPI2_BASE             og_test_spi2_base
#else
#define SPI2_BASE             0x40003800UL
#endif
#define SPI2_CTL0             (*(volatile uint32_t *)(SPI2_BASE + 0x00UL))
#define SPI2_CTL1             (*(volatile uint32_t *)(SPI2_BASE + 0x04UL))
#define SPI2_STAT             (*(volatile uint32_t *)(SPI2_BASE + 0x08UL))
#define SPI2_DATA             (*(volatile uint32_t *)(SPI2_BASE + 0x0CUL))

/* SPI_CTL0 bits (UM §18.5.1). */
#define SPI_CTL0_CKPH         (1UL << 0)   /* clock phase (0 = sample 1st edge) */
#define SPI_CTL0_CKPL         (1UL << 1)   /* clock polarity (0 = idle low)     */
#define SPI_CTL0_MSTMOD       (1UL << 2)   /* master mode (= STM32 MSTR)        */
#define SPI_CTL0_PSC_MASK     (0x7UL << 3) /* PSC[2:0] field                    */
#define SPI_CTL0_PSC(n)       ((uint32_t)(n) << 3) /* 000=/2 .. 111=/256        */
#define SPI_CTL0_SPIEN        (1UL << 6)   /* SPI enable (= STM32 SPE)          */
#define SPI_CTL0_LF           (1UL << 7)   /* LSB first (0 = MSB first)         */
#define SPI_CTL0_SWNSS        (1UL << 8)   /* software NSS high (deselect)      */
#define SPI_CTL0_SWNSS_EN     (1UL << 9)   /* software NSS mode                 */
#define SPI_CTL0_FF16         (1UL << 11)  /* 16-bit frame (0 = 8-bit)          */

/* SPI_STAT bits (UM §18.5.3; reset value 0x02 = TBE set, buffer empty). */
#define SPI_STAT_RBNE         (1UL << 0)   /* receive buffer not empty          */
#define SPI_STAT_TBE          (1UL << 1)   /* transmit buffer empty             */
#define SPI_STAT_RXORERR      (1UL << 6)   /* receive overrun                   */
#define SPI_STAT_TRANS        (1UL << 7)   /* transfer in progress (= STM32 BSY)*/

/* RCC APB1 peripheral clock enable for SPI2 (GD32 "SPI1EN", bit 14; UM RCC §). */
#define RCC_APB1ENR_SPI2EN    (1UL << 14)

/* ---- ADC0 (APB2) — offline-panel keypad on PB0 (ADC01_IN8) ----
   GD32F10x UM §11.7 (public chip doc): ADC0 base 0x40012400 (GD32 names
   ADC0/ADC1/ADC2; STM32 would call 0x40012400 "ADC1"). PB0 = ADC01_IN8
   (datasheet), so the panel's analog key divider (spec 18 §1.1) reads on ADC0
   ch8 — and this is the vendor's own choice: spec 17 §1's unresolved 0x40012400
   peripheral (= ADC0) + GPIOB is the vendor keypad-ADC init. Register offsets
   (UM §11.7): STAT 0x00, CTL0 0x04, CTL1 0x08, SAMPT0 0x0C (ch10-17), SAMPT1
   0x10 (ch0-9), RSQ0 0x2C (RL[23:20]), RSQ2 0x34 (RSQ0[4:0] = 1st channel),
   RDATA 0x4C. Clock enable = RCC_APB2ENR bit 9 (ADC0EN). ADC clock = CK_APB2 /
   ADCPSC, where ADCPSC[1:0]=RCU_CFG0 bits15:14 + ADCPSC[2]=RCU_CFG0 bit28
   (RCC_CFGR IS RCU_CFG0, offset 0x04). Reset default /2 = 36 MHz EXCEEDS the
   14 MHz ADC max, so the prescaler MUST be programmed (/8 = 9 MHz here). Base
   macro-relocatable for host tests (same pattern as SPI2/USART1). */
#ifdef OG_TEST_REGISTER_BASE_RELOCATE
extern uintptr_t og_test_adc0_base;    /* ADC0 block base -> RAM stub in test */
#define ADC0_BASE             og_test_adc0_base
#else
#define ADC0_BASE             0x40012400UL
#endif
#define ADC0_STAT             (*(volatile uint32_t *)(ADC0_BASE + 0x00UL))
#define ADC0_CTL0             (*(volatile uint32_t *)(ADC0_BASE + 0x04UL))
#define ADC0_CTL1             (*(volatile uint32_t *)(ADC0_BASE + 0x08UL))
#define ADC0_SAMPT0           (*(volatile uint32_t *)(ADC0_BASE + 0x0CUL))
#define ADC0_SAMPT1           (*(volatile uint32_t *)(ADC0_BASE + 0x10UL))
#define ADC0_RSQ0             (*(volatile uint32_t *)(ADC0_BASE + 0x2CUL))
#define ADC0_RSQ2             (*(volatile uint32_t *)(ADC0_BASE + 0x34UL))
#define ADC0_RDATA            (*(volatile uint32_t *)(ADC0_BASE + 0x4CUL))

/* ADC_STAT bits (UM §11.7.1; rc_w0 = write-0-to-clear). */
#define ADC_STAT_EOC          (1UL << 1)   /* end of conversion            */
#define ADC_STAT_STRC         (1UL << 4)   /* routine-sequence start flag  */
/* ADC_CTL1 bits (UM §11.7.3). */
#define ADC_CTL1_ADCON        (1UL << 0)   /* ADC enable / wake            */
#define ADC_CTL1_CTN          (1UL << 1)   /* continuous mode (0 = single) */
#define ADC_CTL1_CLB          (1UL << 2)   /* calibration start (hw-clears)*/
#define ADC_CTL1_RSTCLB       (1UL << 3)   /* reset calibration            */
#define ADC_CTL1_DAL          (1UL << 11)  /* data align (0=LSB,1=MSB)     */
#define ADC_CTL1_SWRCST       (1UL << 22)  /* software start conversion    */
#define ADC_CTL1_ETSRC_MASK   (0x7UL << 17)
#define ADC_CTL1_ETSRC_SW     (0x7UL << 17)  /* ETSRC=111: SWRCST trigger  */
/* ADC0 clock enable (RCC_APB2ENR bit 9, UM §5.3). */
#define RCC_APB2ENR_ADC0EN    (1UL << 9)
/* ADC clock prescaler (RCU_CFG0 = RCC_CFGR @0x04): ADCPSC[1:0]=bits15:14,
   ADCPSC[2]=bit28. UM §5.3.2 encodings: 011=/8. /8 -> 9 MHz @ CK_APB2=72 MHz
   (<= 14 MHz ADC max). */
#define RCC_CFGR_ADCPSC_MASK  ((0x3UL << 14) | (1UL << 28))
#define RCC_CFGR_ADCPSC_DIV8  (0x3UL << 14)

/* Vector table base for this image (app slot behind the vendor bootloader). */
#define APP_VECTOR_BASE      0x08006800UL

#endif /* GD32F103_H */