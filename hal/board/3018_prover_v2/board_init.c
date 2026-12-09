/*
  board_init.c — 3018-ProVer-V2 IO bring-up. See board_init.h.

  Every pin comes from board_config.h (spec 10 §4b/§4c: no pin literals here).
  Step/dir pins are RESOLVED (T1, owner 48-pin trace: X=PA2/PA5, Y=PA3/PA6,
  Z=PA4/PA7) — configured as outputs held LOW (step low = no pulse; safe). The
  polarity/swap knobs are applied by the stepper layer (M2), not here.
  PA8 (spindle/laser PWM) is held LOW here (safe pre-init); spindle_init()
  (hal/gd32f103/spindle_gd32.c, ledger A19) reconfigures it to TIM1_CH1 AF +
  starts the 1 kHz PWM when the full port surface links (M2(c)).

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
  /* Free the JTAG/SWD pins this board uses as GPIO BEFORE any config: PA15
     (stepper enable), PB3 (probe), PB4 (NJTRST). The reset default holds them
     (see gpio_release_debug_pins, A10). E-stop is PB2 — a plain GPIO, not a
     JTAG pin, so it needs no release. */
  gpio_release_debug_pins();

  /* --- Port clocks (APB2) --- */
  gpio_clock_enable(GPIO_PORT_A);
  gpio_clock_enable(GPIO_PORT_B);
  gpio_clock_enable(GPIO_PORT_C);

  /* --- Limit switches X/Y/Z: PB6/PB7/PB8, pull-up inputs ($5=1 invert per
         vendor settings). Presented to grbl via the uint8 shift-compat
         (cpu_map_gd32.h, ledger A18): grbl sees bits 0/1/2. --- */
  gpio_configure(port_of(BOARD_LIMIT_X_PORT), BOARD_LIMIT_X_PIN, GPIO_MODE_INPUT_PU);
  gpio_configure(port_of(BOARD_LIMIT_Y_PORT), BOARD_LIMIT_Y_PIN, GPIO_MODE_INPUT_PU);
  gpio_configure(port_of(BOARD_LIMIT_Z_PORT), BOARD_LIMIT_Z_PIN, GPIO_MODE_INPUT_PU);

  /* --- E-stop: PB2, pull-up input (bench-verified M1). --- */
  gpio_configure(port_of(BOARD_ESTOP_PORT), BOARD_ESTOP_PIN, GPIO_MODE_INPUT_PU);

  /* --- Probe: PB3, pull-up input ($6=1 invert per vendor settings; PB3=JTDO,
         needs the SWJ release above). --- */
  gpio_configure(port_of(BOARD_PROBE_PORT), BOARD_PROBE_PIN, GPIO_MODE_INPUT_PU);

  /* --- Air-assist / direction-reverse relay: PA11, output, idle LOW
         (RELAY_FWD_REV board default: M4 energises — features/air_assist). --- */
  out_low(port_of(BOARD_AIR_ASSIST_PORT), BOARD_AIR_ASSIST_PIN);

  /* --- Step/dir outputs (T1-resolved: X=PA2/PA5, Y=PA3/PA6, Z=PA4/PA7).
         Idle LOW. --- */
  out_low(port_of(BOARD_X_STEP_PORT), BOARD_X_STEP_PIN);
  out_low(port_of(BOARD_X_DIR_PORT),  BOARD_X_DIR_PIN);
  out_low(port_of(BOARD_Y_STEP_PORT), BOARD_Y_STEP_PIN);
  out_low(port_of(BOARD_Y_DIR_PORT),  BOARD_Y_DIR_PIN);
  out_low(port_of(BOARD_Z_STEP_PORT), BOARD_Z_STEP_PIN);
  out_low(port_of(BOARD_Z_DIR_PORT),  BOARD_Z_DIR_PIN);

  /* --- Stepper driver enable (opto-isolator rail): PA15. Held in the DISABLED
         state for the default $4=0 (grbl's enable level = $4; disabled = the
         opposite, dirty-agent Q11). board_init owns the DIRECTION; grbl's
         st_wake_up()/st_go_idle() drive the runtime level (respecting $4 + the
         $1 idle lock). PA15 = JTDI, released above by gpio_release_debug_pins().
         Level set BEFORE the mode switch (glitch-free, same as out_low). --- */
  gpio_set(port_of(BOARD_STEP_ENABLE_PORT), BOARD_STEP_ENABLE_PIN);
  gpio_configure(port_of(BOARD_STEP_ENABLE_PORT), BOARD_STEP_ENABLE_PIN, GPIO_MODE_OUTPUT_PP);

  /* --- Spindle/laser PWM: PA8 held LOW (safe) here. spindle_init()
         (spindle_gd32.c, A19) reconfigures it to TIM1_CH1 AF + starts the PWM. --- */
  out_low(port_of(BOARD_SPINDLE_PWM_PORT), BOARD_SPINDLE_PWM_PIN);
}