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

**Build phase — in progress.** v1 foundation committed (lean, host-only baseline):
grbl 1.1h as an unmodified git submodule, board profile, air-assist relay feature + 18 host
unit tests, AVR-compat shims, project-local toolchain + Makefile (`make test` /
`size` / `banner`). **Port-layer first cut landed** (`hal/gd32f103/`: register
header sourced from ST CMSIS, startup/vector-table, linker @0x6800, SystemInit
clock HSE→PLL 72 MHz with HSI fallback, USART1) + a **banner test firmware**
(`make banner` → 1,156 B). The user flashed it over SD — **the stock bootloader's
SD update chain is proven with our own image** (boot validated 2026-12-07:
banner text captured on /dev/cu.usbserial-10 after an SD update —
`docs/bench_evidence.md`). **Next:** full port layer (stepper timer-ISR, serial, flash settings
backend) + the `cpu_map.h` GPIO-compat layer for grbl's 5 AVR-coupled core files
(A18) + spindle_control replacement (A19) → grbl integration → v1 features.
v1 scope = core + GD32 HAL + board profile + relay/M4 + laser/M7 +
SD-update image + host serial + unit-test/sim harness (**M6/T-codes deferred to
post-parity** per owner 2026-12-07); panel UI / SD-run / hostlink = v2; rich ATC
touch-off = v3. Build progress is tracked in `docs/IMPLEMENTATION_PLAN.md`
(**uncommitted working doc** — check off items + session log there).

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
| `grbl/` | **git submodule**: gnea/grbl 1.1h @ `bfb67f0`, **unmodified** (NO-EDIT; library at `grbl/grbl/`; see `docs/PROVENANCE_grbl.md`). |
| `hal/gd32f103/` | GD32F103 HAL: `avr_compat/` shims (so vendored `grbl.h` compiles for ARM); startup/clock/gpio/uart/tim/flash land here. |
| `hal/board/3018_prover_v2/` | board profile: `board_config.h` capability flags + pin map (spec `04`). |
| `features/` | hardware-agnostic feature modules: `air_assist.{c,h}` (relay/M4 mapping, mockable seam). |
| `test/host/` | host unit tests (mocked HAL). Run via `make test`. |
| `tools/bench/` | stdlib-only live-bench tooling: `usb_probe.py` (probe/pins/mon/send), `bench_seq.py` (one-shot jog/home diagnostic). |
| `tools/setup-toolchain.sh` | fetches the project-local Arm GNU Toolchain (with newlib) into gitignored `toolchain/`. |
| `Makefile` | `test` (host), `size` (ARM core probe), `banner` (boot+UART test firmware), `firmware` (WIP). Auto-detects `toolchain/`. |
| `README.md` | Public-facing project intro: goals, the 96 KB constraint, architecture, build, flashing. |
| `docs/flashing_runbook.md` | Flash / recovery procedure + brick-avoidance rules. |
| `AGENTS.md` | this file. |
| `docs/IMPLEMENTATION_PLAN.md` | build progress tracker — **uncommitted working doc** (owner directive): check off items + session log there. |

The **investigation workspace** (Ghidra project, firmware dump, vendor artifacts,
decompiled listings, screen photos) lives OUTSIDE this repo and must not be read from
here — that is the clean-room boundary. **Owner clarification (2026-12-07): the boundary
targets the board manufacturer's proprietary firmware — never read/use/modify their
payload or disassembly. Public MCU information (chip datasheets, user manuals — e.g. the
owner-provided GD32F10x UM) is explicitly fine to read and cite; the PDFs stay local-only
via `.gitignore *.pdf`.** This repo receives only upstream OSS code, our
own code, and our cite-backed specs (carry manifest: `docs/spec/14` §5). Specs may
*reference* investigation-workspace artifacts by path; those references are
documentation, not something to open from here.

## Build & tooling

- **Toolchain:** `./tools/setup-toolchain.sh` fetches the Arm GNU Toolchain 14.3
  (with newlib) into gitignored `toolchain/`; the Makefile auto-detects it.
  Homebrew's `arm-none-eabi-gcc` lacks newlib (no `stdint.h`/libc) and cannot build
  firmware.
- **Make targets:** `make test` (host unit tests, mocked HAL), `make size` (grbl
  core ARM size probe), `make banner` (minimal boot+UART test firmware →
  `build/banner/firmware.bin`), `make firmware` (full build — WIP), `make clean`.
- **Flashing:** SD path (stock bootloader) + ROM-bootloader recovery — see
  `docs/flashing_runbook.md`. The banner image is verified against every
  vendor-bootloader constraint (SP in SRAM, reset top-byte `0x08`, thumb bit,
  in-slot, size ≤ 96,256 B) before it goes to the bench.

## Capacity budget (the defining constraint)

- **App slot = 96,256 B** (`0x08006800–0x0801DFFF`) behind the vendor bootloader;
  the image must fit here to stay SD-installable on stock units.
- **grblHAL does not fit** (169 KB core / 193 KB with SD — `docs/spike_grblhal_size.md`).
- **Lean base:** grbl 1.1h portable core = 13,879 B (-Os); plus the 5 AVR-coupled
  GPIO files (need `cpu_map.h` compat — A18), spindle_control (A19), the port layer,
  and features. Banner test image = 1,156 B. Tracked via `make size`; v1 target is a
  comfortable fit well under 96 KB (core + HAL + relay/laser/M6 + host serial; no
  SD/FAT in v1).
- **RAM = 20 KB** (banner image uses ~3 KB). grblHAL's sd variant wanted 88–89% —
  a second reason lean wins.

## How to work here

- Live bench: `python3 tools/bench/usb_probe.py probe|pins|mon|send ...`
  (auto-detects `/dev/cu.usbserial-*`, 115200 8N1, stdlib termios only).
  `bench_seq.py` = one-shot jog/home diagnostic. Motion-safety hard rule applies.
- Reverse-engineering / Ghidra analysis stays in the investigation workspace, never
  inside this repo.
- Firmware builds: `./tools/setup-toolchain.sh` once, then `make test` / `make size` /
  `make banner` (see Build & tooling above + README.md). The Makefile auto-detects
  the project-local `toolchain/`.
- Build progress: resume from `docs/IMPLEMENTATION_PLAN.md` (uncommitted working doc) —
  check the session log, pick the next unchecked item, record what you did there.
- **Bench debugging + GD32 hardware findings: `docs/BENCH_DEBUGGING.md`** — the iotest
  command suite (pull test, SWJ sweep, readback forensics, software reset), the
  GD32≠STM32 register gotchas (BOP/BC, SWJ_CFG), LQFP48 pin facts + the pin-number
  trap, and the resolved pin map. Read before touching pins/registers/bench.

## Hard rules

1. **Evidence or it didn't happen**: every spec claim cites an address + output file or
   a measurement. Speculation lives only in `11` (ledger).
2. **Clean-room**: the rebuild repo contains upstream grbl + our code only; no vendor
   decompiled listings; no "Genmitsu" in the project name. **Scope (owner clarification
   2026-12-07):** the boundary is the *board manufacturer's* firmware — never read/use/
   modify their payload or any disassembly of it; **public MCU info (chip-maker
   datasheets/user manuals) is fine to read and cite** (kept local-only via
   `.gitignore *.pdf`). This hygiene is what keeps the work publishable online and
   community-contributable. The carry manifest (what crosses into the scaffold repo vs.
   stays here) is `spec/14_SCAFFOLDING_PRIMER.md` §5.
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
  HC245 bus + ST7735 128×160 (vendor-custom driver), MPG pendant **supported by
  stock fw** (owner-verified 2026-12-07 — the earlier "no MPG in stock fw" agent
  claim was wrong; spec 04 §4c corrected, ledger A20), PA3 eliminated.
- Open (bench-optional / config knobs): step/dir split PA4-vs-PA15 + X/Z second signals
  (T1 software test in `14` §4), Z dir inversion (A14), planner parity (A1), panel byte
  protocol (A5, out of scope v1), settings-page offsets (A7), GD32 register compat (A10).
- Bench facts: board currently Idle; Z inverted in operator's Candle; optos encapsulated
  (no visual step/dir LEDs); PA4/PA15 fine-pitch — do not probe energized.
- 2026-12-06/07: repo initialized; spec + bench tooling imported. **D-3 resolved
  (option A — lean on gnea/grbl 1.1h)** after the grblHAL size spike + chip
  confirmation (GD32F103CBT6 = 128 KB/20 KB, ledger A15). v1 foundation committed
  (vendored grbl, board profile, air-assist relay + 18 host tests, AVR-compat
  shims, project-local toolchain, Makefile). **Port-layer first cut landed**
  (`hal/gd32f103/`) + banner test firmware; **user flashed it over SD — the stock
  bootloader's SD update chain is proven with our own image** (banner-on-serial boot
  validation pending). See README.md, docs/spike_grblhal_size.md,
  docs/flashing_runbook.md. **Structural question resolved 2026-12-07: grbl is now
  a git submodule pinned at `bfb67f0`** (in-tree copy from `fadcbbf` removed after a
  byte-identical diff vs a fresh upstream clone; provenance doc moved to
  `docs/PROVENANCE_grbl.md`; build paths now `grbl/grbl/`).
- 2026-12-07 (bench): banner firmware **confirmed running on the board** — `alive`
  heartbeat @ exactly 2.0 Hz on /dev/cu.usbserial-10 (boot chain + HSE→PLL 72 MHz +
  USART1 @115200 all proven; clean text rules out the HSI fallback; image survived a
  power-cycle reboot). **Boot-banner text captured 2026-12-07 12:09:30** by the
  initial-serial-traffic method (board has no reset button; CH340 DTR/RTS
  unpopulated ⇒ the SD-update jump-to-app is the capture trigger): all 4 banner
  lines + `alive` — transcript in `docs/bench_evidence.md`. `usb_probe.py mon`
  hardened to survive serial-link loss during power-cycles (uncommitted pending
  review).