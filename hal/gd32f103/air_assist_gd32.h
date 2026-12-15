/*
  air_assist_gd32.h — GD32F103 port layer: drive the PA11 air-assist /
  direction-reverse relay from the hardware-agnostic air_assist feature matrix
  (features/air_assist.c). See air_assist_gd32.c for the design rationale:
  the DEFAULT design is laser / air-assist (air assist follows the spindle —
  the stock coupling); RELAY_FWD_REV is a board-specific opt-in add-on; PA11 is
  owned here and written atomically (BOP/BC), never by grbl's coolant_control.

  Part of open-genmitsu. GPLv3.
*/
#ifndef AIR_ASSIST_GD32_H
#define AIR_ASSIST_GD32_H

/* Refresh the PA11 air-assist / relay output from the current spindle + coolant
   state. Idempotent + cheap; call from the main loop (spindle_set_state on
   M3/M4/M5, plus the idle hook as an abort/reset/coolant safety net). Drives
   PA11 atomically (BOP set / BC clear — no read-modify-write, safe against the
   stepper ISR sharing GPIOA). */
void air_assist_gd32_update(void);

#endif /* AIR_ASSIST_GD32_H */