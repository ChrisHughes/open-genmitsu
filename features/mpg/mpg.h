/*
  mpg.h — hardware-agnostic MPG pendant decode: quadrature wheel +
  axis/step selection dials (MPG discovery, 2026-12-12).

  The pendant (owner teardown + bench spike, both 2026-12-12) is a passive
  device: a quadrature encoder (A/B) + two rotary selector dials. This module
  is the pure decode half — no hardware, no grbl, host-unit-testable
  (same discipline as features/ui_adapter):

    - mpg_quad_update(): feed it sampled (A, B) levels, get -1/0/+1 back.
      MPG_DECODE_1X = stock-firmware parity (count on the B falling edge
      only, sign from A — one count per B cycle; spec 00 audit of
      FUN_0800B91C). MPG_DECODE_4X = full quadrature state table (one count
      per A or B edge).

    - mpg_axis_decode() / mpg_mult_decode(): selection-dial decode.
      Bench-verified one-hot, ACTIVE-LOW wiring: the selected line is pulled
      LOW (the dial contact shorts it to GND); at rest the pull-up holds it
      HIGH. Exactly one line LOW selects; zero or multiple LOW = nothing
      selected (safe: no jog).

  LAYERING CONTRACT (spec 10 §4c — HAL strategy; owner reminder 2026-12-12):
    - This module is pin-free and board-free by construction: it decodes
      LEVELS, nothing else.
    - Which MCU pins carry A/B + the selection lines, their polarity, and
      which line means which axis/multiplier are BOARD facts: they live in
      hal/board/<board>/board_config.h. This board (spec 04 §4c/§4d,
      bench-verified 2026-12-12): PA0/PA1 wheel; PC13/14/15 = X/Y/Z;
      PB4/PA12/PB5 = x1/x10/x100; one-hot, ACTIVE-LOW.
    - The one-hot active-low 3+3 line layout is THIS PENDANT's contract
      (owner teardown + live spike). A board with a different pendant
      (2-bit-encoded dials, a 4th axis, active-high wiring) swaps or
      extends these decode functions and/or the glue's polarity
      normalization — the pure, ISR-safe seam stays the same.
    - The multiplier VALUES are the pendant's dial markings, CONFIRMED by the
      owner 2026-12-12: x1 / x10 / x100. The jog DISTANCE base is a flat
      0.01 mm per count (owner: the dial values are "unlikely to be a multiple
      of the stock firmware's 'step' value"), so x1 = 0.01, x10 = 0.1,
      x100 = 1.0 mm per count. That scaling lives in the glue, NOT here — this
      module stays distance-free and decodes the dial to a multiplier only.

  Sign convention: the core's convention is "+1 = A high on a B falling
  edge". Bench-verified 2026-12-12: on this board's wiring that counts
  counter-clockwise, so the HAL glue applies BOARD_MPG_DIR_INVERT (a
  board_config knob — direction is a board fact, HAL strategy) to make
  +1 = clockwise, the owner's expected convention. The stock firmware's
  own sign is undocumented (dirty-agent Q25); the knob keeps
  parity-vs-owner-convention a config choice, not a code edit.

  Part of open-genmitsu. GPLv3.
*/
#ifndef MPG_H
#define MPG_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Axis indices (match the ui_axis_t X/Y/Z ordering for glue convenience). */
#define MPG_AXIS_X 0
#define MPG_AXIS_Y 1
#define MPG_AXIS_Z 2
#define MPG_AXIS_NONE (-1)

/* Decode mode (spec 00 audit; the parity-vs-resolution knob awaits
   dirty-agent Q25 — the stock feed semantics are undocumented). */
typedef enum {
  MPG_DECODE_1X = 0,  /* stock parity: count on the B falling edge only */
  MPG_DECODE_4X       /* full quadrature: count on every A or B edge    */
} mpg_decode_mode_t;

/* Quadrature state: the previous (A, B) levels. Small + opaque; the caller
   owns one instance (typically static in the ISR glue). */
typedef struct {
  uint8_t a_last;
  uint8_t b_last;
} mpg_quad_t;

/* Reset the state to the pendant's rest levels (both channels idle HIGH). */
void mpg_quad_reset(mpg_quad_t *q);

/* Feed one sampled (A, B) level pair (each 0/1; nonzero = high); returns
   -1 / 0 / +1 — the counts this sample adds (0 = no countable edge). Pure
   integer, no state outside *q: ISR-safe. Re-feeding the same levels adds
   0 (idempotent — safe if two EXTI lines fire for one physical edge, or if
   the sample races a further edge). */
int mpg_quad_update(mpg_quad_t *q, int a, int b, mpg_decode_mode_t mode);

/* Selection-dial decode — one-hot, ACTIVE-LOW. Each takes the three raw
   line levels (1 = high/rest, 0 = low/selected). Exactly one line LOW
   selects; zero or multiple LOW = nothing selected (fault-tolerant: never
   guess). mpg_axis_decode returns MPG_AXIS_X/Y/Z or MPG_AXIS_NONE;
   mpg_mult_decode returns 1 / 10 / 100 or 0 (none). */
int mpg_axis_decode(int x_lvl, int y_lvl, int z_lvl);
int mpg_mult_decode(int x1_lvl, int x10_lvl, int x100_lvl);

/* Emission throttle (owner bench 2026-12-13, finding 6): the stock pendant
   never piles up — wheel counts that outrun the machine are dropped, and the
   axes stop almost immediately when the wheel stops. Pure clamp half of that
   parity: limit a count burst to what fits `cap_mm` of travel at
   `mm_per_count` mm per count (floor, sign-preserving). The caller DROPS
   (never banks) the difference |counts - return| and may log it. Nonsense
   inputs (non-positive mm_per_count or cap_mm, or a cap below one count)
   return 0 — drop everything rather than guess. */
int32_t mpg_throttle(int32_t counts, float mm_per_count, float cap_mm);

#ifdef __cplusplus
}
#endif

#endif /* MPG_H */