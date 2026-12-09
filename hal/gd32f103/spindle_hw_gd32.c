/*
  spindle_hw_gd32.c — GD32F103 spindle/laser PWM hardware layer. See .h.

  The register sequence formerly inline in spindle_gd32.c's spindle_init(); moved
  here (grbl-free) so the `make spindletest` bench image and the product driver
  share ONE init path. Vendor parity + the advanced-timer MOE gotcha are documented
  in spindle_gd32.c's header comment (spec 05); the polarity knob is
  BOARD_SPINDLE_PWM_INVERT (board_config.h).

  Part of open-genmitsu. GPLv3.
*/
#include "spindle_hw_gd32.h"

#include "gd32f103.h"         /* TIM1 registers, RCC_APB2ENR */
#include "gpio_gd32f103.h"    /* gpio_clock_enable / gpio_configure (AF_PP) */

void spindle_gd32_hw_init(void)
{
  /* TIM1 clock (APB2) + spindle pin as TIM1_CH1 alternate-function push-pull.
     PA8 is TIM1_CH1 by default — NO AFIO remap required (spike driver.h:142). */
  RCC_APB2ENR |= RCC_APB2ENR_TIM1EN;
  gpio_clock_enable((gpio_port_t)BOARD_SPINDLE_PWM_PORT);
  gpio_configure((gpio_port_t)BOARD_SPINDLE_PWM_PORT, BOARD_SPINDLE_PWM_PIN,
                 GPIO_MODE_AF_PP);

  /* Fixed 1 kHz carrier (vendor parity, spec 05): PSC=71 -> 1 MHz tick,
     ARR=999 -> 1 kHz. RPM affects duty, not the carrier. */
  TIM1_PSC = SPINDLE_TIM_PSC;
  TIM1_ARR = SPINDLE_TIM_ARR;
  TIM1_CNT = 0;
  /* CH1: PWM mode 1 + output preload (duty latches at the period boundary ->
     glitch-free per-segment updates). Polarity: active-high by default
     (CC1P=0); BOARD_SPINDLE_PWM_INVERT=1 selects active-low (CC1P=1). Either
     way duty 0 leaves the pin in the load-OFF level (see header note). */
  TIM1_CCMR1 = TIM_CCMR1_OC1M_PWM1 | TIM_CCMR1_OC1PE;
  TIM1_CCER  = TIM_CCER_CC1E |
               ((BOARD_SPINDLE_PWM_INVERT) ? TIM_CCER_CC1P : 0UL);
  /* ADVANCED timer: the main output enable is REQUIRED for CH1 to reach the pin. */
  TIM1_BDTR  = TIM_BDTR_MOE;
  /* Start at zero duty (OFF), load prescaler + preloaded CCR1 (UG), then run. */
  TIM1_CCR1  = 0;
  TIM1_EGR   = TIM_EGR_UG;
  TIM1_CR1  |= TIM_CR1_CEN;
}

void spindle_gd32_set_duty(uint32_t ccr)
{
  TIM1_CCR1 = ccr;   /* OC1PE preload -> latches at the period boundary */
}