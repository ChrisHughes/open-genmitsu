# Open-Genmitsu Firmware — Clean-Room Functional Spec

> **Purpose.** Deconstruct the Genmitsu 3018 ProVer V2 vendor firmware ("Grbl for ARM32"
> V3.2, build 20250319, extracted from a GD32F103) into a functional specification,
> subsystem by subsystem, so an open-source "open-genmitsu" firmware can be rebuilt from
> these documents on top of upstream GRBL (gnea/grbl, GPLv3).
>
> **Method.** Static analysis only (Ghidra 12.2 decompilation of `firmware_dump.bin`,
> hardware continuity/scope measurements, vendor-observable behavior). Every claim below
> is tagged:
> - **[UPSTREAM]** — matches stock gnea/grbl 1.1f behavior; the rebuild inherits upstream code.
> - **[VENDOR]** — vendor layer/modification observed in the binary; the rebuild re-implements
>   it from the spec (clean-room: our own code, no vendor decompiled listings).
> - **[TBD]** — not yet resolved; tracked in `11_OPEN_QUESTIONS.md`.
>
> **Clean-room rules** (see SD_FLASHING_GUIDE.md §8): the rebuild repo contains only
> upstream GRBL source + our own re-implementation driven by these specs and by our own
> hardware measurements. No vendor binaries or verbatim decompiled listings are
> redistributed. "Genmitsu" is not used in the project name.

## Spec index

| File | Contents | Status |
|---|---|---|
| `00_SYSTEM_OVERVIEW.md` | Hardware, memory map, boot flow, firmware identity | drafted; flash layout corrected 2025-12-05 (app end 0x1AA02, settings page 0x1E000) |
| `01_BOOTLOADER_AND_UPDATE.md` | Bootloader region spec: SD updater, FMC driver, validation, jump-to-app | drafted from prior session; refine |
| | `02_GRBL_CORE_DELTA.md` | Delta vs upstream grbl 1.1f: what is stock, what is vendor | drafted; [FILL] markers pending |
| `03_GCODE_MCODE_SPEC.md` | G/M-code parser behavior, modal state bytes, error codes | drafted from prior session; refine |
| | `04_PINOUT_GPIO_MAP.md` | Complete GPIO/peripheral pin map | partial: PB10/PB11=USART3; step/limit pins need `.data` table resolve (Q2) |
| | `05_SPINDLE_TIMERS.md` | Spindle PWM, timer usage, state machines | partial: IRQ map resolved (TIM2=stepper ISR, TIM3, TIM4, USART1/3 ISRs); PWM decode open (Q9) |
| | `06_OFFLINE_CONTROLLER_UI.md` | Offline panel UI: feature set, transport | **CORRECTED 2026-12-10:** panel is **GPIO/bit-bang** (HC245 + ST7735-class TFT), NOT a UART terminal; phantom `FUN_0800F6F6` removed. Full map in `18` (Q3 resolved) |
| | `07_SERIAL_PROTOCOL.md` | GRBL protocol + vendor extensions, realtime chars | status fragments resolved; `$J=` jog-injection found; realtime char table open (Q4) |
| | `08_STORAGE_SETTINGS.md` | Settings persistence ($0–$132), EEPROM/flash layout | **RESOLVED**: 1 KB FMC page @0x0801E000, magic 0x0B + checksum, RAM mirror (Q1) |
| | `09_WIRELESS_CONTROLLER.md` | ESP32 "wireless controller" image analysis; TX/RX sharing claim | **CORRECTED 2026-12-10 (owner):** unit docks on **USB** (shares USART1) + has its **own SD slot**; "wifi module" header not populated; USART3 auth = vestigial, **do NOT implement** (Q7 resolved) |
| `10_REBUILD_ARCHITECTURE.md` | open-genmitsu repo layout, module plan, feature additions (bootloader mode, ATC, host messaging) | budget resolved: ~13.6 KB free in app slot (Q8) |
| `11_OPEN_QUESTIONS.md` | Unresolved questions and how each will be resolved | living: Q1, Q5, Q6, Q8 resolved; Q2, Q3, Q4, Q9 partial; assumptions ledger A1–A12 |
| `12_UPSTREAM_INTEGRATION.md` | Fork point, seam policy, spec→upstream mapping | new 2025-12-06 |
| `13_UI_UX_PLAN.md` | Offline panel: current behavior map + improvement plan | new 2025-12-06 |
| `14_SCAFFOLDING_PRIMER.md` | Build instructions, findings digest, first-power-on test plan | new 2025-12-06 |
| `15_DRIVER_ALARM_SUPPLEMENT.md` | Driver/alarm behavior supplement | **§3–§4 SUPERSEDED by `20` (2026-12-13)** — PB3 is the *probe* pin, not a polled driver-alarm input; E-stop = PB2 finding stands |
| `16_STEPPER_STEP_PATH.md` | Stepper step-path decode | **§7 SUPERSEDED by `20` (2026-12-13)** — "PB3 = driver-alarm input" corrected; step-path / TB67S109A wiring findings stand |
| `17_SD_FILE_IO_AND_UPLOAD.md` | SD file I/O, serial upload path, bootloader update (Section H) | **resolved 2026-12-10**; USART3-auth boot-gate claim retracted (owner) |
| `18_OFFLINE_PANEL_LCD_AND_KEYS.md` | Offline panel LCD (ST7735-class) + keystroke + UI state-machine map | **new 2026-12-10** — clean-agent UI build reference |
| `19_PANEL_UI_STATE_MACHINE.md` | Panel UI state-machine blueprint: modes, input/action/render seams, extension points (ATC / spindle-reverse / MPG / calibration) | **DRAFT 2026-12-11** — awaiting owner input (§9) |
| `20_ALARM_SYSTEM.md` | Alarm system: state machine, latch/unlock semantics, and the dual-purpose PB3 probe/alarm line | **NEW 2026-12-13** — authoritative alarm spec; **supersedes/corrects `15` §3–§4 + `16` §7** (PB3 = probe pin, no background driver-alarm polling) |

## Source artifacts

| Artifact | Path |
|---|---|
| Stock flash dump | `genmitsu/firmware_dump.bin` (131,072 B @ 0x08000000) |
| Patched images (prior work) | `genmitsu/firmware_v1_M3decoupled_full.bin`, `firmware_v2_M4dir_full.bin`, `firmware.bin` |
| Upstream GRBL clone | `genmitsu/grbl/` (gnea/grbl, 1.1f-generation) |
| Wireless controller image | `Genmitsu_Wireless_Controller_v1.1.1.bin` (ESP32, ESP-IDF v4.4.4, built 2023-04-20) |
| Board photo (signal chain + bootloader wire) | `IMG_2009.png` |
| Prior analysis docs | `genmitsu/NOTES.md`, `SESSION_FINDINGS.md`, `FIRMWARE_FILES.md`, `SD_FLASHING_GUIDE.md` |
| Vendor stock packages (added 2025-12-06) | `Genmitsu stock packages/` — **AVR-era kit**: `Grbl firmware and update tool/` (XLoader.exe + avrdude + libusb0, stk500/Arduino-bootloader protocol, `grbl 1.1f.hex` = vendor AVR build `[VER:1.1f.20170801:]`, `grbl0.9j.hex`, `Firmware update method.doc`) and `3018 Prover V2 Lite U盘资料 231018/` (CH340 drivers, Candle/UGS, test G-code). **AVR-only flashing tool — does not apply to the GD32 V2 board.** |
| Ubuntu-era agent work (cross-reference source) | `genmitsu/ghidra_analysis_output*.txt` (13 dumps: PA11 hunt, M-code state writes, pump/PWM raw disasm, GPIO xrefs), project DBs `genmitsu/ghidra_proj/GenmitsuProj.rep`, `genmitsu/ghidra_clean/CleanProj.rep`, `genmitsu/firmware_dump.bin_ghidra/`, `pyghidra_extract*.py`. Used to corroborate/correct current findings (e.g. A9 single-modal-struct). |
| | Ghidra project (canonical) | `genmitsu/ghidra_clean2/CleanProj` (program `firmware_wrapped.elf`, ARM:LE:32:Cortex @ 0x08000000) |
| | ELF wrapper | `genmitsu/firmware_wrapped.elf` (raw dump + ELF32 header @ 0x08000000) |
| | Extraction script | `genmitsu/analysis/ExtractAll.java` (run via analyzeHeadless -postScript; pyghidra path `analysis/extract_all.py` kept for reference, deadlocked on JDK25) |
| | Extraction outputs | `genmitsu/analysis_output/*.txt` (inventory, callers, strings, xrefs_periph, vectors, literals, decompiled_all) |