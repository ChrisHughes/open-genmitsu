/*
  keypad.c — offline-panel ladder decode. See keypad.h. Part of open-genmitsu.
  GPLv3.
*/
#include "keypad.h"

key_id_t keypad_decode(const keypad_ladder_t *ladder, uint32_t adc)
{
  if (ladder == NULL || ladder->count == 0 ||
      ladder->adc == NULL || ladder->key == NULL) {
    return KEY_NONE;
  }

  /* Nearest-tap match within tolerance. The taps are well separated (~410
     counts on this panel), so a nearest-within-window search is enough; a
     reading in a gap (or outside every window) decodes to KEY_NONE. */
  int      best      = -1;
  uint32_t best_diff = ladder->tol + 1u;   /* start outside every window */
  for (uint8_t i = 0; i < ladder->count; i++) {
    uint32_t nominal = ladder->adc[i];
    uint32_t diff    = (adc > nominal) ? (adc - nominal) : (nominal - adc);
    if (diff < best_diff) {
      best_diff = diff;
      best      = (int)i;
    }
  }
  return (best >= 0) ? ladder->key[best] : KEY_NONE;
}