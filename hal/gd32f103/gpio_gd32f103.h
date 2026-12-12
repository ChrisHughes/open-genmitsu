/*
  gpio_gd32f103.h — GD32F103 GPIO primitives for open-genmitsu (M1 IO layer).

  Thin, board-agnostic register wrappers over gd32f103.h. Machine-specific pin
  selection lives ONLY in hal/board/<board>/board_config.h (spec 10 §4b/§4c).

  GD32 note (ledger A10): atomic set/clear use BOP (offset 0x10, write-1-to-
  SET) and BC (offset 0x14, write-1-to-CLEAR) — NOT STM32's BRR/BSRR; the 0x10
  semantics are inverted vs STM32. Empirically confirmed by the `make iotest`
  self-test on the bench.

  Pure helpers (gpio_mode_nibble, gpio_crl_crh_apply) never touch registers and
  are host-unit-tested (test/host/test_gpio_pure.c).

  Part of open-genmitsu. GPLv3.
*/
#ifndef GPIO_GD32F103_H
#define GPIO_GD32F103_H

#include <stdint.h>
#include <stdbool.h>

/* Ports addressed by board_config.h's PORT chars ('A'/'B'/'C'). */
typedef enum {
  GPIO_PORT_A = 'A',
  GPIO_PORT_B = 'B',
  GPIO_PORT_C = 'C'
} gpio_port_t;

/* Pin configuration (STM32F103/GD32F103 CRL/CRH encodings). The enum value is
   symbolic; the 4-bit register nibble comes from gpio_mode_nibble().
   Pull-up vs pull-down inputs share a nibble; ODR selects the direction. */
typedef enum {
  GPIO_MODE_INPUT = 0,         /* floating input                      */
  GPIO_MODE_INPUT_PU,          /* input, pull-up   (ODR=1)            */
  GPIO_MODE_INPUT_PD,          /* input, pull-down (ODR=0)            */
  GPIO_MODE_ANALOG,            /* analog input (ADC): CNF=00, MD=00   */
  GPIO_MODE_OUTPUT_PP,         /* general-purpose output, push-pull   */
  GPIO_MODE_OUTPUT_OD,         /* general-purpose output, open-drain  */
  GPIO_MODE_AF_PP,             /* alternate function, push-pull 50 MHz  */
  GPIO_MODE_AF_OD              /* alternate function, open-drain 50 MHz */
} gpio_mode_t;

/* ---- Pure helpers (host-testable; no register access) ---- */

/* 4-bit CRL/CRH nibble for a mode (CNF<<2 | MODE). */
uint32_t gpio_mode_nibble(gpio_mode_t mode);

/* Replace `pin`'s 4-bit field in control-register value `reg` (CRL for pin<8,
   CRH for pin>=8) with `nibble`. Pure: returns the new value. */
uint32_t gpio_crl_crh_apply(uint32_t reg, uint32_t pin, uint32_t nibble);

/* ---- Target register access ---- */

/* Release the JTAG/SWD debug pins (PB3/PB4/PA13/PA14/PA15) from their reset
   default (SWJ_CFG=000). GD32F103's SWJ_CFG encoding differs from STM32F103
   (UM Table 7-3: 001/010/100 release pins; 011 is FORBIDDEN — writes ignored)
   — this tries the documented encodings in order (010, 100, 001) with
   readback and stops at the first that takes effect. MUST run before
   configuring PB4 (E-stop) / PA15 (Y-dir) as GPIO on this board. Returns the
   effective SWJ_CFG[2:0] field value (0 = no release took effect).
   Chip-level primitive; which board needs it is a board_init decision. */
uint32_t gpio_release_debug_pins(void);

/* Enable the port's APB2 clock (IOPxEN). Must run before configure/read/write. */
void gpio_clock_enable(gpio_port_t port);

/* Set pin direction/config (CRL/CRH). For pull-up/down inputs, ODR is set/cleared
   to select the pull. For outputs, set the desired idle level FIRST (gpio_write/
   gpio_clear) to avoid a glitch on the mode switch. */
void gpio_configure(gpio_port_t port, uint32_t pin, gpio_mode_t mode);

/* Atomic single-pin set/clear via BOP/BC (no read-modify-write; ISR-safe). */
void gpio_write(gpio_port_t port, uint32_t pin, bool level);
void gpio_set(gpio_port_t port, uint32_t pin);
void gpio_clear(gpio_port_t port, uint32_t pin);

/* Toggle via read-then-write (NOT atomic as a pair — fine outside ISRs; the
   step/dir ISR path will use its own atomic BOP/BC writes). */
void gpio_toggle(gpio_port_t port, uint32_t pin);

/* Read the pin's current level (IDR; valid for inputs and outputs). */
bool gpio_read(gpio_port_t port, uint32_t pin);

#endif /* GPIO_GD32F103_H */