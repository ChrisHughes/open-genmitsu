/*
  gpio_gd32f103.c — see gpio_gd32f103.h. Part of open-genmitsu. GPLv3.

  GD32 BOP/BC note (ledger A10): set/clear are atomic single writes to BOP
  (0x10, write-1-to-set) / BC (0x14, write-1-to-clear). STM32's BRR/BSRR layout
  is NOT used — the 0x10 semantics are inverted vs STM32 (BRR clears, BOP sets).
  Bench-confirmed by the `make iotest` BOP/BC self-test.
*/
#include "gpio_gd32f103.h"

#include "gd32f103.h"

/* CRL/CRH nibble encodings (CNF<<2 | MODE), STM32F103/GD32F103-identical. */
uint32_t gpio_mode_nibble(gpio_mode_t mode)
{
  switch (mode) {
    case GPIO_MODE_INPUT:     return 0x4;  /* MODE=00, CNF=01 floating input */
    case GPIO_MODE_INPUT_PU:  return 0x8;  /* MODE=00, CNF=10 pull (ODR=1)   */
    case GPIO_MODE_INPUT_PD:  return 0x8;  /* MODE=00, CNF=10 pull (ODR=0)   */
    case GPIO_MODE_ANALOG:    return 0x0;  /* MODE=00, CNF=00 analog (UM Tbl 7-1) */
    case GPIO_MODE_OUTPUT_PP: return 0x3;  /* MODE=11, CNF=00 push-pull      */
    case GPIO_MODE_OUTPUT_OD: return 0x7;  /* MODE=11, CNF=01 open-drain     */
    case GPIO_MODE_AF_PP:     return 0xB;  /* MODE=11, CNF=10 AF push-pull   */
    case GPIO_MODE_AF_OD:     return 0xF;  /* MODE=11, CNF=11 AF open-drain  */
    default:                  return 0x4;  /* fail-safe: floating input      */
  }
}

uint32_t gpio_crl_crh_apply(uint32_t reg, uint32_t pin, uint32_t nibble)
{
  uint32_t shift = 4 * (pin & 0x7UL);
  return (reg & ~(0xFUL << shift)) | ((nibble & 0xFUL) << shift);
}

static uintptr_t gpio_base(gpio_port_t port)
{
  switch (port) {
    case GPIO_PORT_B: return GPIOB_BASE;
    case GPIO_PORT_C: return GPIOC_BASE;
    case GPIO_PORT_A:
    default:          return GPIOA_BASE;
  }
}

static volatile uint32_t *gpio_reg(gpio_port_t port, uint32_t offset)
{
  return (volatile uint32_t *)(gpio_base(port) + offset);
}

uint32_t gpio_release_debug_pins(void)
{
  /* Free PB3/PB4/PA15 (+PA13/PA14) from JTAG/SWD ownership. The reset default
     is full SWJ (SWJ_CFG=000): PB4 (this board's E-stop) sits in "NJTRST PU
     mode" (UM §7.3.1) and reads 1 forever until released. The GD32 SWJ_CFG
     encoding (UM Table 7-3) differs from STM32F103 and 011 is FORBIDDEN
     (writes ignored — the STM32-style release silently failed on this chip,
     bench 2026-12-07). Try the documented release encodings best-first, read
     back each (a few times — guards against write-buffering races), stop at
     the first that takes effect. Returns the effective SWJ_CFG[2:0] (0=none). */
  RCC_APB2ENR |= RCC_APB2ENR_AFIOEN;   /* AFIO clock (harmless if already on) */

  static const uint32_t cands[] = {
    AFIO_PCF0_SWJ_JTAG_OFF,   /* 010: PA15/PB3/PB4 released, SWD kept  */
    AFIO_PCF0_SWJ_ALL_OFF,    /* 100: all 5 debug pins released        */
    AFIO_PCF0_SWJ_NO_NJTRST,  /* 001: PB4 released (NJTRST tied to 1)  */
  };
  for (unsigned i = 0; i < sizeof(cands) / sizeof(cands[0]); i++) {
    AFIO_PCF0 = (AFIO_PCF0 & ~AFIO_PCF0_SWJ_MASK) | cands[i];
    for (int t = 0; t < 16; t++) {
      uint32_t rb = AFIO_PCF0 & AFIO_PCF0_SWJ_MASK;
      if (rb == cands[i]) {
        return rb >> 24;
      }
    }
  }
  return 0;
}

void gpio_clock_enable(gpio_port_t port)
{
  uint32_t bit;
  switch (port) {
    case GPIO_PORT_B: bit = RCC_APB2ENR_IOPBEN; break;
    case GPIO_PORT_C: bit = RCC_APB2ENR_IOPCEN; break;
    case GPIO_PORT_A:
    default:          bit = RCC_APB2ENR_IOPAEN; break;
  }
  RCC_APB2ENR |= bit;
}

void gpio_configure(gpio_port_t port, uint32_t pin, gpio_mode_t mode)
{
  uint32_t nibble = gpio_mode_nibble(mode);
  volatile uint32_t *ctrl = gpio_reg(port, (pin < 8) ? 0x00UL : 0x04UL); /* CRL/CRH */
  *ctrl = gpio_crl_crh_apply(*ctrl, pin, nibble);
  /* Pull-up/down inputs: the ODR bit selects the pull direction (BOP/BC are
     atomic and work regardless of pin direction). */
  if (mode == GPIO_MODE_INPUT_PU) {
    gpio_set(port, pin);
  } else if (mode == GPIO_MODE_INPUT_PD) {
    gpio_clear(port, pin);
  }
}

void gpio_write(gpio_port_t port, uint32_t pin, bool level)
{
  if (level) {
    *gpio_reg(port, 0x10UL) = (1UL << pin);   /* GD32 BOP: write-1 sets   */
  } else {
    *gpio_reg(port, 0x14UL) = (1UL << pin);   /* GD32 BC:  write-1 clears */
  }
}

void gpio_set(gpio_port_t port, uint32_t pin)   { gpio_write(port, pin, true); }
void gpio_clear(gpio_port_t port, uint32_t pin) { gpio_write(port, pin, false); }

void gpio_toggle(gpio_port_t port, uint32_t pin)
{
  if ((*gpio_reg(port, 0x0CUL) >> pin) & 1UL) {   /* ODR level */
    gpio_clear(port, pin);
  } else {
    gpio_set(port, pin);
  }
}

bool gpio_read(gpio_port_t port, uint32_t pin)
{
  return ((*gpio_reg(port, 0x08UL) >> pin) & 1UL) != 0;   /* IDR */
}