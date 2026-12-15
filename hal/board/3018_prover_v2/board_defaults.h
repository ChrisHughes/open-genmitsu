/*
  board_defaults.h — 3018-ProVer-V2 machine default block (spec 08 §5/§6,
  owner directive 2026-12-07).

  grbl's compiled-in GENERIC defaults (defaults.h DEFAULTS_GENERIC) do NOT
  describe this machine: real steps/mm are 800 (not 250 — every move would be
  off by 3.2x), limits/probe are inverted (NC optos), homing ships enabled,
  spindle max rpm is 10000. This module seeds the vendor live `$$` snapshot
  into grbl's settings when — and only when — the loaded settings are still
  grbl's raw GENERIC defaults:

    - first boot (erased settings page -> read_global_settings restores
      defaults), and
    - after `$RST=*` (factory reset restores the same raw defaults).

  Any user-saved settings (`$$`-tweaked or persisted) are left untouched.
  Machine-specific values live here in hal/board/ (hard rule 5); grbl/ stays
  NO-EDIT — the seed is a runtime override of the `settings` struct, persisted
  through the eeprom port surface's block-write auto-commit.

  Part of open-genmitsu. GPLv3.
*/
#ifndef BOARD_DEFAULTS_H
#define BOARD_DEFAULTS_H

#include <stdint.h>

/**
 * Seed the board machine defaults IF `settings` still equals grbl's raw
 * GENERIC `defaults` (first boot or post-$RST=*); otherwise no-op. The seed
 * assigns `settings`, then persists via write_global_settings() (which
 * auto-commits the flash page — eeprom_gd32.c). Call AFTER settings_init(),
 * BEFORE any motion / HOMING_INIT_LOCK check.
 */
void board_seed_defaults_if_generic(void);

/**
 * True iff every `settings` field equals grbl's compiled `defaults`
 * (field-wise exact compare — no struct memcmp: settings_t has alignment
 * padding). Exposed for host unit testing.
 */
uint8_t board_settings_are_generic_defaults(void);

/**
 * One-time migration self-heal: force settings.homing_dir_mask to
 * BOARD_HOME_DIR_AXIS_MASK (board_config.h) and persist, correcting stale $23
 * on boards flashed with an older seed (e.g. the pre-2026-12-13 `$23=7` that
 * homed Z the wrong way). Idempotent: no-op (and no flash write) when $23
 * already matches. Runs unconditionally — unlike board_seed_defaults_if_generic,
 * which only touches generic-default settings — so already-configured boards
 * converge on the board-derived homing direction. Call AFTER
 * board_seed_defaults_if_generic(), BEFORE stepper_init()/system_init().
 */
void board_heal_homing_dir(void);

/**
 * Migration self-heal: force BITFLAG_INVERT_PROBE_PIN ($6=1) and persist,
 * correcting a stale $6=0 on boards flashed before the probe-invert seed bit
 * existed. This board's probe is an inverted NC opto (PB3 rests LOW, actuates
 * HIGH; bench 2026-12-07) and REQUIRES $6=1 — with $6=0 grbl reads the
 * resting-LOW pin as 'triggered' and raises EXEC_ALARM_PROBE_FAIL_INITIAL at
 * probe start (panel ALARM banner + job cancel; owner report #5). Idempotent:
 * no-op (and no flash write) when $6 is already set. Runs unconditionally —
 * like board_heal_homing_dir — so already-configured boards converge. Call
 * AFTER board_seed_defaults_if_generic(), BEFORE stepper_init()/system_init().
 */
void board_heal_probe_invert(void);

#endif /* BOARD_DEFAULTS_H */