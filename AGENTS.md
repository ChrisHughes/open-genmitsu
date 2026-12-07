# AGENTS.md — orienting new sessions

## What this project is

Clean-room functional spec + planned open-source rebuild ("open-genmitsu") of the
Genmitsu 3018-ProVer-V2 CNC controller firmware (GD32F103, "Grbl for ARM32" V3.2 /
20250319, 128 KB @ 0x08000000), targeting a fork of gnea/grbl (v1.1h+3 @ `bfb67f0`).

## Phase

Discovery/spec phase is **complete** — the spec set lives in `docs/spec/` (00–14 +
README; open questions + assumptions ledger A1–A18 in `docs/spec/11_OPEN_QUESTIONS.md`).
**Decision D-3 is resolved: option A — lean firmware on gnea/grbl 1.1h, with grblHAL
as architectural reference** (grblHAL does not fit the 96 KB app slot on the confirmed
128 KB GD32F103CBT6 — see below + `docs/spike_grblhal_size.md`).

**Build phase — v1 foundation committed** (lean, host-only baseline per the phased
plan): grbl 1.1h vendored unmodified, board profile, air-assist relay feature + 18
host unit tests, AVR-compat shims, project-local toolchain + Makefile (`make test` /
`make size`). **Next milestone:** the `cpu_map.h` GPIO-compat layer (compile the 5
AVR-coupled core files, ledger A18) → exact full-core size → GD32 port layer
(startup/linker/clock/GPIO/UART/TIM/flash + serial/stepper/eeprom/main replacements)
→ features → first `firmware.bin`. v1 scope = core + GD32 HAL + board profile +
relay/M4 + laser/M7 + basic M6 + SD-update image + host serial + unit-test/sim
harness; panel UI / SD-run / hostlink = v2; rich ATC touch-off = v3.

## Base platform — investigation + decision (D-3 resolved: option A, 2026-12-06)

Public-source investigation (no vendor material consulted) found grblHAL the
lower-friction base:

- `grblHAL/core`: active (pushed 2026-12-04), GPLv3, ARM/32-bit native, grbl-1.1f
  wire-compatible with `COMPATIBILITY_LEVEL` knobs for strict-1.1 senders.
- `grblHAL/STM32F1xx` driver: active (pushed 2026-12-06); STM32F103 Red/Bluepill +
  F103RC; **128K support FROZEN at release 20250514 (commit e58a1c1) "due to lack of
  memory"**; builds >20250116 drop advanced G-codes on 128K pills. Board options in
  `Inc/my_machine.h`; submodules: core, SD card, keypad, EEPROM, spindle, Trinamic.
- Native **M6/ATC** (`tool_change.c`, modes 0–4, `$341`–`$344`, `$TLR`/`$TPW`, G59.3
  touch-off), M7 mist, M48–M51, M62–M68, canned cycles, G28/G30, G59.x — matches our
  ATC + laser goals. Plugin architecture (function-pointer HAL) fits ATC/relay/UI as
  out-of-tree plugins; upstream does not accept UI plugins but links them.
- `grblHAL/Simulator`: host build (**macOS supported**), pseudo-serial via socat,
  limit/E-stop injection, SD emulation — our simulated-hardware test path.
- **Key risk:** 128 KB flash is the known constraint and our app slot is 96 KB
  (0x08006800–0x0801DFFF). Spike before committing: build STM32F1xx for a 128K part
  linked at 0x6800, measure size with SD + ATC enabled. Fallback = spec `12` D-2.
- gnea/grbl and grbl/grbl are both dormant since mid-2024; neither is ARM-optimized
  (AVR-centric `cpu_map.h`); the vendor fw is itself an ARM port of grbl 1.1f-era.
- **SPIKE RESULT (2026-12-06, `docs/spike_grblhal_size.md`):** grblHAL master does
  NOT fit the 96,256 B app slot on a 128K part — best case 169,192 B core /
  193,428 B with SD (-Os+LTO, trimmed; 1.76×/2.01× budget). `-Os` saves 21 KB vs
  the official -O2/-O3 builds, LTO ~6 KB, file-level trimming 0 B (gc-sections
  already removes it). Upstream's 2023 full build left "only 500 bytes" on the
  ENTIRE 131,072 B chip; master has no C8/128K Eclipse config or C8 ld at all.
  D-3 options A–D are in the report; **chip confirmed GD32F103CBT6 = 128 KB /
  20 KB SRAM (ledger A15 resolved)** ⇒ option C (256K) is off the table ⇒
  **D-3 = option A: lean firmware on gnea/grbl 1.1h, grblHAL as architectural
  reference.** The 20 KB SRAM is also tight for grblHAL (sd variant = 88–89%),
  a second argument for lean (the grbl 1.1-era core is RAM-lean, runs on 2 KB AVR).

## Directory map (this repo)

| Path | What |
|---|---|
| `docs/spec/` | the clean-room functional spec (00–14 + README index). Read `README.md` first. This is the contract for the build. |
| `docs/spike_grblhal_size.md` | grblHAL flash-budget spike + D-3 evidence/decision. |
| `grbl/` | vendored gnea/grbl 1.1h @ `bfb67f0`, **unmodified** (NO-EDIT; see `grbl/PROVENANCE.md`). |
| `hal/gd32f103/` | GD32F103 HAL: `avr_compat/` shims (so vendored `grbl.h` compiles for ARM); startup/clock/gpio/uart/tim/flash land here. |
| `hal/board/3018_prover_v2/` | board profile: `board_config.h` capability flags + pin map (spec `04`). |
| `features/` | hardware-agnostic feature modules: `air_assist.{c,h}` (relay/M4 mapping, mockable seam). |
| `test/host/` | host unit tests (mocked HAL). Run via `make test`. |
| `tools/bench/` | stdlib-only live-bench tooling: `usb_probe.py` (probe/pins/mon/send), `bench_seq.py` (one-shot jog/home diagnostic). |
| `tools/setup-toolchain.sh` | fetches the project-local Arm GNU Toolchain (with newlib) into gitignored `toolchain/`. |
| `Makefile` | `test` (host), `size` (ARM core probe), `firmware` (TODO). Auto-detects `toolchain/`. |
| `AGENTS.md` | this file. |

The **investigation workspace** (Ghidra project, firmware dump, vendor artifacts,
decompiled listings, screen photos) lives OUTSIDE this repo and must not be read from
here — that is the clean-room boundary. This repo receives only upstream OSS code, our
own code, and our cite-backed specs (carry manifest: `docs/spec/14` §5). Specs may
*reference* investigation-workspace artifacts by path; those references are
documentation, not something to open from here.

## How to work here

- Live bench: `python3 tools/bench/usb_probe.py probe|pins|mon|send ...`
  (auto-detects `/dev/cu.usbserial-*`, 115200 8N1, stdlib termios only).
  `bench_seq.py` = one-shot jog/home diagnostic. Motion-safety hard rule applies.
- Reverse-engineering / Ghidra analysis stays in the investigation workspace, never
  inside this repo.
- Firmware builds: TBD after D-3 (arm-none-eabi-gcc + cmake already installed via
  brew; grblHAL Simulator builds with plain `cmake .. && make` on macOS).

## Hard rules

1. **Evidence or it didn't happen**: every spec claim cites an address + output file or
   a measurement. Speculation lives only in `11` (ledger).
2. **Clean-room**: the rebuild repo contains upstream grbl + our code only; no vendor
   decompiled listings; no "Genmitsu" in the project name. The carry manifest (what
   crosses into the scaffold repo vs. stays here) is `spec/14_SCAFFOLDING_PRIMER.md` §5.
   decompiled listings; no "Genmitsu" in the project name.
3. **Live hardware safety**: never send motion commands (`$J`, `$H`, G-code) to a
   connected machine without explicit user go-ahead; the E-stop loop is real and the
   machine is physical. Read-only (`?`, `$$`, `mon`) is safe.
4. **Config, not guesses**: unresolved pin/behavior questions become `board_config.h`
   knobs or ledger rows, never silent assumptions in code.
5. **Hardware-agnostic base**: core/drivers/features never hardcode pins, peripheral
   bases, or board names; machine specificity lives only in `hal/board/<board>/`
   (pins + capability flags) and `hal/<mcu>/` (`10` §4c).

## Current snapshot (2025-12-06)

- Resolved: flash map & settings storage (1 KB FMC page @0x1E000, magic 0x0B + checksum),
  boot flow + version/encryption gate (app-side; replaced by our image; SD contract =
  filename/placement/reset-vector), protocol (realtime table, status fields, `Pn:` only
  when active), USART1 115200 / USART3 9600 + handshake, SPI2 SD, TIM1 PWM PA8 (dynamic),
  TIM2 step ISR, limits/E-stop/probe pins, wireless unit = USB JSON-RPC client, panel =
  HC245 bus + ST7735 128×160 (vendor-custom driver), no MPG in stock fw, PA3 eliminated.
- Open (bench-optional / config knobs): step/dir split PA4-vs-PA15 + X/Z second signals
  (T1 software test in `14` §4), Z dir inversion (A14), planner parity (A1), panel byte
  protocol (A5, out of scope v1), settings-page offsets (A7), GD32 register compat (A10).
- Bench facts: board currently Idle; Z inverted in operator's Candle; optos encapsulated
  (no visual step/dir LEDs); PA4/PA15 fine-pitch — do not probe energized.
- 2026-12-06: repo initialized (`open-genmitsu/`); spec set + bench tooling imported,
  AGENTS.md adapted to this layout. Base platform decision D-3 pending (grblHAL
  recommended — see findings above). Confirm GD32F103 part marking (64K/128K/256K):
  the flash dump covers exactly 128 KB, but a larger part would change the storage/
  bootloader strategy (ledger row to be added to `docs/spec/11`).