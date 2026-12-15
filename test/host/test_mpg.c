/*
  test_mpg.c — host unit test for the MPG pendant decode core
  (features/mpg/mpg.c). Pure logic — no hardware, no register stubs
  (MPG discovery, 2026-12-12).

  Covers:
    - 1X decode (stock parity): counts ONLY on the B falling edge; sign from
      the A level; a full B cycle nets +/-1; repeated samples idempotent.
    - 4X decode: the full quadrature state table — both directions net +/-4
      per full cycle, illegal jumps (both channels changing at once) count 0,
      repeated samples idempotent.
    - Selection decode: one-hot ACTIVE-LOW — exactly one LOW line selects;
      zero or multiple LOW = none (axis MPG_AXIS_NONE / mult 0).

  Part of open-genmitsu. GPLv3.
*/
#include <stdio.h>
#include "mpg.h"

static int g_checks;
static int g_fails;

static void check(int cond, const char *what)
{
  g_checks++;
  if (!cond) {
    g_fails++;
    printf("  FAIL: %s\n", what);
  }
}

/* ---- 1X decode (stock parity) ---- */
static void test_1x(void)
{
  mpg_quad_t q;
  mpg_quad_reset(&q);
  check(q.a_last == 1 && q.b_last == 1, "1X: reset = rest levels (both high)");

  /* Idle: repeated rest samples never count. */
  check(mpg_quad_update(&q, 1, 1, MPG_DECODE_1X) == 0, "1X: rest sample = 0");

  /* Cycle A (A high through the B fall): nets +1.
     (1,1) -> (1,0) B falls w/ A=1 -> +1
           -> (0,0) A falls, B still low -> 0
           -> (0,1) B rises              -> 0
           -> (1,1) A rises              -> 0  */
  check(mpg_quad_update(&q, 1, 0, MPG_DECODE_1X) == 1,  "1X: B falling w/ A=1 -> +1");
  check(mpg_quad_update(&q, 0, 0, MPG_DECODE_1X) == 0,  "1X: A falling (B low) -> 0");
  check(mpg_quad_update(&q, 0, 1, MPG_DECODE_1X) == 0,  "1X: B rising -> 0");
  check(mpg_quad_update(&q, 1, 1, MPG_DECODE_1X) == 0,  "1X: A rising -> 0");

  /* Cycle B (A low through the B fall): nets -1.
     (1,1) -> (0,1) A falls, B high -> 0
           -> (0,0) B falls w/ A=0 -> -1
           -> (1,0) A rises, B still low -> 0
           -> (1,1) B rises              -> 0  */
  check(mpg_quad_update(&q, 0, 1, MPG_DECODE_1X) == 0,  "1X: A falling, B high -> 0");
  check(mpg_quad_update(&q, 0, 0, MPG_DECODE_1X) == -1, "1X: B falling w/ A=0 -> -1");
  check(mpg_quad_update(&q, 1, 0, MPG_DECODE_1X) == 0,  "1X: A rising, B low -> 0");
  check(mpg_quad_update(&q, 1, 1, MPG_DECODE_1X) == 0,  "1X: B rising -> 0");

  /* Idempotence: re-feeding the same levels adds nothing. */
  mpg_quad_reset(&q);
  check(mpg_quad_update(&q, 1, 0, MPG_DECODE_1X) == 1, "1X: first B-fall sample -> +1");
  check(mpg_quad_update(&q, 1, 0, MPG_DECODE_1X) == 0, "1X: same sample again -> 0");
}

/* ---- 4X decode (full quadrature) ---- */
static void test_4x(void)
{
  mpg_quad_t q;
  mpg_quad_reset(&q);   /* rest = 11 */

  /* Full cycle one way: 11 -> 10 -> 00 -> 01 -> 11 = +1 each = net +4. */
  int sum = 0;
  sum += mpg_quad_update(&q, 1, 0, MPG_DECODE_4X);
  sum += mpg_quad_update(&q, 0, 0, MPG_DECODE_4X);
  sum += mpg_quad_update(&q, 0, 1, MPG_DECODE_4X);
  sum += mpg_quad_update(&q, 1, 1, MPG_DECODE_4X);
  check(sum == 4, "4X: full cycle (11->10->00->01->11) nets +4");

  /* Full cycle the other way: 11 -> 01 -> 00 -> 10 -> 11 = -1 each = -4. */
  sum = 0;
  sum += mpg_quad_update(&q, 0, 1, MPG_DECODE_4X);
  sum += mpg_quad_update(&q, 0, 0, MPG_DECODE_4X);
  sum += mpg_quad_update(&q, 1, 0, MPG_DECODE_4X);
  sum += mpg_quad_update(&q, 1, 1, MPG_DECODE_4X);
  check(sum == -4, "4X: reverse cycle nets -4");

  /* Illegal jumps (both channels change at once) count 0, never guess. */
  mpg_quad_reset(&q);                       /* 11 */
  check(mpg_quad_update(&q, 0, 0, MPG_DECODE_4X) == 0, "4X: 11->00 illegal = 0");
  check(mpg_quad_update(&q, 1, 1, MPG_DECODE_4X) == 0, "4X: 00->11 illegal = 0");
  /* Diagonal 01 <-> 10 also illegal: set up 01 legally, then jump. */
  mpg_quad_reset(&q);
  mpg_quad_update(&q, 1, 0, MPG_DECODE_4X); /* 11 -> 10 */
  check(mpg_quad_update(&q, 0, 1, MPG_DECODE_4X) == 0, "4X: 10->01 diagonal illegal = 0");

  /* Idempotence. */
  mpg_quad_reset(&q);
  check(mpg_quad_update(&q, 1, 0, MPG_DECODE_4X) == 1, "4X: first edge -> +1");
  check(mpg_quad_update(&q, 1, 0, MPG_DECODE_4X) == 0, "4X: same sample again -> 0");
}

/* ---- Selection decode (one-hot, active-LOW) ---- */
static void test_selection(void)
{
  /* Axis: exactly one LOW selects. */
  check(mpg_axis_decode(1, 1, 1) == MPG_AXIS_NONE, "axis: none low -> NONE");
  check(mpg_axis_decode(0, 1, 1) == MPG_AXIS_X,    "axis: X low -> X");
  check(mpg_axis_decode(1, 0, 1) == MPG_AXIS_Y,    "axis: Y low -> Y");
  check(mpg_axis_decode(1, 1, 0) == MPG_AXIS_Z,    "axis: Z low -> Z");
  check(mpg_axis_decode(0, 0, 1) == MPG_AXIS_NONE, "axis: two low -> NONE (fault)");
  check(mpg_axis_decode(0, 0, 0) == MPG_AXIS_NONE, "axis: all low -> NONE (fault)");

  /* Step multiplier: exactly one LOW selects. */
  check(mpg_mult_decode(1, 1, 1) == 0,   "mult: none low -> 0");
  check(mpg_mult_decode(0, 1, 1) == 1,   "mult: x1 low -> 1");
  check(mpg_mult_decode(1, 0, 1) == 10,  "mult: x10 low -> 10");
  check(mpg_mult_decode(1, 1, 0) == 100, "mult: x100 low -> 100");
  check(mpg_mult_decode(0, 1, 0) == 0,   "mult: two low -> 0 (fault)");
}

/* ---- Emission throttle (owner bench 2026-12-13, finding 6) ----
   Stock parity: counts that outrun the machine are DROPPED (never banked),
   so the axes stop almost immediately when the wheel stops. The clamp must
   never exceed the cap, must be sign-preserving, and must drop everything
   on nonsense inputs rather than guess. */
static void test_throttle(void)
{
  check(mpg_throttle(0, 0.01f, 1.0f) == 0,      "throttle: zero counts no-op");
  check(mpg_throttle(5, 0.01f, 1.0f) == 5,      "throttle: below cap passes");
  check(mpg_throttle(-5, 0.01f, 1.0f) == -5,    "throttle: negative below cap passes");
  check(mpg_throttle(100, 0.01f, 1.0f) == 100,  "throttle: exactly at cap passes");
  check(mpg_throttle(500, 0.01f, 1.0f) == 100,  "throttle: floor to cap (500 -> 100)");
  check(mpg_throttle(-500, 0.01f, 1.0f) == -100,"throttle: negative floor to cap");
  check(mpg_throttle(150, 1.0f, 1.0f) == 1,     "throttle: 1.5 counts -> 1 (floor)");
  check(mpg_throttle(50, 1.0f, 0.5f) == 0,      "throttle: cap < 1 count drops all");
  check(mpg_throttle(50, 0.0f, 1.0f) == 0,      "throttle: zero mm_per_count drops all");
  check(mpg_throttle(50, 0.01f, 0.0f) == 0,     "throttle: zero cap drops all");
  check(mpg_throttle(50, -1.0f, 1.0f) == 0,     "throttle: negative mm_per_count drops all");
  check(mpg_throttle(50, 0.01f, -1.0f) == 0,    "throttle: negative cap drops all");
}

int main(void)
{
  test_1x();
  test_4x();
  test_selection();
  test_throttle();
  printf("-- %d/%d checks passed --\n", g_checks - g_fails, g_checks);
  return g_fails ? 1 : 0;
}