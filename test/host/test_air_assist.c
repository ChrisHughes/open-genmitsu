/*
  test_air_assist.c — host unit tests for the air-assist relay mapping.

  Runs on the host (no hardware): exercises the pure mapping across every mode
  and the HAL-bound apply() through a mock write sink — the "unit-testable with
  mock classes / simulated hardware" requirement (docs/spec/10, project goals).

  Part of open-genmitsu. GPLv3.
*/
#include <stdio.h>

#include "air_assist.h"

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

/* Mock HAL write sink: records what apply() would drive on the pin. */
static bool g_mock_energised = false;
static int  g_mock_writes = 0;
static void mock_write(bool energised) { g_mock_energised = energised; g_mock_writes++; }

static air_assist_inputs_t in(bool cw, bool ccw, bool flood, bool mist)
{
  air_assist_inputs_t s = { cw, ccw, flood, mist };
  return s;
}

static void test_off(void)
{
  printf("test_off\n");
  CHECK(air_assist_compute(AIR_ASSIST_OFF, in(true, false, false, false)) == false, "OFF: M3 off");
  CHECK(air_assist_compute(AIR_ASSIST_OFF, in(false, true, false, false)) == false, "OFF: M4 off");
  CHECK(air_assist_compute(AIR_ASSIST_OFF, in(false, false, true, false)) == false, "OFF: M8 off");
}

static void test_laser(void)
{
  printf("test_laser\n");
  /* Stock coupling: any spindle-on energises the output. */
  CHECK(air_assist_compute(AIR_ASSIST_LASER, in(true, false, false, false)) == true, "LASER: M3 on");
  CHECK(air_assist_compute(AIR_ASSIST_LASER, in(false, true, false, false)) == true, "LASER: M4 on");
  CHECK(air_assist_compute(AIR_ASSIST_LASER, in(false, false, false, false)) == false, "LASER: M5 off");
  CHECK(air_assist_compute(AIR_ASSIST_LASER, in(false, false, true, false)) == false, "LASER: M8 alone off");
}

static void test_relay_fwd_rev(void)
{
  printf("test_relay_fwd_rev\n");
  /* Our board: M4 (reverse) drives the relay; M3 does not. */
  CHECK(air_assist_compute(AIR_ASSIST_RELAY_FWD_REV, in(false, true, false, false)) == true, "RELAY: M4 on");
  CHECK(air_assist_compute(AIR_ASSIST_RELAY_FWD_REV, in(true, false, false, false)) == false, "RELAY: M3 off");
  CHECK(air_assist_compute(AIR_ASSIST_RELAY_FWD_REV, in(false, false, false, false)) == false, "RELAY: M5 off");
  CHECK(air_assist_compute(AIR_ASSIST_RELAY_FWD_REV, in(false, false, true, false)) == false, "RELAY: M8 alone off");
}

static void test_m8_follow(void)
{
  printf("test_m8_follow\n");
  CHECK(air_assist_compute(AIR_ASSIST_M8_FOLLOW, in(false, false, true, false)) == true, "M8_FOLLOW: M8 on");
  CHECK(air_assist_compute(AIR_ASSIST_M8_FOLLOW, in(false, false, false, false)) == false, "M8_FOLLOW: M9 off");
  CHECK(air_assist_compute(AIR_ASSIST_M8_FOLLOW, in(true, false, false, false)) == false, "M8_FOLLOW: M3 alone off");
}

static void test_apply_mock(void)
{
  printf("test_apply_mock\n");
  g_mock_energised = false; g_mock_writes = 0;
  air_assist_apply(AIR_ASSIST_RELAY_FWD_REV, in(false, true, false, false), mock_write);
  CHECK(g_mock_writes == 1, "apply: wrote once");
  CHECK(g_mock_energised == true, "apply: M4 energises via mock");

  g_mock_energised = true; g_mock_writes = 0;
  air_assist_apply(AIR_ASSIST_RELAY_FWD_REV, in(true, false, false, false), mock_write);
  CHECK(g_mock_energised == false, "apply: M3 de-energises via mock");

  /* NULL write fn must be a safe no-op (not a crash). */
  g_mock_writes = 0;
  air_assist_apply(AIR_ASSIST_OFF, in(true, false, false, false), NULL);
  CHECK(g_mock_writes == 0, "apply: NULL write fn is a no-op");
}

int main(void)
{
  printf("== air_assist unit tests (host, mocked HAL) ==\n");
  test_off();
  test_laser();
  test_relay_fwd_rev();
  test_m8_follow();
  test_apply_mock();
  printf("-- %d/%d checks passed --\n", g_checks - g_failed, g_checks);
  return g_failed ? 1 : 0;
}