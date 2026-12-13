# Bench Debugging Playbook & GD32 Hardware Findings

> Durable reference for working on the GD32F103CBT6 3018-ProVer-V2-class board.
> Captures the hardware facts + debugging methods established in the 2026-12-07
> session (M1 IO bring-up). Read this before touching pins, registers, or the
> bench rig. Companions: `docs/bench_evidence.md` (raw captures),
> `docs/IMPLEMENTATION_PLAN.md` (progress), `hal/board/3018_prover_v2/board_config.h`
> (authoritative pin map).

## 1. GD32F103 is NOT STM32F103 at the register level (bench-confirmed)

"STM32F103-compatible" is true for most peripherals but three differences bit us —
verify on the real chip, don't assume:

- **GPIO set/clear = BOP/BC, not BRR/BSRR.** GD32: `BOP` (offset 0x10, write-1-to-
  SET) / `BC` (offset 0x14, write-1-to-CLEAR). STM32: `BRR` (0x10, clear) / `BSRR`
  (0x14, set+reset). **Offset 0x10 semantics are inverted** (STM32 BRR clears, GD32
  BOP sets). Confirmed by the iotest BOP/BC self-test (`s`).
- **AFIO SWJ_CFG encoding differs; STM32's "disable both" value is FORBIDDEN.** GD32
  calls the register `AFIO_PCF0` (offset 0x04 — same address as STM32's MAPR).
  `SWJ_CFG[2:0]` (bits 26:24): `000` reset (all debug pins held) / `001` JTAG+SWD on
  **without NJTRST** (frees PB4) / `010` JTAG-DP off, SW-DP on (frees PA15/PB3/PB4) /
  `100` JTAG+SWD off (frees all five). **`011` and above are forbidden — writes are
  silently ignored** (GD32F10x UM Rev3.0 Table 7-3). The STM32 recipe `SWJ_CFG=011`
  does *nothing* on GD32. Confirmed by the `j` sweep + readback forensics.
- **PB4 = NJTRST in PU mode after reset** (UM §7.3.1) — it reads `1` forever until an
  SWJ release takes. This was the "E-stop stuck at 1" bug (compounded by a wrong pin — §3).

## 2. LQFP48 package facts + the pin-number trap

- **GD32F103CBT6 = LQFP48** (128 KB flash / 20 KB SRAM; ledger A15). Datasheet
  Table 2-8 is the authoritative pinout.
- **Port C on LQFP48 = PC13/PC14/PC15 ONLY.** PC0–PC12 do not exist (64/100-pin
  variants only). Reading PC0 = a phantom/floating pin — why "probe = PC0" read floating.
- **⚠️ Physical pin NUMBERS differ between LQFP48 and LQFP64.** Tracing a wire to
  "pin N" against the 64-pin table maps to the WRONG GPIO. This trap mis-assigned the
  stepper pins once already. **Always cross-check a physical pin against the LQFP48
  table (Table 2-8) when mapping it to a GPIO.**
- JTAG/SWD pins (LQFP48): PA13 JTMS/SWDIO (34), PA14 JTCK/SWCLK (37), PA15 JTDI (38),
  PB3 JTDO (39), PB4 NJTRST (40). The resolved step/dir map avoids all five.

## 3. Resolved pin map (owner 48-pin trace, 2026-12-07 — authoritative)

`board_config.h` mirrors this; spec `04` §4c documents it.

| Function | Pin(s) | Notes |
|---|---|---|
| Limits X/Y/Z | PB6 / PB7 / PB8 | bench-verified: normal 0 → triggered 1; **PSU must be on** (rail-powered opto stage) |
| E-stop | **PB2** (pin 20) | bench-verified; plain GPIO (also BOOT1, irrelevant when BOOT0=0); → feed-hold + alarm, manual $X/reset clear |
| Probe | **PB3** (pin 39) | bench-verified; **= JTDO, a JTAG pin → needs the SWJ release** to read |
| X step / dir | PA2 / PA5 | step pins PA2/3/4 corroborated by binary init mask `0x001C` |
| Y step / dir | PA3 / PA6 | |
| Z step / dir | PA4 / PA7 | Z-dir inversion (A14) pending motion-verify (T2) |
| Spindle/laser PWM | PA8 (TIM1_CH1) | output verify pending M2 motion test |
| Air assist / relay | PA11 | bench-verified output; `air_assist` feature owns it (mode = board option: RELAY_FWD_REV for the relay-invert board, LASER for laser) |
| Host serial (CH340) | PA9/PA10 (USART1 115200) | |
| Panel/wifi UART | PB10/PB11 (USART3 9600) | |
| SD (SPI2) | PB12–PB15 | v2 |
| HC245 panel bus | **re-identify in v2** | old "PA6/PA7=HC245" was a misread (they are Y-dir/Z-dir) |

**Input polarity convention: rest = 0, actuated = 1** (all input circuits share the
topology: pulled to 0 at rest, released to 1 by the pull-up on actuation). M2's
io_state / $5 / $6 invert + E-stop active-level logic build around this.
## 4. Bench debugging playbook

**The iotest firmware** (`make iotest` → `build/iotest/firmware.bin`, source
`test/iotest_main.c`) is the bench workhorse — a banner-style image with a serial
command suite (polled RX, USART1 115200). It reports raw pin levels every 500 ms
(`X:… Y:… Z:… ES:… PR:… AIR:…`) and never drives motion (step/dir held low).

| Cmd | Action |
|---|---|
| `a` | toggle air-assist (PA11) — output path + relay check |
| `s` | BOP/BC self-test (set→read 1, clear→read 0) — GD32 GPIO layout |
| `j` | SWJ_CFG encoding sweep (writes 000/001/010/100 + readback + samples a pin) |
| `u` | **pull test** — read a pin with pull-up then pull-down (see below) |
| `x` | aux-enable sweep (drive candidate enable pins, watch inputs) |
| `p` | pin hunt — read candidate pins as inputs (find an unknown signal) |
| `e` | E-stop pin test (read PB4/PB1/PB3/PB9 as inputs during actuation) |
| `r` | **software reset** (AIRCR SYSRESETREQ) — reruns the boot chain, USB power intact |
| `h` | help |

**Key methods:**
- **Pull test (`u`)** — the go-to for "is this pin dead or held?": read with pull-up,
  then pull-down. A free+undriven pin follows the config (PU=1/PD=0); a pin held high
  by a driver or NJTRST stays 1 in both (PU=1/PD=1); driven-low reads 0. Non-destructive.
- **Register readback forensics (`[diag]` boot lines)** — print RCC_APB2ENR / AFIO_PCF0
  / CRL nibbles at boot. Rules out clock-gating, config-write failures, and JTAG
  ownership in one capture.
- **Software reset (`r`)** — the board has NO reset button and CH340 DTR/RTS are
  unpopulated (no auto-reset). `r` (AIRCR SYSRESETREQ) reruns the full boot chain
  (vendor bootloader → app) with USB power intact, so `mon` captures boot output live.
- **Boot capture without a reset button** — (1) run `mon` first, then SD-update (the
  bootloader's jump-to-app right after writing = the boot output), or (2) `mon 60 r`.
- **`usb_probe.py mon [secs] [CMD]`** — timestamped RX monitor; optionally sends a
  one-shot command at start (e.g. `mon 30 j`); survives link loss (reconnects through
  a power-cycle). `send LINE` for one-shots.
- **Physical trace + datasheet cross-check** — trace the circuit (opto output → MCU
  pin), then confirm the pin number against the **correct package's** datasheet table
  (LQFP48 = Table 2-8). The #1 trap is using the 64-pin table for a 48-pin board.

## 5. Debugging lessons from the 2026-12-07 session

- **"E-stop stuck at 1":** two compounding causes — (a) the spec's pin (PB4) was wrong
  (real = PB2), and (b) PB4 is NJTRST, held high after reset, and the STM32-style
  SWJ release (011) is forbidden on GD32 so it never freed. Fix = GD32 encoding (010)
  + the correct pin. Lesson: a "dead" input can be a wrong pin AND a held pin.
- **"Probe floating":** the spec's PC0 is a phantom pin on LQFP48 (Port C = PC13-15).
  Real probe = PB3 (= JTDO, needs SWJ release). Lesson: check the package before
  trusting a pin; a floating read can mean "no such pin."
- **"Stepper pins wrong":** the first trace used the 64-pin table → wrong GPIOs.
  Re-trace against LQFP48 → PA2-7. Lesson: pin numbers are package-specific.
- **Negative evidence is weak:** "no MPG strings / no EXTI IRQ" did NOT mean "no MPG
  support" (the owner verified stock fw supports it — it's polled). Absence of a
  signal in a binary/string scan is not proof of absence.
- **The bench is the oracle:** GD32≠STM32 (SWJ_CFG, BOP/BC) was only settled by
  readback + functional sweeps on the real chip, not by the "compatible" assumption.
- **iotest-as-workhorse paid off:** one bench image + a command suite (pull test,
  sweeps, readbacks, software reset) turned a multi-hour multi-hypothesis hunt into
  short, decisive bench rounds.

## 6. Panel UI + SD bench findings (2026-12-12, rounds 2–3 — all owner-confirmed)

- **ST7735S orientation:** `madctl = 0xC0` (MY|MX = 180° rotate, no MV swap) is
  correct for this panel's mounting — owner bench-confirmed.
- **ST7735S GRAM geometry — the 1-px white column:** the visible area sits at
  GRAM columns **2..129** / rows **1..160** (the standard `colstart=2` geometry
  every ST7735S library uses). `xoff=1` wrote GRAM 1..128 — one column short —
  so the last visible column showed unpainted (white) RAM. **`xoff=2, yoff=1`**
  covers the visible slice exactly — owner-confirmed. Rule of thumb: a white
  column/row at one edge = the CASET/RASET window is one column/row short on
  that side; nudge the offset toward the high end.
- **The 5×7 font's 'u' glyph** was malformed (right stroke one row short +
  detached bottom curve → read as a 'v' with an extra stem). Fixed to
  `{0x3C,0x40,0x40,0x40,0x3C}` (full stems + bottom bar). Lesson: bitmap-font
  bugs are silhouette bugs — verify glyphs by their rendered shape, not just
  their byte values.
- **`spi2_cs(true)` asserts LOW** (`spi_gd32.c`: `gpio_write(pin, !assert)`).
  `sd_init()` had the polarity inverted twice — CS low during the spec-required
  CS-high power-up clocks, and CS left LOW at the tail, so every later LCD
  transaction on the shared bus was also seen by the card. Lesson: check CS
  polarity against the driver implementation, not the call-site comment.
- **SD hot-plug:** a boot-only probe misses insert/remove while running (the
  status-bar SD flag sat "stuck on"). A CMD0-only presence poll (`sd_present()`
  in `sd_gd32.c`: init clock, 0x80 response budget, ~1 ms with a card / ~11 ms
  worst case absent) runs comfortably at a 1 Hz cadence beside the UI key
  scanner. Caveat: CMD0 resets a mounted card to idle — re-init before reads.
- **SD response timeout vs the MISO pull-up:** MISO (PB14) has an internal
  pull-up, so an ABSENT card holds MISO high and every response wait times out.
  The old `SD_RESP_TIMEOUT` 0x80000 × 20 CMD0 retries ≈ **5 minutes** of hang at
  the 281 kHz init clock; 0x400 (still 128× the SD spec's 8-bit window) fails a
  no-card probe in ~0.6 s.
- **SD + LCD share SPI2:** SD CS = PB1, LCD CS = PB12, both GPIO over shared
  SCK/MOSI(/MISO). Keep the SD deselected (CS high) during LCD traffic —
  `sd_init()`/`sd_present()` both end with `spi2_cs(false)`. In `uitest` the SD
  probe runs after LCD bring-up (the SPI2 re-init never touches the LCD CS pin).
  short, decisive bench rounds.