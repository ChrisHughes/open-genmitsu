# 10 — open-genmitsu Rebuild Architecture

> Driven by PLAN.md goals. This file is the *contract* between the spec phase and the
> build phase. Details marked **[FILL]** await extraction data.

## 1. Goals (from PLAN.md)

| # | Goal | Spec support |
|---|---|---|
| G1 | Fix deficiencies: no USB-serial bootloader entry; offline-controller/wireless "TX/RX sharing" confusion | `01`, `07`, `09` |
| G2 | Better offline-controller UI/functionality | `06` |
| G3 | Native automatic tool changing (3D-printed on-device fixture) | new: `features/atc` |
| G4 | Host apps → offline controller custom messages (e.g. guided PCB alignment in a fixture) | new: `features/hostlink` |
| G5 | **USB firmware update** (not SD-only) — new capability absent from stock | new: `features/update` USB path |

## 2. Base

- **Upstream:** gnea/grbl, 1.1f-generation (pinned commit in `genmitsu/grbl/`), GPLv3.
  **Decision D-2 (`12` §7):** vendor as an **unmodified library** at `bfb67f0`; replace
  only the MCU-shaped port surface (`main, serial, stepper, eeprom, cpu_map, config`)
  with our GD32 layer. Reuse as-is: `gcode.c`, `planner.c`, `motion_control.c`,
  `protocol.c`, `report.c`, `settings.c`, `jog.c`, `limits.c`, `probe.c`,
  `spindle_control.c`, `coolant_control.c`, `system.c`, `print.c`, `nuts_bolts.c`.
  Replaced (port surface): `main.c`, `serial.c`, `stepper.c`, `eeprom.c`,
  `cpu_map.h`, `config.h`.
- **Port layer (new code):** GD32F103 startup/linker/cpu-map, USART1 driver, SPI/SD+FAT
  (or reuse a known-open FAT lib), spindle PWM, stepport ISR.
- **Vendor-feature layer (re-implemented from spec, clean-room):** offline UI engine,
  air-assist/relay output mapping, spindle-stop state machine, panel keypad handler.
- **New features:** ATC, hostlink, bootloader-mode hook.

## 3. Proposed repo layout

```
open3018/                      (name TBD; no "Genmitsu" trademark)
  grbl/                        upstream sources (pinned, unmodified or minimal patches)
  hal/
    gd32f103/                  startup.s, ld script, cpu_map.h, clock init, NVIC, systick
    gpio_map.h                 ALL pins configurable in one header (steps, dir, en,
                               limits, probe, spindle-pwm, air/relay, panel, LCD, SD)
  drivers/
    usart1.c                   grbl serial
    sd_fat/                    SD + FAT16/32 (open implementation or pinned permissive lib)
    lcd_panel/                 offline controller LCD + keypad driver (transport = GPIO/bit-bang
                               HC245 bus + ST7735-class TFT; NOT USART3 — see `18`; USART3 auth vestigial)
  features/
    spindle.c                  PWM + stop SM + direction relay mapping (config: none/laser/relay)
    update/                    SD auto-update (stock-compatible contract + CRC) + $B ROM jump
    atc/                       tool-change state machine (fixture station, T-code handling)
    hostlink/                  host<->panel message protocol (framed, status-report-safe)
    ui/                        menu engine: screens, key handlers, settings editing
  tools/                       flash scripts (stm32flash), image trimmer, bench tests
  docs/                        this spec set
```

## 4. Key design decisions (to finalize after spec phase)

1. **Output mapping configurable.** Stock's PA11 coupling (spindle→pump) becomes a
   compile-time + runtime option: `AIRASSIST_MODE = OFF | LASER | RELAY_FWD_REV | M8_FOLLOW`.
   Default matches patched-v2 behavior only when user opts in.
2. **Status report** keeps upstream format by default; vendor's extra fields (`MPo/Pn/WCO/Ov`)
   behind a setting (panel needs them — check what the LCD reads).
3. **Settings:** keep $0–$132 semantics; add vendor settings in the free $133+ space
   (confirm EEPROM emulation first, Q1).
4. **Bootloader mode:** implement `$B` → jump to GD32 ROM bootloader (Q5); keep SD path.
5. **Hostlink (G4):** new framed serial channel (escape + CRC) that does not disturb grbl
   realtime behavior; panel renders messages; used for guided PCB alignment.
6. **ATC (G3):** T-code + fixture-station state machine built on jog/probe primitives;
   geometry stored in settings/EEPROM.
7. **SD-compatibility contract (2025-12-06):** the vendor bootloader streams **any**
   `firmware.bin` found at SD root with no crypto check (only file presence + reset-vector
   sanity); the strict version/encryption gate lives in the vendor *app*, which our image
   replaces. ⇒ Our SD images must keep: filename `firmware.bin` at SD root, app binary at
   `0x08006800`, valid reset vector; the vendor gate need NOT be matched (it is replaced).
   Flag word @0x1F108 behavior preserved as optional compat detail.
8. **USB update (G5):** implement a bootloader-mode entry (`$B` or boot-pin/serial
   trigger) + USART1 image-write protocol (stm32flash-compatible or own framed protocol
   with CRC); must coexist with the vendor bootloader on existing units (write app region
   only) and work on our own bootloader on new units.
9. **Remote file-send / app-side SD writes: DEFERRED (owner decision, 2026-12-10).**
   Not in pass 1. Rationale: (a) **flash budget** — only ~13.6 KB free (§5); the stock
   app's `f_write` is dead code (zero callers), so re-enabling remote writes means pulling
   in the full write path (`f_write`→`disk_write`→CMD24/25+CRC, cluster alloc) plus a
   transfer protocol; (b) **real-time safety** — SD writes are slow/bursty and must never
   run in a latency-sensitive context; stock deliberately keeps the app **read-only** and
   does all SD mutation in the **bootloader** (IRQs off, machine idle); (c) **no parity** —
   the wire has no file-transfer mode (spec `17` §5) and ESP32 `ft`/`be` target the unit's
   *own* SD slot, so this is a net-new feature, not a rebuild target. **Pass-1 SD scope =
   read-only** (browser + SD run) + **bootloader-driven `firmware.bin` update only**.
   Remote file-send is a **labeled future experiment** ("pushing the limits of the
   hardware"); if revisited, buffer to a separate area and write only at machine-idle.

## 4b. Configurability & modularity policy (user requirement, 2025-12-06)

open-genmitsu must be **as configurable as upstream grbl's `config.h` model**, so it is
not a one-off fork for our bench but a reusable base for other machines:

- **Build-time (board profile).** One header per machine, e.g.
  `hal/board/<board>/board_config.h`, defines the *entire* pin map (steps, dirs, enables,
  limits + polarity, probe, spindle PWM/enable, coolant, air-assist, relay, panel UART,
  LCD, SD), timer/IRQ assignments, UART assignments, and feature switches
  (`OFFLINE_PANEL`, `WIRELESS_BRIDGE`, `ATC`, `HOSTLINK`, storage backend).
  **No feature code may hardcode a pin or a peripheral base**; everything resolves
  through the board profile (mirrors grbl's `CONFIG_*` discipline).
- **Runtime (settings-backed).** Behavior users actually toggle lives in `$133+`
  settings, e.g. `AIRASSIST_MODE = OFF | LASER | RELAY_FWD_REV | M8_FOLLOW` (the
  M4/air-assist fix is the canonical example: stock couples M3/M4→PA11; our patched
  boards want M4→relay; other machines want neither), spindle stop behavior, report
  format, baud rates.
- **Module boundaries.** `grbl/` (upstream, unmodified) ← `hal/` (MCU: startup, clocks,
  NVIC, GPIO/timer/UART primitives) ← `drivers/` (SD+FAT, LCD panel, CH340/USART1,
  USART3 bridge) ← `features/` (spindle SM, update, ATC, hostlink, UI). Dependencies
  point one way; a new machine = new board profile + at most HAL tweaks, never a
  feature edit.
- **Acceptance test:** a second virtual board profile (e.g. 4-axis or relay-only
  spindle) must compile with zero changes outside `hal/board/`.
- **Residual pin-ambiguity safety net:** the stock step/dir split for Y (PA4 vs PA15)
  and the X/Z second-signal locations are not statically resolved. `board_config.h`
  therefore exposes, per axis: `STEP_PIN`, `DIR_PIN`, `STEP_ACTIVE_HIGH/LOW`,
  `DIR_ACTIVE_HIGH/LOW`, and a `SWAP_STEP_DIR` knob — a wrong split becomes a one-line
  config flip, never a wiring guess. Default profile uses the traced opto destinations
  (PA2→X, PA4/PA15→Y, PA5→Z) with Z dir inverted (ledger A14) and PA3 excluded
  (board-NC, variant-shared firmware).

## 4c. Hardware-abstraction policy (user requirement, 2025-12-06)

We build **open-genmitsu**, not "open-genmitsu-3018-prover-v2". The base code stays
**hardware-agnostic**; all machine/MCU specificity lives in config/header files:

- **Layering:** `grbl/` (upstream core, MCU-agnostic) → `hal/<mcu>/` (primitives:
  gpio, timer, uart, spi, flash — one implementation per MCU family) →
  `hal/board/<board>/board_config.h` + `board_init.c` (pins, clocks, capability
  flags) → `drivers/` → `features/`. Dependencies point one way; nothing below
  `features/` knows a board name.
- **Capability flags, not pin literals:** `board_config.h` declares e.g.
  `BOARD_AXIS_COUNT`, `BOARD_HAS_LIMITS`, `BOARD_HAS_PROBE`, `BOARD_HAS_SPINDLE_PWM`,
  `BOARD_SPINDLE_PWM_KIND` (tim-ch | gpio | none), `BOARD_HAS_PANEL`, `BOARD_HAS_SD`,
  `BOARD_HAS_USB_UPDATE`, `BOARD_AIR_MODES`, per-axis `STEP_PIN/DIR_PIN` + polarity +
  `SWAP_STEP_DIR`. Drivers/features read *capabilities*; they never read pin numbers
  or peripheral bases directly.
- **No board #ifdefs inside `features/` or `drivers/`:** variant behavior is selected
  by capability macros expanding to static config, or by runtime settings ($133+).
- **New machine = new `hal/board/<board>/` profile + (if new MCU) `hal/<mcu>/`
  implementation.** `grbl/` and `features/` stay untouched.
- **Acceptance test (extends §4b):** the same `features/` tree must compile against a
  second, unrelated board profile (e.g. an AVR/Uno-328 or STM32F4 profile) with zero
  feature edits; and a board lacking a capability (no limits, no panel) must compile
  and run with that feature absent.

## 5. Build & flash contract

- Toolchain: `arm-none-eabi-gcc` (macOS: brew `arm-none-eabi-gcc` or Arm toolchain).
- Linker: app at `0x08006800`, 128K parts; bootloader slot preserved; `firmware.bin`
  (app-region) output for SD; full image for stm32flash.
- Size budget (2025-12-05, resolved): app code+data ends `0x0801AA02`; slot is
  `0x08006800–0x0801DFFF` (96 KB) → **~82.7 KB used, ~13.6 KB free**, plus ~3.6 KB
  tail above the settings page (0x1E400–0x20000 minus flag word at 0x1F108).
  The earlier "97.3 KB used / tight" figure was wrong (it counted the settings page
  and free space). New features (ATC, hostlink) fit without trimming vendor strings;
  keep settings page out of the link region.

## 6. Validation plan (bench)

1. Stock-compat matrix: `$$`, `?`, jog, home, probe, M3/M4/M5, SD update from vendor card.
2. Relay matrix (from SD_FLASHING_GUIDE §5) when relay mode enabled.
3. Recovery: corrupt app → SD reflash; `No System!` → stm32flash.
4. New features: ATC cycle dry-run; hostlink message round-trip; `$B` → ROM bootloader ACK.