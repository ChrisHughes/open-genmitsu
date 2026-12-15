/*
  air_assist_gd32.c — GD32F103 port layer for the PA11 air-assist / direction-
  reverse relay. Binds the hardware-agnostic air_assist feature matrix
  (features/air_assist.c, host-tested) to this board's single PA11 output.

  Owner direction 2026-12-13: the DEFAULT design is laser / air-assist (air
  assist follows the spindle — the stock coupling that works on unmodified
  boards / for most users). The RELAY_FWD_REV reverse-relay is a board-specific
  opt-in add-on (compile-time mode id), kept separate — see board_config.h.

  Why a separate port module, and why it owns PA11:
    - grbl's coolant_control.c would otherwise read-modify-write PA11 for M8,
      racing the stepper ISR (shared GPIOA) and fighting this output.
      cpu_map_gd32.h maps COOLANT_FLOOD_PORT to an inert RAM sink instead, so
      coolant state still tracks (coolant_get_state stays correct for status
      reports + the M8_FOLLOW input) but the PHYSICAL pin is written ONLY here.
    - PA11 is driven with BOP (write-1-to-set) / BC (write-1-to-clear): one
      register write per edge, no RMW, safe against the stepper ISR's BOP/BC
      traffic on the other GPIOA step/dir bits (spec 16 / ledger A18).

  Part of open-genmitsu. GPLv3.
*/
#include "grbl.h"             /* spindle_get_state / coolant_get_state / SPINDLE_STATE_* / COOLANT_STATE_* */
#include "air_assist_gd32.h"
#include "air_assist.h"       /* features/air_assist: mode enum + apply (pure, host-tested) */
#include "gd32f103.h"         /* GPIOx_BOP / GPIOx_BC (atomic set/clear) */
#include "board_config.h"     /* BOARD_AIR_ASSIST_PORT / _PIN / _DEFAULT_MODE_ID */

/* Map the board-config mode id (a plain int so hal/board/ does not depend on
   features/) to the feature enum. Fallback = AIR_ASSIST_LASER: the project's
   default design is laser / air-assist. RELAY_FWD_REV (id 2) is a board-specific
   opt-in add-on (this board sets it — see board_config.h). */
static air_assist_mode_t air_assist_gd32_mode(void)
{
  switch (BOARD_AIR_ASSIST_DEFAULT_MODE_ID) {
    case 0:  return AIR_ASSIST_OFF;
    case 2:  return AIR_ASSIST_RELAY_FWD_REV;
    case 3:  return AIR_ASSIST_M8_FOLLOW;
    default: return AIR_ASSIST_LASER;   /* id 1 + any unknown -> LASER (default) */
  }
}

/* Drive PA11 atomically: BOP (write-1-to-set) / BC (write-1-to-clear), one
   register write per edge — no read-modify-write, so it cannot be corrupted by
   (or corrupt) the stepper ISR's BOP/BC traffic on the other GPIOA bits. */
static void air_assist_gd32_write(bool on)
{
  const uint32_t bit = (1UL << BOARD_AIR_ASSIST_PIN);
#if   BOARD_AIR_ASSIST_PORT == 'A'
  if (on) { GPIOA_BOP = bit; } else { GPIOA_BC = bit; }
#elif BOARD_AIR_ASSIST_PORT == 'B'
  if (on) { GPIOB_BOP = bit; } else { GPIOB_BC = bit; }
#elif BOARD_AIR_ASSIST_PORT == 'C'
  if (on) { GPIOC_BOP = bit; } else { GPIOC_BC = bit; }
#else
  #error "board_config: unsupported air-assist port"
#endif
}

void air_assist_gd32_update(void)
{
  air_assist_inputs_t in;
  const uint8_t ss = spindle_get_state();
  const uint8_t cs = coolant_get_state();

  in.spindle_cw    = (ss == SPINDLE_STATE_CW)  ? true : false;
  in.spindle_ccw   = (ss == SPINDLE_STATE_CCW) ? true : false;
  in.coolant_flood = ((cs & COOLANT_STATE_FLOOD) != 0) ? true : false;
  in.coolant_mist  = ((cs & COOLANT_STATE_MIST)  != 0) ? true : false;  /* M7 deferred */

  air_assist_apply(air_assist_gd32_mode(), in, air_assist_gd32_write);
}