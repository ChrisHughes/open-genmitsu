# Spike report — grblHAL flash budget on the GD32F103 128K board (D-3 evidence)

> **Date:** 2026-12-06. **Status:** complete — **chip confirmed GD32F103CBT6
> (128 KB / 20 KB), ledger A15 resolved ⇒ option C dead ⇒ D-3 = option A.**
> **Verdict:** grblHAL (master) does **not** fit the vendor-bootloader app slot
> (96,256 B) on this 128K part — best case is **1.76× over** without SD, **2.01×**
> with SD. See §6.
> **Harness (tracked):** `spike/Makefile` + `spike/open3018_spike.ld`.
> Clones/toolchain are gitignored scratch: `spike/STM32F1xx`, `spike/Simulator`,
> `spike/toolchain/`.

## 1. Question

Can grblHAL (core + STM32F1xx driver) fit the **96,256 B app slot**
(`0x08006800–0x0801DFFF`) that the vendor bootloader streams `firmware.bin`
into, with the feature set we need: core G/M-codes, M3/M4/M5/M7/M8/M9,
limits/probe/E-stop, UART serial, **SD card** (vendor update contract + offline
controller job run), spindle PWM, M6/ATC hooks?

## 2. Method

- Cloned `grblHAL/STM32F1xx` @ master (pushed 2026-12-06) **with submodules**
  (core, sdcard, keypad, odometer, plugins, spindle, …) and
  `grblHAL/Simulator` into `spike/` (gitignored).
- Toolchain: **Arm GNU Toolchain 14.3.1** (newlib-nano) under `spike/toolchain/`
  (gitignored). Note: brew's `arm-none-eabi-gcc` 16.2 ships **without newlib** —
  a C library is required; the Arm toolchain (or xPack/PlatformIO) supplies one.
- Custom linker script `open3018_spike.ld` (our code, tracked):
  - `FLASH` ORIGIN `0x08006800`, LENGTH `0x17800` → ends exactly at `0x0801DFFF`.
  - `RAM` 20 KiB (GD32F103CB-class).
  - grblHAL flash-NVS absolute symbols `_EEPROM_Emul_Start = 0x0801E000`,
    `_EEPROM_Emul_Sector = 2` (2 × 1 KiB pages ≥ `NVS_SIZE` 1536; outside the
    app slot; clear of the vendor flag word @ `0x0801F108`). `Src/flash.c`
    reads these as absolute symbols (`&sym` → symbol value).
  - Vector table lands at `0x08006800` — the vendor bootloader contract
    (`01` §2/§6: word0 = SP in SRAM, word1 = reset). `SystemInit` sets
    `SCB->VTOR = 0x08000000 | VECT_TAB_OFFSET` with `VECT_TAB_OFFSET=0x6800`;
    verified the VTOR code in `system_stm32f1xx.c` is **not** density-gated.
  - Deliberately **no** `/DISCARD/` of libc/libm/libgcc (a CubeIDE quirk in
    `STM32F103RCTX_FLASH.ld` that would discard newlib members).
- Build (`spike/Makefile`): board stand-in `BOARD_CNC3040`, `STM32F103xB`,
  `USB_SERIAL_CDC=0` (UART board), `RX_BUFFER_SIZE=512`, `NVS_SIZE=1536`,
  `HSE_VALUE=8MHz`, `OVERRIDE_MY_MACHINE`. Variants: `core` / `sd`
  (+FatFs + sdcard plugin) × {-O2, -Os} × {LTO 0, 1} × `TRIM=1`.
- `TRIM=1` excludes: `Src/i2c.c`, `hal_i2c/pcd/pcd_ex/ll_usb`, `modbus_rtu`,
  `stream_json`, `ngc_expr`, `ngc_flowctrl`, `pid`.
- Known upstream gaps confirmed while building: **no `STM32F103C8TX_FLASH.ld`
  in the repo** (referenced by `platformio.ini` but absent) and **no C8/128K
  Eclipse configuration** in `.cproject` (only F103RC/F103ZE) — the 128K link
  path is broken/abandoned upstream; our ld fills that gap.

## 3. Results — placed flash bytes (budget = 96,256 B)

| Variant | -O2 | -O2+LTO | -Os | **-Os+LTO** |
|---|---|---|---|---|
| core (trim) | 195,480 | 199,568 | 174,392 | **169,192** |
| sd (trim)   | 222,816 | 226,536 | 199,300 | **193,428** |

- Best case core = **175.8% of budget** (over by 72,936 B); with SD = **200.9%**
  (over by 97,172 B).
- RAM (20 KiB): core ≈ 15.7–15.9 KB (77–79%); sd ≈ 18.0–18.1 KB (88–89%) —
  fits, but tight with SD (RX buffers + NVS + heap/stack reservations).
- **Optimizer findings** (the "did upstream miss size opts?" question):
  - `-Os` beats `-O2` by **21,088 B (10.8%)** — official Eclipse configs use
    -O2/-O3, so real size headroom exists…
  - …but **LTO adds only ~5.2–5.9 KB (3%)** on top of -Os.
  - **File-level TRIM saved 0 B** — `--gc-sections` already removed every
    excluded module. The 169 KB is code *reachable from entry points*.
  - libgcc **double-precision FP emulation** (~5–8 KB) is linked:
    `report.c`/`planner.c`/`motion_control.c` use `double`. newlib-nano
    printf ≈ 3–5 KB. (A lean rewrite using float-only would reclaim both.)

## 4. Corroborating upstream data points

- Release **20230714** "Final release for STM32F1xx variants with 128K flash":
  *"There are only 500 bytes of flash left so no room for planned changes."*
  → a full-featured 2023 build filled the **entire 131,072 B chip**. Our slot
  is 34 KB *smaller* than the chip that build already saturated.
- Release **20250514** "Last version for 128K flash devices" (frozen). README:
  128K support frozen *"due to lack of memory"*; builds >20250116 drop advanced
  G-codes on 128K pills; footnote: 128K F103CB *"not recommended due to limited
  memories"*.
- Vendor firmware (grbl 1.1f-era core + full vendor UI/menu + SD update +
  spindle SM, register-level HAL) = **82.7 KB** on this hardware (`00` §3) —
  proof a lean 1.1-era core fits 96 KB with room for our features.
## 5. Why file-trimming cannot close the gap

The placed code is a hard-referenced core feature set (sizes pre-gc, ≈ placed):
`settings.o` ~30 KB (setting table + descriptions), `gcode.o` ~19 KB,
`report.o` ~18 KB, `ioports.o` ~9 KB, `system.o` ~7 KB, `ngc_params.o` ~6 KB,
`crossbar.o` ~4 KB, plus `modbus`/`canbus`/`regex` (pulled in by `ngc_params`/
`report`), ST HAL (tim/spi/uart — small post-gc; the driver's stepper path is
register-level), and FatFs+sdcard (**+24.2 KB** for SD). Excluding
`crossbar`/`ioports`/`ngc_params`/`regex`/`canbus`/`modbus` **breaks the link**
(hard references documented inline in `spike/Makefile`). Patching all of these
out has a realistic floor of ~100–120 KB + 24 KB SD — still over budget, and it
means maintaining a permanently diverged core fork against an active upstream.

## 6. Verdict & options

**grblHAL master cannot fit the 96 KB app slot on a 128K part.** Options, in
recommendation order:

- **A. Lean firmware, grblHAL as reference (recommended if chip = 128K).**
  Base: gnea/grbl 1.1h (spec `12` D-2) + register-level GD32 HAL + FatFs/SD.
  Adopt grblHAL's *architecture* (board-profile capability headers, plugin
  seams, `$`-settings extension namespace, `COMPATIBILITY_LEVEL`-style knobs)
  and the *feature semantics* we want — native M6/ATC (`$TLR`/`$TPW`, G59.3
  touch-off, modes), M7 mist, report extensions — as lean native code. The
  vendor's 82.7 KB proves the budget; we control every byte (no unused
  upstream features). Cost: we own the port layer (as D-2 anticipated).
- **B. Fork & gut the grblHAL core.** Realistic floor ~100–120 KB (+24 KB SD)
  → still over 96 KB on 128K; permanent divergence from an active upstream.
  Not recommended on 128K.
- **C. Keep grblHAL as-is — only viable if the chip is 256K (F103RC-class).**
  169 KB (core) / 193 KB (sd) fit 256K, but an image written from `0x6800` by
  the vendor updater (which does no size check) would run over the vendor
  settings page @ `0x1E000` + flag word @ `0x1F108` → relink with our NVS at
  the top of flash (e.g. `0x3F000`) and image length = file length. Hacky but
  functional; keeps the upstream plugin architecture + sender compatibility.
- **D. Two-stage installer** (small first stage < 96 KB that installs our own
  bootloader + full app). Adds field complexity; on 128K it collapses into
  A/B anyway (unmodified grblHAL still doesn't fit), so only relevant with C.

**Decisive fact — RESOLVED 2026-12-06: chip = GD32F103CBT6 (Gigadevice), 128 KB
flash / 20 KB SRAM, LQFP48** (markings GD32F103/CBT6/GD18E92/DJ2507; user-read).
⇒ **option C (256K) is dead**; the 96,256 B app slot is a hard ceiling. ⇒
**D-3 = option A (lean firmware, grblHAL as reference).** Note the 20 KB SRAM is
*also* tight for grblHAL (sd variant = 88–89%), a second independent argument for
lean: the grbl 1.1-era core is RAM-lean (runs on 2 KB AVR), so a lean build has
large RAM headroom where grblHAL does not. → ledger A15.

## 7. Harness notes / reproduction

- `cd spike && make V=core OPT=-Os LTO=1 TRIM=1` (clones + toolchain must be
  present per §2). `make matrix` runs the grid; `make V=sd …` adds SD.
- `V=panel` currently hits a driver constraint:
  `#error "Too many options that requires a serial port are enabled!"`
  (serial-port budget = 2; SD + serial keypad + … exceeds it). The panel
  transport needs a design decision regardless of base (USART3 vs HC245 bus).
- Simulator (grblHAL/Simulator) on macOS: **builds successfully** with
  `cmake .. && make` (host compiler; produced `grblHAL_sim` +
  `grblHAL_validator`). Run with `socat` pseudo-serial or `-p <port>` telnet
  mode (no socat needed); SD emulation via `-d <dir>`; limit/E-stop injection
  via stdin in telnet mode. Runtime smoke tests deferred to scaffolding.
- Map-file analysis caveat: GNU ld map per-file attribution double-counts
  merged string-pool runs; use `--print-memory-usage` totals (the RESULT lines)
  as ground truth, not per-file map sums.