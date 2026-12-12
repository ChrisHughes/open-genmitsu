/*
  keypad.h — offline-panel analog resistor-ladder keypad decode.

  The 3018-ProVer-V2 offline panel's keys are a resistive-divider ladder on
  PB0 (ADC0 channel 8): each key taps the ladder at a distinct voltage, so one
  12-bit ADC reading identifies which key is down. This module is the PURE
  decode half (ADC count -> logical key); the board profile supplies the
  measured ladder table (hal/board/<board>/board_panel.h) and the HAL
  (hal/gd32f103/adc_gd32.c) supplies the raw reading. No register/GPIO/board
  deps here, so it is host-unit-testable (test/host/test_keypad.c).

  Part of open-genmitsu. GPLv3.
*/
#ifndef KEYPAD_H
#define KEYPAD_H

#include <stdint.h>
#include <stddef.h>   /* NULL */

#ifdef __cplusplus
extern "C" {
#endif

/* Logical keys on the panel ladder (owner bench-labelled 2026-12-11). */
typedef enum {
  KEY_NONE = 0,   /**< No key, or the reading matches no tap. */
  KEY_BACK,       /**< BACK/ENTER key. */
  KEY_SELECT,     /**< SELECT key. */
  KEY_STEP,       /**< STEP key (jog increment). */
  KEY_Z_MINUS,    /**< Z- key. */
  KEY_Z_PLUS,     /**< Z+ key. */
  KEY_X_PLUS,     /**< X+ key. */
  KEY_X_MINUS,    /**< X- key. */
  KEY_Y_MINUS,    /**< Y- key. */
  KEY_Y_PLUS,     /**< Y+ key. */
} key_id_t;

/* A ladder decode table: parallel arrays pairing each logical key with the
   nominal 12-bit ADC count its tap produces, plus a match tolerance. */
typedef struct {
  const uint16_t *adc;   /**< nominal ADC count per tap. */
  const key_id_t *key;   /**< logical key per tap. */
  uint8_t         count; /**< number of taps. */
  uint16_t        tol;   /**< match window (+/- counts) around each tap. */
} keypad_ladder_t;

/**
 * Pure decode: map a raw ADC reading to the logical key whose tap is nearest
 * and within `tol` counts; KEY_NONE otherwise (no key, between taps, noise).
 * @param ladder decode table (board-supplied).
 * @param adc    raw 12-bit ADC reading.
 * @return the matching key_id_t, or KEY_NONE.
 */
key_id_t keypad_decode(const keypad_ladder_t *ladder, uint32_t adc);

#ifdef __cplusplus
}
#endif

#endif /* KEYPAD_H */