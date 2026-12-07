/*
  board_init.c — 3018-ProVer-V2 IO bring-up. See board_init.h.

  Every pin comes from board_config.h (spec 10 §4b/§4c: no pin literals here).
  Step/dir pins are PROVISIONAL (ledger A2/A13; bench T1 resolves the split) —
  configured as outputs held LOW (step low = no pulse; safe). The polarity/swap
  knobs are applied by the stepper layer (M2), not here.
  PA8 (spindle/laser PWM) is a provisional plain output LOW until the TIM1 CH1
  AF configuration lands (M2, ledger A19).

  Part of open-genmitsu. GPLv3.
*/
#include "board_init.h"

#include "board_config.h"
#include "gpio_gd32f103.h"

static gpio_port_t port_of(char c) { return (gpio_port_t)c; }

/* Configure one output pin: idle level FIRST (glitch-free), then mode. */
static void out_low(gpio_port_t port, uint32_t pin)
{
  gpio_clear(port, pin);
  gpio_configure(port, pin, GPIO_MODE_OUTPUT_PP);
}

void board_init_io(void)
{
  /* Free PB4 (E-stop) / PA15 (Y-dir) from JTAG/SWD ownership BEFORE any GPIO
     config — the reset default holds them (see gpio_release_debug_pins, A10). */
  gpio_release_debug_pins();

  /* --- Port clocks (APB2) --- */
  gpio_clock_enable(GPIO_PORT_A);
  gpio_clock_enable(GPIO_PORT_B);
  gpio_clock_enable(GPIO_PORT_C);

  /* --- Limit switches X/Y/Z: PB6/PB7/PB8, pull-up inputs (NC switches;
         $5=1 invert per vendor settings — logical mapping lands in M2). --- */
  gpio_configure(port_of(BOARD_LIMIT_X_PORT), BOARD_LIMIT_X_PIN, GPIO_MODE_INPUT_PU);
  gpio_configure(port_of(BOARD_LIMIT_Y_PORT), BOARD_LIMIT_Y_PIN, GPIO_MODE_INPUT_PU);
  gpio_configure(port_of(BOARD_LIMIT_Z_PORT), BOARD_LIMIT_Z_PIN, GPIO_MODE_INPUT_PU);

  /* --- E-stop: PB4, normally-closed active-low (pull-up input). --- */
  gpio_configure(port_of(BOARD_ESTOP_PORT), BOARD_ESTOP_PIN, GPIO_MODE_INPUT_PU);

  /* --- Probe: PC0, pull-up input ($6=1 invert per vendor settings). --- */
  gpio_configure(port_of(BOARD_PROBE_PORT), BOARD_PROBE_PIN, GPIO_MODE_INPUT_PU);

  /* --- Air-assist / direction-reverse relay: PA11, output, idle LOW
         (RELAY_FWD_REV board default: M4 energises — features/air_assist). --- */
  out_low(port_of(BOARD_AIR_ASSIST_PORT), BOARD_AIR_ASSIST_PIN);

  /* --- Step/dir outputs (PROVISIONAL — ledger A2/A13; bench T1 resolves).
         Idle LOW. --- */
  out_low(port_of(BOARD_X_STEP_PORT), BOARD_X_STEP_PIN);
  out_low(port_of(BOARD_X_DIR_PORT),  BOARD_X_DIR_PIN);
  out_low(port_of(BOARD_Y_STEP_PORT), BOARD_Y_STEP_PIN);
  out_low(port_of(BOARD_Y_DIR_PORT),  BOARD_Y_DIR_PIN);
  out_low(port_of(BOARD_Z_STEP_PORT), BOARD_Z_STEP_PIN);
  out_low(port_of(BOARD_Z_DIR_PORT),  BOARD_Z_DIR_PIN);

  /* --- Spindle/laser PWM: PA8 provisional plain output LOW until TIM1 lands. --- */
  out_low(port_of(BOARD_SPINDLE_PWM_PORT), BOARD_SPINDLE_PWM_PIN);
}