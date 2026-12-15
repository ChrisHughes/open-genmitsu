/*
  test_board_defaults.c — host unit test for the 3018-ProVer-V2 machine
  default block (hal/board/3018_prover_v2/board_defaults.c, spec 08 §5/§6).

  Compiles the REAL board_defaults.c against stubbed grbl settings globals
  (`settings`, GENERIC `defaults` transcribed from grbl defaults.h, and a
  write_global_settings counter). Verifies: generic-detect, seed correctness
  (every baked field + untouched fields), idempotence, user-tweak immunity,
  and $RST=* re-seed.
*/
#include <stdio.h>
#include <string.h>

#include "grbl.h"           /* settings_t, BITFLAG_*, X_AXIS, N_AXIS */
#include "settings.h"       /* extern settings_t settings */
#include "board_defaults.h"
#include "board_config.h"   /* BOARD_HOME_DIR_AXIS_MASK (board-derived $23) */

/* ---- stubs for grbl's settings.c surface ---- */
settings_t settings;

/* GENERIC block, transcribed verbatim from grbl defaults.h (DEFAULTS_GENERIC)
   + settings.c's defaults initializer. Must match the firmware's `defaults`. */
const settings_t defaults = {
  .pulse_microseconds = 10,
  .stepper_idle_lock_time = 25,
  .step_invert_mask = 0,
  .dir_invert_mask = 0,
  .status_report_mask = 1,
  .junction_deviation = 0.01,
  .arc_tolerance = 0.002,
  .rpm_max = 1000.0,
  .rpm_min = 0.0,
  .homing_dir_mask = 0,
  .homing_feed_rate = 25.0,
  .homing_seek_rate = 500.0,
  .homing_debounce_delay = 250,
  .homing_pulloff = 1.0,
  .flags = 0,
  .steps_per_mm[X_AXIS] = 250.0,
  .steps_per_mm[Y_AXIS] = 250.0,
  .steps_per_mm[Z_AXIS] = 250.0,
  .max_rate[X_AXIS] = 500.0,
  .max_rate[Y_AXIS] = 500.0,
  .max_rate[Z_AXIS] = 500.0,
  .acceleration[X_AXIS] = (10.0*60*60),
  .acceleration[Y_AXIS] = (10.0*60*60),
  .acceleration[Z_AXIS] = (10.0*60*60),
  .max_travel[X_AXIS] = (-200.0),
  .max_travel[Y_AXIS] = (-200.0),
  .max_travel[Z_AXIS] = (-200.0),
};

static int g_write_calls = 0;
void write_global_settings(void) { g_write_calls++; }

static int g_checks = 0, g_failed = 0;
#define CHECK(cond, msg) \
  do { g_checks++; if (!(cond)) { g_failed++; \
    printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, msg); } } while (0)

int main(void)
{
  /* 1: generic defaults detected. */
  settings = defaults;
  CHECK(board_settings_are_generic_defaults() == 1, "generic defaults detected");

  /* 2: seed applies the machine block and persists. */
  board_seed_defaults_if_generic();
  CHECK(g_write_calls == 1, "seed persisted once");
  CHECK(settings.steps_per_mm[X_AXIS] == 800.0 &&
        settings.steps_per_mm[Y_AXIS] == 800.0 &&
        settings.steps_per_mm[Z_AXIS] == 800.0, "steps/mm = 800");
  CHECK(settings.max_rate[X_AXIS] == 2000.0 &&
        settings.max_rate[Y_AXIS] == 2000.0 &&
        settings.max_rate[Z_AXIS] == 2000.0, "max rate = 2000");
  CHECK(settings.acceleration[X_AXIS] == 50.0*60.0*60.0 &&
        settings.acceleration[Y_AXIS] == 50.0*60.0*60.0 &&
        settings.acceleration[Z_AXIS] == 50.0*60.0*60.0, "accel = 50 mm/s^2");
  CHECK(settings.max_travel[X_AXIS] == -300.0 &&
        settings.max_travel[Y_AXIS] == -200.0 &&
        settings.max_travel[Z_AXIS] == -80.0, "max travel = -300/-200/-80 (grbl-negative)");
  CHECK(settings.rpm_max == 10000.0, "rpm max = 10000");
  CHECK(settings.homing_dir_mask == BOARD_HOME_DIR_AXIS_MASK,
        "homing dir mask = board-derived mask (X-/Y+/Z+)");
  /* Pin the board-derived value itself: X- (bit0 SET) + Y+ (bit1=0) + Z+
     (bit2=0) = 1. $23 semantics (source-verified limits.c): bit SET = home
     NEGATIVE, bit CLEAR = home POSITIVE. X homes -X; Y homes +Y = BACK and Z
     homes +Z = UP (owner bench 2026-12-14 — finding #2 resolved: the front
     (-Y) limit switch was mechanically bound by an over-length screw AND the
     machine zero is back-left, so Y must home to the back). The old un-benched
     `$23=7` homed Z negative = down toward the workpiece. */
  CHECK(BOARD_HOME_DIR_AXIS_MASK == 1, "BOARD_HOME_DIR_AXIS_MASK == 1 (X-/Y+/Z+)");
  CHECK(settings.homing_feed_rate == 100.0, "homing feed = 100");
  CHECK(settings.homing_pulloff == 2.0, "homing pulloff = 2.0");
  CHECK(bit_istrue(settings.flags, BITFLAG_INVERT_LIMIT_PINS), "$5 limit invert");
  CHECK(bit_istrue(settings.flags, BITFLAG_INVERT_PROBE_PIN), "$6 probe invert");
  CHECK(bit_istrue(settings.flags, BITFLAG_HARD_LIMIT_ENABLE), "$21 hard limits");
  CHECK(bit_istrue(settings.flags, BITFLAG_HOMING_ENABLE), "$22 homing enabled");
  CHECK(!bit_istrue(settings.flags, BITFLAG_INVERT_ST_ENABLE), "$4 stays 0");
  CHECK(!bit_istrue(settings.flags, BITFLAG_SOFT_LIMIT_ENABLE), "$20 stays 0");
  CHECK(!bit_istrue(settings.flags, BITFLAG_LASER_MODE), "$32 stays 0");
  /* untouched fields keep GENERIC values */
  CHECK(settings.pulse_microseconds == 10 && settings.stepper_idle_lock_time == 25,
        "$0/$1 untouched");
  CHECK(settings.step_invert_mask == 0 && settings.dir_invert_mask == 0,
        "$2/$3 stay 0 (Z rides the runtime board mask, A14)");
  CHECK(settings.status_report_mask == 1, "$10 stays 1");
  CHECK(settings.junction_deviation == defaults.junction_deviation &&
        settings.arc_tolerance == defaults.arc_tolerance, "$11/$12 untouched");
  CHECK(settings.homing_seek_rate == 500.0 && settings.homing_debounce_delay == 250,
        "$25/$26 untouched");

  /* 3: seeded settings are no longer 'generic' -> no re-seed. */
  CHECK(board_settings_are_generic_defaults() == 0, "seeded != generic");
  board_seed_defaults_if_generic();
  CHECK(g_write_calls == 1, "second seed is a no-op (idempotent)");

  /* 4: user-tweaked settings are immune. */
  settings = defaults;
  settings.steps_per_mm[X_AXIS] = 100.0;   /* one user tweak */
  CHECK(board_settings_are_generic_defaults() == 0, "tweaked != generic");
  board_seed_defaults_if_generic();
  CHECK(g_write_calls == 1, "user settings not overwritten");
  CHECK(settings.steps_per_mm[X_AXIS] == 100.0, "tweak preserved");

  /* 5: $RST=* simulation — factory reset restores raw generic defaults ->
        the seed must re-apply (machine identity survives $RST=*). */
  settings = defaults;
  CHECK(board_settings_are_generic_defaults() == 1, "post-RST detected generic");
  board_seed_defaults_if_generic();
  CHECK(g_write_calls == 2, "post-RST seed persisted");
  CHECK(settings.steps_per_mm[X_AXIS] == 800.0 &&
        bit_istrue(settings.flags, BITFLAG_HOMING_ENABLE), "post-RST seed correct");

  /* 5b: $23 self-heal (owner 2026-12-13). Boards flashed with an older seed
         carry a stale $23 (e.g. 7) that the generic-default seed path never
         touches. board_heal_homing_dir() must force $23 to the board-derived
         mask and persist — and be a no-op when $23 already matches. */
  settings.homing_dir_mask = 7;               /* simulate a pre-fix flashed board */
  g_write_calls = 0;
  board_heal_homing_dir();
  CHECK(settings.homing_dir_mask == BOARD_HOME_DIR_AXIS_MASK, "heal: stale $23=7 -> board mask");
  CHECK(g_write_calls == 1, "heal: persisted once");
  board_heal_homing_dir();
  CHECK(g_write_calls == 1, "heal: idempotent when $23 already correct");
  /* Heal must run on NON-generic (user-saved) settings too — that is the whole
     point: the seed path is gated on generic defaults, the heal is not. */
  settings = defaults; settings.steps_per_mm[X_AXIS] = 123.0;  /* user tweak */
  settings.homing_dir_mask = 7;
  g_write_calls = 0;
  board_heal_homing_dir();
  CHECK(settings.homing_dir_mask == BOARD_HOME_DIR_AXIS_MASK &&
        settings.steps_per_mm[X_AXIS] == 123.0, "heal: corrects $23, preserves user tweak");

  /* 5c: $6 probe-invert self-heal (owner bench 2026-12-14, report #5 follow-up).
         Boards flashed before the probe-invert seed bit carry a stale $6=0. With
         $6=0 grbl XORs this board's resting-LOW probe pin and reads it
         'triggered', raising EXEC_ALARM_PROBE_FAIL_INITIAL at probe start (panel
         ALARM banner + job cancel). board_heal_probe_invert() must force $6=1 +
         persist, run on NON-generic (user-saved) settings too, and be a no-op
         when $6 is already set. */
  settings = defaults;                       /* generic: $6=0 */
  CHECK(!bit_istrue(settings.flags, BITFLAG_INVERT_PROBE_PIN), "probe-heal: pre $6=0");
  g_write_calls = 0;
  board_heal_probe_invert();
  CHECK(bit_istrue(settings.flags, BITFLAG_INVERT_PROBE_PIN), "probe-heal: stale $6=0 -> 1");
  CHECK(g_write_calls == 1, "probe-heal: persisted once");
  board_heal_probe_invert();
  CHECK(g_write_calls == 1, "probe-heal: idempotent when $6 already set");
  settings = defaults; settings.steps_per_mm[X_AXIS] = 123.0;  /* user tweak */
  settings.flags &= ~BITFLAG_INVERT_PROBE_PIN;                 /* stale $6=0 */
  g_write_calls = 0;
  board_heal_probe_invert();
  CHECK(bit_istrue(settings.flags, BITFLAG_INVERT_PROBE_PIN) &&
        settings.steps_per_mm[X_AXIS] == 123.0,
        "probe-heal: corrects $6 on user-saved board, preserves tweak");

  /* 6: matcher catches a deviation in EVERY field (guards against a field
        missing from board_settings_are_generic_defaults). */
  settings = defaults; settings.pulse_microseconds = 11;
  CHECK(board_settings_are_generic_defaults() == 0, "detect: pulse_microseconds");
  settings = defaults; settings.stepper_idle_lock_time = 26;
  CHECK(board_settings_are_generic_defaults() == 0, "detect: idle_lock");
  settings = defaults; settings.step_invert_mask = 1;
  CHECK(board_settings_are_generic_defaults() == 0, "detect: step_invert");
  settings = defaults; settings.dir_invert_mask = 2;
  CHECK(board_settings_are_generic_defaults() == 0, "detect: dir_invert");
  settings = defaults; settings.status_report_mask = 3;
  CHECK(board_settings_are_generic_defaults() == 0, "detect: status_report");
  settings = defaults; settings.junction_deviation = 0.02;
  CHECK(board_settings_are_generic_defaults() == 0, "detect: junction_deviation");
  settings = defaults; settings.arc_tolerance = 0.003;
  CHECK(board_settings_are_generic_defaults() == 0, "detect: arc_tolerance");
  settings = defaults; settings.rpm_max = 1001.0;
  CHECK(board_settings_are_generic_defaults() == 0, "detect: rpm_max");
  settings = defaults; settings.rpm_min = 1.0;
  CHECK(board_settings_are_generic_defaults() == 0, "detect: rpm_min");
  settings = defaults; settings.homing_dir_mask = 1;
  CHECK(board_settings_are_generic_defaults() == 0, "detect: homing_dir_mask");
  settings = defaults; settings.homing_feed_rate = 26.0;
  CHECK(board_settings_are_generic_defaults() == 0, "detect: homing_feed");
  settings = defaults; settings.homing_seek_rate = 501.0;
  CHECK(board_settings_are_generic_defaults() == 0, "detect: homing_seek");
  settings = defaults; settings.homing_debounce_delay = 251;
  CHECK(board_settings_are_generic_defaults() == 0, "detect: homing_debounce");
  settings = defaults; settings.homing_pulloff = 1.1;
  CHECK(board_settings_are_generic_defaults() == 0, "detect: homing_pulloff");
  settings = defaults; settings.flags = 1;
  CHECK(board_settings_are_generic_defaults() == 0, "detect: flags");
  for (int i = 0; i < N_AXIS; i++) {
    settings = defaults; settings.steps_per_mm[i] = 251.0;
    CHECK(board_settings_are_generic_defaults() == 0, "detect: steps_per_mm");
    settings = defaults; settings.max_rate[i] = 501.0;
    CHECK(board_settings_are_generic_defaults() == 0, "detect: max_rate");
    settings = defaults; settings.acceleration[i] = 39600.0;  /* != 10*60*60 */
    CHECK(board_settings_are_generic_defaults() == 0, "detect: acceleration");
    settings = defaults; settings.max_travel[i] = -201.0;
    CHECK(board_settings_are_generic_defaults() == 0, "detect: max_travel");
  }

  printf("board_defaults: %d checks, %d failed\n", g_checks, g_failed);
  return g_failed ? 1 : 0;
}