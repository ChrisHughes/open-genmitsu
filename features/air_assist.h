/*
  air_assist.h — air-assist / direction-reverse-relay output mapping.

  Clean-room reimplementation of the vendor's PA11 air-assist coupling,
  generalised per docs/spec/10 §4.1 (AIRASSIST_MODE) and the project goal of
  re-using the air-assist output to drive a direction-reverse relay (M4).

  The pure mapping lives in air_assist_compute(); the HAL-bound
  air_assist_apply() takes an injected write function so it is unit-testable
  on the host with a mock — no hardware required.

  Part of open-genmitsu. GPLv3.
*/
#ifndef AIR_ASSIST_H
#define AIR_ASSIST_H

#include <stdbool.h>
#include <stddef.h>   /* NULL */

#ifdef __cplusplus
extern "C" {
#endif

/* Air-assist output modes (board-profile default + runtime $ setting). */
typedef enum {
  AIR_ASSIST_OFF = 0,       /**< Output never energised. */
  AIR_ASSIST_LASER,         /**< Stock coupling: any spindle-on (M3 or M4) energises. */
  AIR_ASSIST_RELAY_FWD_REV, /**< M4 (CCW/reverse) energises the relay; M3 (CW) does not. */
  AIR_ASSIST_M8_FOLLOW      /**< Flood coolant (M8) energises; M9 does not. */
} air_assist_mode_t;

/* Spindle / coolant state driving the output (grbl planner condition-flag bits). */
typedef struct {
  bool spindle_cw;    /**< M3 — spindle clockwise. */
  bool spindle_ccw;   /**< M4 — spindle counter-clockwise (reverse). */
  bool coolant_flood; /**< M8 — flood coolant. */
  bool coolant_mist;  /**< M7 — mist coolant. */
} air_assist_inputs_t;

/* HAL seam: drive the air-assist output pin (true = energised). */
typedef void (*air_assist_write_fn)(bool energised);

/**
 * Pure mapping: compute the air-assist output state for a mode + inputs.
 * @param mode output mapping mode.
 * @param in   spindle/coolant state.
 * @return true if the output should be energised.
 */
bool air_assist_compute(air_assist_mode_t mode, air_assist_inputs_t in);

/**
 * HAL-bound apply: compute and drive the output through an injected write fn.
 * The function pointer keeps this unit-testable on the host with a mock sink.
 */
void air_assist_apply(air_assist_mode_t mode, air_assist_inputs_t in, air_assist_write_fn write);

#ifdef __cplusplus
}
#endif

#endif /* AIR_ASSIST_H */