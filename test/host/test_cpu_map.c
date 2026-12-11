/*
  test_cpu_map.c — host unit tests for the grbl cpu_map GPIO-compat layer
  (hal/gd32f103/cpu_map_gd32.h, ledger A18).

  Validates the pure pin-mapping logic — that the STEP/DIRECTION/LIMIT/PROBE/
  COOLANT/STEPPERS_DISABLE masks and bit positions derived from board_config.h
  match the resolved 3018-ProVer-V2 pin map — without touching any register.
  (The register access itself is bench-verified; this pins the mapping math.)

  Part of open-genmitsu. GPLv3.
*/
#include <stdio.h>
#include <stdint.h>

#include "cpu_map_gd32.h"

static int g_checks = 0;
static int g_failed = 0;

#define CHECK(cond, msg) \
  do { \
    g_checks++; \
    if (!(cond)) { \
      g_failed++; \
      printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, msg); \
    } \
  } while (0)

/* Step/dir/enable — resolved T1 trace: X=PA2/PA5, Y=PA3/PA6, Z=PA4/PA7, en=PA15. */
static void test_step_direction(void)
{
  printf("test_step_direction\n");
  CHECK(X_STEP_BIT == 2, "X step = PA2");
  CHECK(Y_STEP_BIT == 3, "Y step = PA3");
  CHECK(Z_STEP_BIT == 4, "Z step = PA4");
  CHECK(STEP_MASK == ((1<<2)|(1<<3)|(1<<4)), "STEP_MASK = bits 2,3,4 (0x1C)");
  CHECK(X_DIRECTION_BIT == 5, "X dir = PA5");
  CHECK(Y_DIRECTION_BIT == 6, "Y dir = PA6");
  CHECK(Z_DIRECTION_BIT == 7, "Z dir = PA7");
  CHECK(DIRECTION_MASK == ((1<<5)|(1<<6)|(1<<7)), "DIRECTION_MASK = bits 5,6,7 (0xE0)");
  CHECK(STEPPERS_DISABLE_BIT == 15, "stepper enable = PA15");
  CHECK(STEPPERS_DISABLE_MASK == (1<<15), "STEPPERS_DISABLE_MASK = bit 15");
}

/* Limits PB6/7/8 + probe PB3 (bench-verified M1). The limit pins are presented
   to grbl via the uint8 shift-compat (ledger A18): grbl sees bits 0/1/2, mapped
   from physical PB6/7/8 by LIMIT_SHIFT. Probe (PB3, bit 3) needs no shift. */
static void test_limits_probe(void)
{
  printf("test_limits_probe\n");
  CHECK(LIMIT_SHIFT == 6, "limit shift base = PB6 (lowest limit pin)");
  CHECK(X_LIMIT_BIT == 0, "X limit -> grbl bit 0 (physical PB6)");
  CHECK(Y_LIMIT_BIT == 1, "Y limit -> grbl bit 1 (physical PB7)");
  CHECK(Z_LIMIT_BIT == 2, "Z limit -> grbl bit 2 (physical PB8)");
  CHECK(LIMIT_MASK == 0x07, "LIMIT_MASK = 0x07 (shifted low-byte view)");
  CHECK(PROBE_BIT == 3, "probe = PB3");
  CHECK(PROBE_MASK == (1<<3), "PROBE_MASK = bit 3");
}

/* Coolant-class output = air-assist relay PA11 (the M4 reverse-relay goal). */
static void test_coolant_air(void)
{
  printf("test_coolant_air\n");
  CHECK(COOLANT_FLOOD_BIT == 11, "coolant-flood maps to air-assist PA11");
  CHECK((1<<COOLANT_FLOOD_BIT) == (1<<11), "coolant-flood bit = 11");
}

/* Control pins are disabled on this board (buttons live on the v2 panel):
   CONTROL_PIN must read as "all released" (high) so nothing is actuated. */
static void test_control_disabled(void)
{
  printf("test_control_disabled\n");
  uint8_t released = (uint8_t)((CONTROL_PIN & CONTROL_MASK) ^ CONTROL_MASK);
  CHECK(released == 0, "control reads all-released (no phantom button press)");
}

/* Z-limit uint8 shift-compat (ledger A18): prove the fix. grbl's limits.c keeps
   limit state in uint8_t and get_limit_pin_mask() RETURNS uint8_t
   (settings.c:335), targeting the Uno (limits PB1/2/3). Physical Z limit = PB8
   (bit 8): the UNFIXED mapping (Z_LIMIT_BIT=8) overflows uint8_t -> 0 (Z dead).
   The shifted view must (a) keep every limit mask inside 8 bits, and (b) map a
   physical PB8 trigger to grbl's Z_AXIS bit. We replicate limits_get_state()'s
   core with a simulated IDR (the host cannot deref GPIOB_IDR), using $5=1
   (vendor default, invert set -> limits.c skips the `pin ^= LIMIT_MASK` XOR;
   bench-verified M1 idle=0 / triggered=1). */
static uint8_t sim_limits_get_state(uint32_t idr)
{
  uint8_t pin = (uint8_t)((idr >> LIMIT_SHIFT) & LIMIT_MASK);
  uint8_t limit_state = 0;
  if (pin & (1 << X_LIMIT_BIT)) { limit_state |= (1 << 0); }  /* X_AXIS */
  if (pin & (1 << Y_LIMIT_BIT)) { limit_state |= (1 << 1); }  /* Y_AXIS */
  if (pin & (1 << Z_LIMIT_BIT)) { limit_state |= (1 << 2); }  /* Z_AXIS */
  return limit_state;
}

static void test_zlimit_shift_compat(void)
{
  printf("test_zlimit_shift_compat\n");

  /* (a) No uint8 overflow: every limit pin mask fits in a uint8_t. */
  CHECK(((uint8_t)(1 << X_LIMIT_BIT)) == (1 << X_LIMIT_BIT), "X limit mask fits uint8");
  CHECK(((uint8_t)(1 << Y_LIMIT_BIT)) == (1 << Y_LIMIT_BIT), "Y limit mask fits uint8");
  CHECK(((uint8_t)(1 << Z_LIMIT_BIT)) == (1 << Z_LIMIT_BIT), "Z limit mask fits uint8 (the fix)");
  /* Document the bug the fix prevents: the raw physical bit 8 overflows uint8. */
  CHECK(((uint8_t)(1 << 8)) == 0, "raw 1<<8 (unfixed Z_LIMIT_BIT) overflows uint8 -> 0");

  /* (b) Homology: each physical limit pin maps to the right grbl axis bit. */
  CHECK(sim_limits_get_state(1u << 6) == (1 << 0), "physical PB6 trigger -> grbl X_AXIS");
  CHECK(sim_limits_get_state(1u << 7) == (1 << 1), "physical PB7 trigger -> grbl Y_AXIS");
  CHECK(sim_limits_get_state(1u << 8) == (1 << 2), "physical PB8 trigger -> grbl Z_AXIS (Z limit/homing alive)");
  CHECK(sim_limits_get_state((1u << 6) | (1u << 8)) == ((1 << 0) | (1 << 2)), "multi-axis X+Z trigger maps correctly");
  CHECK(sim_limits_get_state(0) == 0, "all-idle -> no limit triggered");
}

/* Per-axis invert baseline (board_config.h, ledger A14). The board wiring
   inversion masks are OR'd into grbl's $2/$3 by st_generate_step_dir_invert_masks()
   (stepper_gd32.c) as an always-on hardware compensation. Validate the mask math
   + the composition onto the dir/step pin masks (replicating the engine loop, as
   with sim_limits_get_state above — the engine itself is ARM-only). */
static uint8_t sim_port_invert_mask(uint8_t axis_mask,
                                    uint8_t x_pin, uint8_t y_pin, uint8_t z_pin)
{
  uint8_t mask = 0;
  if ((axis_mask >> 0) & 1) { mask |= (uint8_t)(1u << x_pin); }
  if ((axis_mask >> 1) & 1) { mask |= (uint8_t)(1u << y_pin); }
  if ((axis_mask >> 2) & 1) { mask |= (uint8_t)(1u << z_pin); }
  return mask;
}

static void test_axis_inversion(void)
{
  printf("test_axis_inversion\n");
  /* Current board knobs (owner bench 2026-12-10): no step/dir inversion baseline
     (A14 resolved to "no firmware compensation" — Z reads correct with the Z-dir
     knob at 0). Validate the mask math + $2/$3 composition still work. */
  CHECK(BOARD_STEP_INVERT_AXIS_MASK == 0x00, "board step invert baseline = none");
  CHECK(BOARD_DIR_INVERT_AXIS_MASK == 0x00, "board dir invert baseline = none (A14)");
  /* Engine composition: board baseline alone inverts nothing. */
  CHECK(sim_port_invert_mask((uint8_t)(0u | BOARD_DIR_INVERT_AXIS_MASK),
                             X_DIRECTION_BIT, Y_DIRECTION_BIT, Z_DIRECTION_BIT) == 0,
        "board dir baseline (none) -> no dir pins inverted");
  /* $2/$3 still compose on top: $3 bit2 (Z) inverts the Z dir pin (PA7) at runtime. */
  CHECK(sim_port_invert_mask((uint8_t)((1u << 2) | BOARD_DIR_INVERT_AXIS_MASK),
                             X_DIRECTION_BIT, Y_DIRECTION_BIT, Z_DIRECTION_BIT)
        == (uint8_t)(1u << Z_DIRECTION_BIT),
        "$3 Z inverts Z dir pin (PA7) at runtime");
  /* Step baseline is independent + currently none. */
  CHECK(sim_port_invert_mask((uint8_t)(0u | BOARD_STEP_INVERT_AXIS_MASK),
                             X_STEP_BIT, Y_STEP_BIT, Z_STEP_BIT) == 0,
        "no board step inversion -> no step pins inverted");
}

int main(void)
{
  printf("== cpu_map GPIO-compat unit tests (host) ==\n");
  test_step_direction();
  test_limits_probe();
  test_coolant_air();
  test_control_disabled();
  test_zlimit_shift_compat();
  test_axis_inversion();
  printf("-- %d/%d checks passed --\n", g_checks - g_failed, g_checks);
  return g_failed ? 1 : 0;
}