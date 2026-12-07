# 14 — Scaffolding Primer (open-genmitsu build instructions)

> Audience: whoever (human or agent) starts the build. Read the spec index in
> `README.md` first; this doc converts the findings into build steps and expectations.

## 1. What we are building

An open-source GRBL-based firmware for the Genmitsu 3018-ProVer-V2 (GD32F103),
clean-room per `README.md` rules: upstream gnea/grbl **unmodified** as a library
(fork point `bfb67f0`, v1.1h+3, see `12`), plus our own HAL/drivers/features.
Goals G1–G5 in `10` §1 (fix USB-update gap, better panel UX, ATC, hostlink, USB
update). Configurability policy in `10` §4b is a **hard requirement**: one
`board_config.h` per machine; no hardcoded pins anywhere in feature code.

## 2. Build steps

1. **Repo skeleton** per `10` §3: `grbl/` (git submodule pinned at `bfb67f0`,
   NO-EDIT; library at `grbl/grbl/`), `hal/board/<board>/`,
   `hal/`, `drivers/`, `features/`, `tools/`, `docs/`.
   **Decision D-2 (`12` §7):** grbl is an **unmodified** library (git submodule
   pinned at `bfb67f0`); only the
   MCU-shaped port surface (`main, serial, stepper, eeprom, cpu_map, config`) is
   replaced by our GD32 layer.
   **Hardware-agnostic base (`10` §4c):** core/drivers/features never reference pins,
   peripheral bases, or board names; everything machine-specific lives in
   `hal/board/<board>/board_config.h` (pins + capability flags) and `hal/<mcu>/`.
2. **Board profile `3018_prover_v2`**: pin map from `04` §2/§4b (PA2→X, PA4/PA15→Y pair,
   PA5→Z, PA8→spindle PWM, PA11→air, PB4→E-stop, PB6/7/8→limits, PC0→probe,
   PA9/10→USART1 115200, PB10/11→USART3 9600, PB12–15→SPI2 SD, PA6/PA7+→panel HC245
   bus); per-axis `STEP_PIN/DIR_PIN` + polarity + `SWAP_STEP_DIR` knobs (§4b safety
   net); **PA3 excluded** (board-NC, variant-shared fw); Z dir inverted by default
   (ledger A14); settings defaults = vendor block in `08` §6.
3. **HAL**: startup/clocks/NVIC; USART1 ISR (115200); USART3 ISR (9600, ring);
   SPI2 SD driver; TIM2 step ISR (pulse + dir XOR, vendor-like or upstream-style —
   our choice, documented); TIM1 CH1 PWM (PA8, dynamic or fixed carrier — documented
   delta, `05`); TIM4 service tick.
4. **Storage**: our own wear-levelled flash page (A/B + CRC32), NOT the vendor layout
   (`08`); `$0–$132` semantics + vendor options in `$133+`.
5. **Protocol**: upstream serial/protocol/report default; vendor realtime char table
   and status-field trims behind config flags (`07` §2/§3); keep `Pn:` visibility as an
   improvement (stock hides it).
6. **Update path (G5)**: SD contract compatible with vendor bootloader (`01` §6:
   `firmware.bin` at SD root, app @0x08006800, valid reset vector; no crypto needed);
   ADD USB update (bootloader-mode hook + USART1 write protocol with CRC).
7. **Panel UI**: new UX per `13` §2 (persistent status bar incl. Pn, alarm-recovery
   screens, jog page, wizards w/ confirms, settings editor, update screen); display =
   ST7735 128×160 over our own driver on the HC245 bus (stock driver is vendor-custom,
   `06` §3c addendum); pin a permissive ST7735 lib + font pack.
8. **Wireless (optional, later)**: ESP32 JSON-RPC parity only if interop desired; we
   define our own protocol (`09`).

## 3. Expectations / quality bar

- Every pin, baud, timer, or protocol behavior in code traces to a spec cite or a
  config flag — **no undocumented guesses** (ledger `11` discipline).
- Clean-room: no vendor decompiled listings in the repo; specs only.
- Bench-verify on first power-on with the test plan in §4 before trusting any mapping.

## 4. First power-on test plan (open firmware, live machine)

Safety: 24 V on, hand on E-stop, travel clear, one test at a time.

| # | Test | Pass criterion |
|---|---|---|
| T1 | **Step/dir map by software**: drive each candidate pin (PA2, PA4, PA5, PA15, PB1, PB9, PA0, PA1) as a lone step output from `board_config`; jog each axis | each axis responds to exactly one pin as step; the paired pin is dir; resolves PA4-vs-PA15 and the X/Z second signals **without probing** (user constraint: fine-pitch, not safe to probe energized) |
| T2 | Z direction | Z− moves down; correct via `$3`/profile if inverted (A14) |
| T3 | E-stop + limits | trigger PB4/PB6/7/8 → correct state + `Pn:` visible in our status |
| T4 | Probe cycle | PC0 probe triggers cycle |
| T5 | Spindle + air | PWM on PA8; air per `AIRASSIST_MODE`; M3/M4/M5, M8/M9 behavior |
| T6 | Panel | LCD init, key scan, menu nav per `13` |
| T7 | Updates | SD update via vendor bootloader on stock unit; USB update on ours; recovery from bad image |
| T8 | Host compat | Candle/UGS connect; status parses; jog via host |

Record results back into `11` (close A2/A14 or adjust profile).

## 5. Clean-room carry manifest (what the scaffold repo receives)

The rebuild repo may contain **only** (a) upstream grbl, (b) our code, (c) our
specs/manifests. Everything else stays in the investigation workspace.

**Carry over:**

| From investigation workspace | Into repo | Notes |
|---|---|---|
| `genmitsu/spec/` (00–14 + README) | `docs/spec/` | the contract; Ghidra `FUN_*` names are generated symbols, not vendor names — acceptable |
| `genmitsu/grbl/` @ `bfb67f0` | `grbl/` | upstream **git submodule**, unmodified (pinned `bfb67f0`; see `docs/PROVENANCE_grbl.md`) |
| `AGENTS.md` | repo-root `AGENTS.md` | adapt paths; keep hard rules (evidence, clean-room, motion safety, config-not-guesses, HW-agnostic base) |
| `genmitsu/analysis/usb_probe.py`, `bench_seq.py` | `tools/bench/` | our stdlib-only bench tooling for T1–T8 verification |

**Do NOT carry (contamination or superseded):**

- `genmitsu/analysis_output/` — verbatim vendor decompilation (`decompiled_all.txt` etc.).
- All vendor binaries/dumps: `firmware_dump.bin`, patched/OTA bins, ELF wrappers, Ghidra
  projects (`ghidra_clean*`, `ghidra_proj`, `firmware_dump.bin_ghidra`), Ubuntu-era
  outputs, `Genmitsu stock packages/` (vendor AVR hex + docs),
  `Genmitsu_Wireless_Controller_v1.1.1.bin`.
- Root investigation notes (`PLAN.md`, `NOTES.md`, `SESSION_FINDINGS.md`,
  `FIRMWARE_FILES.md`, `SD_FLASHING_GUIDE.md`, `Programming in bootloader.md`) — our
  working notes referencing vendor artifacts; fully superseded by the spec set
  (flashing facts live in `01`/`14`).
- `genmitsu/screens/`, `IMG_2009.png` — vendor UI/board photos; reference-only, keep in
  workspace (UX requirements already captured in `13`).
- `genmitsu/analysis/ExtractAll.java`, `FindRefs.java` — stay in workspace; re-analysis
  runs there, never inside the rebuild repo.

**Rule of thumb:** if an artifact is a vendor artifact or a verbatim vendor-derived
listing, it stays behind. If it is upstream code, our code, or our cite-backed spec, it
crosses.