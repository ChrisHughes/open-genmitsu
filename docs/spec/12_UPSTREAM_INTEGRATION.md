# 12 — Upstream Integration & Seam

> What we fork, what it already gives us, and exactly where our code starts.

## 1. Fork point

- `genmitsu/grbl` = clone of **gnea/grbl @ `bfb67f0`** (`v1.1h.20190825-3-gbfb67f0`,
  `GRBL_VERSION "1.1h"`). The 67 "modified" files carry **zero content diff**
  (line-ending/mode noise) ⇒ content-pristine upstream.
- The vendor firmware ("Grbl for ARM32 V3.2") is a **separate ARM port**, not derived
  from this tree; its parser matches 1.1f-generation flags. **Decision D-1:** rebuild
  base = 1.1h (vendor binary ≈ 1.1f-era; 1.1f→1.1h deltas are minor; bench-verify
  settings/error-code parity).

## 2. What upstream already provides (library side)

`gcode.c`, `planner.c`, `motion_control.c`, `protocol.c`, `report.c`, `settings.c`,
`eeprom.c`, `stepper.c`, `limits.c`, `probe.c`, `jog.c`, `spindle_control.c`,
`coolant_control.c`, `system.c`, `serial.c`, `print.c`, `nuts_bolts.c` + `config.h`,
`defaults.h`, `cpu_map.h` (AVR-oriented).

## 3. What it does NOT provide (our side)

- GD32/STM32 HAL: startup, clocks, NVIC, systick, GPIO/timer/USART primitives.
- Step ISR on GD32 timers (vendor: TIM2 @ IRQ28; upstream `stepper.c` is AVR pin-toggle).
- SD + FAT, settings-in-flash backend (`eeprom.c` assumes AVR EEPROM emulation).
- Offline-panel UI, wireless bridge, bootloader/update, realtime-char extensions.

## 4. Seam policy

1. `grbl/` stays **unmodified** — implemented 2026-12-07 as a **git submodule
   pinned at `bfb67f0`** (library sources at `grbl/grbl/`; provenance +
   verification: `docs/PROVENANCE_grbl.md`).
2. All port/feature code lives in `hal/`, `drivers/`, `features/` (`10` §3).
3. Where an upstream interface is insufficient (`serial.c` ISR assumptions,
   `eeprom.c`, `cpu_map.h`), prefer **shims outside** `grbl/`; minimal documented
   patches only in `patches/` with upstream refs.
4. Board pin map via `hal/board/<board>/board_config.h` replacing `cpu_map.h`
   (`-include` or wrapper), per `10` §4b.

## 5. Spec → upstream mapping

| Spec | Upstream file(s) | Our layer |
|---|---|---|
| 03 G/M codes | `gcode.c` | shim for M7-removal option |
| 05 timers/stepper | `stepper.c`, `motion_control.c` | HAL step ISR (TIM2) |
| 07 protocol | `serial.c`, `protocol.c`, `report.c` | USART1 ISR; vendor realtime/status behind config |
| 08 storage | `eeprom.c`, `settings.c` | flash-page backend shim |
| 04 pinout | `cpu_map.h` | replaced by `board_config.h` |
| 06/09 panel/wireless | — | `features/` (new) |

## 6. Seam risks

- Vendor realtime-char redefinition + status-field trims are NOT upstream: default to
  upstream behavior; vendor behavior behind config flags.
- 1.1f vs 1.1h parity: bench-verify `$$` list and error codes against the vendor board.

## 7. Decision D-2: grbl as unmodified library + port surface (2025-12-06)

Options considered: (a) library, (b) fork-as-main-repo, (c) exclude grbl.
**Chosen: (a)** — vendor upstream grbl pinned at `bfb67f0`, **unmodified**, and replace
only its MCU-shaped files. Rationale: grbl's core is the proven, integral part of the
offering (the vendor firmware is itself a grbl port); fork-as-main-repo muddies
provenance and loses upstream sync; excluding grbl means reinventing planner/motion
code for no gain. License: GPLv3 throughout, clean either way.

**Port surface (the seam):**

| grbl files | Treatment |
|---|---|
| `gcode, planner, motion_control, protocol, report, settings, jog, limits, probe, spindle_control, coolant_control, system, print, nuts_bolts` | keep verbatim (core library) |
| `main.c, serial.c, stepper.c, eeprom.c, cpu_map.h, config.h` | replace: our GD32 main loop, USART1 ISR, TIM2 step ISR, flash-page storage, `hal/board/<board>/board_config.h` + `hal/<mcu>/` |

Vendor-behavior deltas need **no patches in v1** (we define our own protocol; the
vendor realtime/status table is interop documentation only). If interop is ever
required: minimal documented `patches/` entries or wrappers — still clean-room w.r.t.
vendor code.