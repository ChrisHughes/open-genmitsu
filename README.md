# open-genmitsu

Open, community-friendly GRBL-based CNC firmware for GD32F103-class controller
boards (the 3018-ProVer-V2 family and similar) — a **clean-room rebuild** from a
functional spec, not a fork of vendor firmware.

## Why

The stock controller firmware for these boards is closed. We're rebuilding an open
equivalent with a few concrete goals:

- **Re-use the air-assist output as a direction-reverse relay.** On the stock board
  the air-assist pin (PA11) is coupled to spindle state in a way that's awkward for
  anyone wanting a forward/reverse relay. We make the mapping configurable
  (`AIRASSIST_MODE`), defaulting on our boards to an M4-driven relay.
- **Laser-engraver compatible.** M3/M4/M5 spindle, M7 mist, M8/M9 coolant, `$32`
  laser mode.
- **DIY ATC.** Tool codes (T) + M6 tool change, growing into an automatic tool-change
  state machine (fixture stations, touch-off) in a later milestone.
- **Offline controller as an add-on.** The keypad + LCD handheld is treated as an
  optional extension, not core.
- **Easy SD onboarding.** Flashable through the stock bootloader's SD-card path — no
  soldering, no special tools — so anyone with the board can try it.
- **Generic and modular.** Machine-specific detail (pins, peripherals, capabilities)
  lives in board profiles; core/drivers/features stay hardware-agnostic.

## The defining constraint: 96 KB

The stock bootloader occupies flash `0x08000000–0x080067FF`. Our app must fit the
slot behind it — `0x08006800–0x0801DFFF` = **96,256 bytes** — to stay installable on
existing units via the stock SD updater.

That's tight. We evaluated **grblHAL** (a modern, ARM-native GRBL port with native
M6/ATC) but its core alone needs ~169 KB (1.76x the slot), ~193 KB with SD. It does
not fit. (Evidence: `docs/spike_grblhal_size.md`.)

So the approach is a **lean build on gnea/grbl 1.1h** (the classic GRBL core, ~14 KB
portable) plus our own register-level GD32 HAL and features — using grblHAL's
*architecture* (board profiles, capability flags, plugin seams) and *feature
semantics* (M6/ATC, M7, report extensions) as reference, not its code.

## Hardware

- **MCU:** GD32F103CBT6 — Cortex-M3, 128 KB flash, 20 KB SRAM (STM32F103-compatible).
- **Axes:** X/Y/Z steppers (opto-isolated step/dir).
- **Spindle/laser:** PWM (TIM1 CH1 / PA8).  **Air assist / relay:** PA11.
- **Inputs:** limits X/Y/Z (PB6/7/8), E-stop (PB4, NC), probe (PC0).
- **Host serial:** USART1 @ 115200 (CH340 USB-serial).
- **Offline controller:** HC245 bus + ST7735 128x160 LCD (add-on, v2).
- **SD card:** SPI2 (lives on the offline controller; used by the stock bootloader's
  update path).

Pin map + capability flags: `hal/board/3018_prover_v2/board_config.h` (sourced from
the functional spec, `docs/spec/04`).

## Architecture

One-way dependencies; nothing below `features/` knows a board name:

```
grbl/               gnea/grbl 1.1h — git submodule, pinned @ bfb67f0, UNMODIFIED (D-2 NO-EDIT; library at grbl/grbl/)
   ^
hal/<mcu>/          GD32F103 register-level primitives (startup, clock, GPIO, UART,
   ^                timers, flash) + avr_compat shims so grbl's headers compile for ARM
hal/board/<board>/  board profiles: capability flags + pin map (all machine-specificity)
   ^
drivers/            SD+FAT, panel LCD, serial bridges
   ^
features/           air-assist relay, spindle PWM, ATC, hostlink, UI — hardware-agnostic
```

- **grbl is an unmodified library** — a git submodule pinned at `bfb67f0` (never
  vendored in-tree, so it is structurally obvious the code isn't ours). The
  MCU-shaped port surface (`main`, `serial`, `stepper`, `eeprom`, `cpu_map.h`,
  `config.h`) is replaced by our code *outside* `grbl/`; headers are shadowed via
  include-path order. See `docs/PROVENANCE_grbl.md`.
- **Board profiles** carry all machine specificity (pins, polarity, capability flags
  like `BOARD_HAS_LIMITS`, `BOARD_HAS_SPINDLE_PWM`, `BOARD_AIR_ASSIST_*`). A new
  machine = a new `hal/board/<board>/` profile, zero feature edits.
- **Features are mockable.** Pure logic + injected HAL seams so they unit-test on the
  host (see `features/air_assist.c` + `test/host/`).

## Status

- [x] Clean-room functional spec of the target firmware (`docs/spec/`, 00–14).
- [x] Base-platform decision (D-3): lean on gnea/grbl 1.1h; grblHAL evaluated + ruled
      out on size.
- [x] GD32F103 port-layer first cut: startup, vector table, clock (HSE→PLL 72 MHz),
      USART1.
- [x] **SD flash chain proven with our own image** — the stock bootloader accepts and
      writes a `firmware.bin` we build, and the boot banner was captured on serial
      after the update (2026-12-07; `docs/bench_evidence.md`).
- [x] Host unit-test harness (mocked HAL) + air-assist relay feature.
- [x] Full port layer: stepper (TIM2 step-rate / TIM3 pulse-width engine), serial
      (USART1 ring + ISRs), flash settings backend, spindle (TIM1 PWM), and the
      `cpu_map.h` GPIO-compat layer for grbl's AVR-coupled core files.
- [x] grbl core integration — full image links grbl + port surface + panel UI
      (49% of the 96 KB slot); **motion bench-proven** (real 20.00 mm move, 2026-12-10).
      The offline panel is a live machine console: real WPos DRO, alarm-gated controls
      (`features/ui_adapter/`, spec 19 §5).
- [ ] v1 feature closure: relay/M4, laser/M7 ($32), M3 parity items.
- [ ] v2: SD job-run, hostlink.  v3: rich ATC touch-off.

## Building

```sh
git submodule update --init       # fetch the pinned gnea/grbl library (grbl/)
./tools/setup-toolchain.sh        # fetch Arm GNU Toolchain (newlib) -> toolchain/ (gitignored)
make test                         # host unit tests (mocked HAL, no hardware)
make size                         # grbl core ARM size probe vs the 96 KB slot
make banner                       # minimal boot+UART test firmware -> build/banner/firmware.bin
make firmware                     # full firmware (grbl + port surface + panel UI) -> build/firmware/firmware.bin
```

The Makefile auto-detects the project-local `toolchain/`. Homebrew's
`arm-none-eabi-gcc` lacks newlib and will not work; the setup script fetches a
complete toolchain.

## Flashing / updating

- **SD path (primary, no soldering):** build `firmware.bin`, copy to an SD-card root
  (FAT16/32, exact lowercase name), insert into the offline controller, reset — the
  stock bootloader writes it to `0x08006800`.
- **Recovery (ROM bootloader):** `stm32flash` over USART1 with BOOT0. The chip ROM
  cannot be corrupted by flash writes, so the board is always recoverable.
- Full procedure + brick-avoidance rules: `docs/flashing_runbook.md`.

## License & clean-room

- **GPLv3** (inherited from grbl).
- **Clean-room:** this repo contains only upstream OSS (grbl), our own code, and our
  cite-backed specs. No vendor firmware, dumps, or decompiled listings — the rebuild
  is driven by a functional spec and our own hardware measurements.

## Docs

- `docs/spec/` — the functional spec (the contract for the build); start at
  `docs/spec/README.md`.
- `docs/spike_grblhal_size.md` — base-platform decision evidence.
- `docs/flashing_runbook.md` — flashing / recovery procedure.
- `AGENTS.md` — orientation for AI-agent sessions (decisions, hard rules, state).
