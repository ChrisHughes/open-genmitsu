/*
  board_panel.h — 3018-ProVer-V2 offline-panel key ladder (board profile).

  Machine-specific data lives here (spec 10 §4b/§4c): the analog keypad's
  measured tap voltages. Owner bench-measured each key on 2026-12-11 (spec 18
  §3.3 RESOLVED — the scan IS the PB0/ADC0-ch8 resistor divider, 12-bit). The
  nine readings sit on a ~410-count, 10-tap ladder (keys occupy taps 2..10):

      BACK/ENTER ~809   SELECT ~1206   STEP ~1652   Z- ~2049   Z+ ~2447
      X+ ~2814          X- ~3259       Y- ~3660     Y+ ~4095

  The pure decode logic is features/keypad.c; this header only supplies the
  table + tolerance for it.
*/
#ifndef BOARD_PANEL_H
#define BOARD_PANEL_H

#include <stdint.h>
#include "keypad.h"

/* Nominal 12-bit ADC count per key tap (PB0 / ADC0 ch8). */
static const uint16_t k_board_key_adc[] = {
  /* BACK/ENTER, SELECT, STEP, Z-, Z+, X+, X-, Y-, Y+ */
  809, 1206, 1652, 2049, 2447, 2814, 3259, 3660, 4095,
};

/* Logical key per tap (parallel to k_board_key_adc). */
static const key_id_t k_board_key_id[] = {
  KEY_BACK, KEY_SELECT, KEY_STEP, KEY_Z_MINUS, KEY_Z_PLUS,
  KEY_X_PLUS, KEY_X_MINUS, KEY_Y_MINUS, KEY_Y_PLUS,
};

/* Match window. Tap spacing is ~367..446 counts; +/-150 keeps every tap's
   window disjoint (worst gap >= ~67 counts) while tolerating ADC noise and
   resistor drift. The idle/no-key line rests at 0 (owner bench-confirmed
   2026-12-11), far below the lowest tap window (BACK/ENTER 659..959), so an
   unpressed panel decodes to KEY_NONE. */
#define BOARD_KEY_LADDER_TOL 150u

/* Ready-to-use ladder descriptor for keypad_decode(). */
#define BOARD_KEY_LADDER                                                 \
  {                                                                       \
    k_board_key_adc, k_board_key_id,                                      \
    (uint8_t)(sizeof(k_board_key_adc) / sizeof(k_board_key_adc[0])),      \
    BOARD_KEY_LADDER_TOL                                                  \
  }

#endif /* BOARD_PANEL_H */