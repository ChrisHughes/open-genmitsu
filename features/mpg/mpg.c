/*
  mpg.c — see mpg.h. Pure decode, no hardware, no grbl.

  Part of open-genmitsu. GPLv3.
*/
#include "mpg.h"

void mpg_quad_reset(mpg_quad_t *q)
{
  /* The pendant's rest levels: both channels idle HIGH (pull-ups). */
  q->a_last = 1;
  q->b_last = 1;
}

int mpg_quad_update(mpg_quad_t *q, int a, int b, mpg_decode_mode_t mode)
{
  const uint8_t a_now = (a != 0) ? 1u : 0u;
  const uint8_t b_now = (b != 0) ? 1u : 0u;
  int delta = 0;

  if (mode == MPG_DECODE_1X) {
    /* Stock parity (spec 00 audit of FUN_0800B91C): count on the B falling
       edge only (B: 1 -> 0); the A level at that instant sets the direction.
       One count per full B cycle — the resolution the stock firmware uses. */
    if (q->b_last && !b_now) {
      delta = a_now ? 1 : -1;
    }
  } else {
    /* 4X: standard quadrature state table over the 2-bit (A<<1 | B) state.
       The legal single-step cycle is 00 -> 01 -> 11 -> 10 -> 00 (+1); the
       reverse direction is -1. Illegal jumps (00 <-> 11, 01 <-> 10 — both
       channels changed at once, i.e. a missed edge or noise) count 0: never
       guess a direction. */
    static const int8_t k_step[4][4] = {
      /*          to: 00   01   10   11 */
      /* from 00 */ {  0,  1,  -1,   0 },
      /*      01 */ { -1,   0,   0,  1 },
      /*      10 */ {  1,   0,   0, -1 },
      /*      11 */ {  0,  -1,   1,  0 },
    };
    const uint8_t prev = (uint8_t)((q->a_last << 1) | q->b_last);
    const uint8_t now  = (uint8_t)((a_now << 1) | b_now);
    delta = (int)k_step[prev][now];
  }

  q->a_last = a_now;
  q->b_last = b_now;
  return delta;
}

int mpg_axis_decode(int x_lvl, int y_lvl, int z_lvl)
{
  const int sel = (!x_lvl) + (!y_lvl) + (!z_lvl);   /* LOW lines = selections */
  if (sel != 1) { return MPG_AXIS_NONE; }           /* 0 = none, 2+ = fault   */
  if (!x_lvl) { return MPG_AXIS_X; }
  if (!y_lvl) { return MPG_AXIS_Y; }
  return MPG_AXIS_Z;
}

int mpg_mult_decode(int x1_lvl, int x10_lvl, int x100_lvl)
{
  const int sel = (!x1_lvl) + (!x10_lvl) + (!x100_lvl);
  if (sel != 1) { return 0; }                       /* none selected / fault  */
  if (!x1_lvl)  { return 1; }
  if (!x10_lvl) { return 10; }
  return 100;
}

/* See mpg.h — stock-parity no-pile-up clamp (owner bench 2026-12-13). */
int32_t mpg_throttle(int32_t counts, float mm_per_count, float cap_mm)
{
  if (counts == 0) { return 0; }
  if (!(mm_per_count > 0.0f) || !(cap_mm > 0.0f)) { return 0; } /* also catches NaN */
  const float cap_counts_f = cap_mm / mm_per_count;
  if (cap_counts_f < 1.0f) { return 0; }             /* cap below one count: drop */
  const int32_t cap_counts = (int32_t)cap_counts_f;  /* floor: never exceed cap */
  if (counts > 0) { return (counts > cap_counts) ? cap_counts : counts; }
  return (counts < -cap_counts) ? -cap_counts : counts;
}