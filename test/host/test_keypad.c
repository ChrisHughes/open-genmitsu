/*
  test_keypad.c — host unit test for the pure panel ladder decode.

  Validates keypad_decode() against the 3018-ProVer-V2 board ladder table
  (hal/board/3018_prover_v2/board_panel.h; owner bench-measured 2026-12-11,
  spec 18 §3.3 resolved): every measured tap decodes to its key, readings near
  a tap (ADC noise) still decode, and mid-gap / out-of-range readings decode to
  KEY_NONE. No hardware required.

  Part of open-genmitsu. GPLv3.
*/
#include <stdint.h>
#include <stdio.h>
#include "keypad.h"
#include "board_panel.h"

static int g_checks = 0, g_fail = 0;
static void check_key(const char *what, key_id_t exp, key_id_t act)
{
  g_checks++;
  if (exp == act) {
    printf("  ok:   %s\n", what);
  } else {
    printf("  FAIL: %s (got %d, want %d)\n", what, (int)act, (int)exp);
    g_fail++;
  }
}

int main(void)
{
  printf("== keypad ladder decode (host) ==\n");
  keypad_ladder_t lad = BOARD_KEY_LADDER;

  /* Every bench-measured tap decodes to its key. */
  check_key("809  -> BACK",   KEY_BACK,    keypad_decode(&lad, 809));
  check_key("1206 -> SELECT", KEY_SELECT,  keypad_decode(&lad, 1206));
  check_key("1652 -> STEP",   KEY_STEP,    keypad_decode(&lad, 1652));
  check_key("2049 -> Z-",     KEY_Z_MINUS, keypad_decode(&lad, 2049));
  check_key("2447 -> Z+",     KEY_Z_PLUS,  keypad_decode(&lad, 2447));
  check_key("2814 -> X+",     KEY_X_PLUS,  keypad_decode(&lad, 2814));
  check_key("3259 -> X-",     KEY_X_MINUS, keypad_decode(&lad, 3259));
  check_key("3660 -> Y-",     KEY_Y_MINUS, keypad_decode(&lad, 3660));
  check_key("4095 -> Y+",     KEY_Y_PLUS,  keypad_decode(&lad, 4095));

  /* ADC noise around a tap still decodes (within the +/-150 window). */
  check_key("849  -> BACK (noise)",   KEY_BACK,    keypad_decode(&lad, 809 + 40));
  check_key("4055 -> Y+ (noise)",     KEY_Y_PLUS,  keypad_decode(&lad, 4095 - 40));
  check_key("1989 -> Z- (noise)",     KEY_Z_MINUS, keypad_decode(&lad, 2049 - 60));

  /* Mid-gap and out-of-range readings decode to KEY_NONE. */
  check_key("0    -> NONE", KEY_NONE, keypad_decode(&lad, 0));
  check_key("200  -> NONE", KEY_NONE, keypad_decode(&lad, 200));
  check_key("1000 -> NONE (gap)",  KEY_NONE, keypad_decode(&lad, 1000));
  check_key("2630 -> NONE (gap)",  KEY_NONE, keypad_decode(&lad, 2630));

  printf("-- %d/%d checks passed --\n", g_checks - g_fail, g_checks);
  return g_fail ? 1 : 0;
}