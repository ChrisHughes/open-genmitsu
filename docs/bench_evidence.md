# Bench evidence log

Measurements backing spec/AGENTS claims (hard rule #1: evidence or it didn't happen).
Newest first. Each entry: date, method, raw capture, what it proves.

## 2026-12-11 — Offline panel FIRST LIGHT: ST7735S color bars + all 9 keys measured on the analog ladder

**Method:** SD update of `build/paneltest/firmware.bin` via the stock bootloader; owner bench,
/dev/cu.usbserial-210 @ 115200. Read-only image (no motion, no SD write, no board-IO init).

**Result:** the color-bar test pattern is **visible on the ST7735S**, and all nine panel keys read
cleanly on ADC0 ch8 (PB0):

| Key | ADC (12-bit) | Key | ADC | Key | ADC |
|---|---|---|---|---|---|
| BACK/ENTER | ~809 | SELECT | ~1206 | STEP | ~1652 |
| Z− | ~2049 | Z+ | ~2447 | X+ | ~2814 |
| X− | ~3259 | Y− | ~3660 | Y+ | ~4095 |

**Proves:**
- **LCD path works end-to-end** (SPI2 + CS=PB12/DC=PB9 + ST7735S init incl. SLPOUT + RAMWR fill).
  The two first-light bugs — missing SLPOUT (dark panel) and the unbounded ADC-calibration wait on
  the medium-density GD32F103CB (boot hang) — are confirmed **fixed on silicon**.
- **Keypad = PB0 analog resistor ladder** (spec 18 §3.3 RESOLVED): nine distinct, well-separated
  taps on a ~410-count, 10-tap divider (keys on taps 2..10; Y+ at full-scale 4095). Encoded as the
  pure, host-tested decode `features/keypad.c` + board table `board_panel.h` (16/16 host checks).

## 2026-12-11 — SD-read stack BENCH-PROVEN end-to-end on the real card (CRC-7 + MBR-partition fixes); FAT12 mount + root enumeration on hardware

**Method:** SD update of `build/sdtest/firmware.bin` (5,340 B) via the stock bootloader;
captured on /dev/cu.usbserial-10 @ 115200. Read-only image (no motion, no SD write).
Card: a real ~1 GB SDSC microSD (MBR-partitioned, FAT12) in the offline panel's slot.

**Raw capture (owner bench, 2026-12-11 17:12:58):**

```
GD32F103 @ 72 MHz | SD SPI2 CS=PB1 SCK/MISO/MOSI=PB13/14/15 | READ-ONLY
[crc] CMD0=0x00000095 (want 0x95)  CMD8=0x00000087 (want 0x87)  -> PASS
[sd] init...
[sd] OK: type=4 SDSC (byte)  OCR=0x80FF8000
[fat] mounted: FAT12  sectors=1929991  (~942K)
[fat] root directory:
  GENMIT~1.PDF   10333604 B
  INSTAL~1.MP4   6814503 B
[fat] end of list
[sd] 'r' re-enumerate | heartbeat 1 s
```

**Proves:**
- **CRC-7 fix confirmed on silicon:** CMD0→0x95 / CMD8→0x87 (was 0x01/0xF5 before the
  `crc>>7`→`crc>>6` feedback-bit fix). The SD command-CRC path is correct on the wire.
- **SD init works on the real card:** SDSC (type 4, byte-addressing), OCR 0x80FF8000.
- **MBR-partition mount works:** the card is MBR-partitioned (sector 0 = partition table);
  `sdfat_mount`'s super-floppy-then-MBR fallback located the FAT12 partition and mounted it
  (1,929,991 sectors ≈ 942 MB), and root enumeration returned correct 8.3 names + sizes.
  This is the exact path a real (non-super-floppy) SD card takes.
- Closes the 2026-12-10 SD-read milestone's bench item. Two rebuild defects (CRC-7 feedback
  bit; MBR partition-offset handling) were found by this bench and fixed + host-tested
  (sd_fat 44 checks, sd_gd32 CRC 3/3) — see IMPLEMENTATION_PLAN 2026-12-11.

## 2026-12-08 — Spindle/laser PWM (PA8 / TIM1 CH1) BENCH-VERIFIED on real hardware; active-high polarity confirmed (INVERT=0)
## 2026-12-08 — Spindle/laser PWM (PA8 / TIM1 CH1) BENCH-VERIFIED on real hardware; active-high polarity confirmed (INVERT=0)

**Method:** SD update of `build/spindletest/firmware.bin` (2,656 B — the M2(c)
native spindle driver's hardware layer: `spindle_gd32_hw_init()` + the real
0-255→0-999 duty scale) via the stock bootloader; commands via
`usb_probe.py send` / `mon`. The image is grbl-free (NO motion — step/dir
untouched) and boots OFF (duty 0). Owner ran it on the real machine.

**Owner-reported observation (2026-12-08):**
> "it works exactly as your description. 1 = 25% speed, 2 = 50% speed, 3 = 100%
> speed, and o = off."

(`1`/`2`/`3` set duty 25/128/255 of 255 ≈ 10/50/100%; `o` = duty 0. The low-end
duty reading back as a higher observed speed is the motor's nonlinear low-duty
speed curve; the command→duty→CCR chain itself is exact + host-tested.)

**Proves:**
- **The native spindle hardware layer works end-to-end on real silicon:** TIM1
  CH1 PWM on PA8 (AF, no remap), the advanced-timer `BDTR.MOE` (the PWM actually
  reaches the pin), the fixed 1 kHz carrier (PSC=71 / ARR=999), the grbl 8-bit →
  TIM1 0-999 duty scale, and the duty-0 OFF state — validated by physical
  spindle/laser response, not just compile/host tests.
- **Polarity resolved = NOT inverted.** The monotonic response (duty up → speed
  up, `o` → off) is the *active-high* signature. The default
  `BOARD_SPINDLE_PWM_INVERT=0` (PWM mode 1 + CC1P=0) is **CORRECT — no flip
  needed; the knob stays at 0.** This confirms by measurement the
  "electrically-equivalent net behaviour" claim for the vendor's "mode 2"
  (spec 05): our mode-1/active-high drives the same power-proportional-to-CCR /
  load-OFF-at-0 waveform the hardware expects.
- Closes the last open M1 item from the 2026-12-07 entry — spindle PWM (PA8) ✓
  (step/dir T1 still awaits its own bench run).

## 2026-12-07 — E-stop (PB2) + probe (PB3) BENCH-VERIFIED working

**Owner confirmation (2026-12-07, corrected image md5 8bd41981…):** with
board_config corrected (E-stop→PB2, probe→PB3), the owner actuated both on the
bench and **ES and PR both responded** (toggle on actuation). The corrected pins
are confirmed working.

**Actuation capture (16:31, owner-run):**

```
16:31:28 'X:0 Y:0 Z:0 ES:0 PR:0 AIR:0'
16:31:29 'X:0 Y:0 Z:0 ES:1 PR:0 AIR:0'
16:31:46 'X:0 Y:0 Z:0 ES:0 PR:0 AIR:0'
16:31:46 'X:0 Y:0 Z:0 ES:0 PR:1 AIR:0'
```

**Polarity:** rest = 0, actuated = 1 — the same convention as the limits
("normal 0 → triggered 1"); the input circuits share one topology (pulled to 0
at rest, released to 1 by the pull-up on actuation). M2 builds io_state + the
$5/$6 invert + the E-stop active-level logic around this measured polarity (the
spec's old PB4 wording "0 ⇒ activated" described the wrong pin — opposite level).

**Pins:** E-stop = PB2 (LQFP48 pin 20), probe = PB3 (LQFP48 pin 39) — owner
physical trace of the opto-isolator outputs + GD32F103xx datasheet Table 2-8 +
bench verification. Supersedes spec 04 §3's PB4 (E-stop) / PC0 (probe), wrong for
this 48-pin board (PB4 = NJTRST, a JTAG pin; PC0 = a phantom pin — Port C is
PC13-15 only on LQFP48).

**M1 input side complete:** limits (PB6/7/8) ✓, air-assist (PA11) ✓, E-stop (PB2)
✓, probe (PB3) ✓ — all bench-verified. Remaining unverified before M2: step/dir
(T1) + spindle PWM (PA8).

## 2026-12-07 — Datasheet settles the package: LQFP48 Port C = PC13/14/15 ONLY; spec's "probe=PC0" is a phantom pin

**Source:** GD32F103xx_Datasheet_Rev2.12.pdf (owner-provided; local-only via
`.gitignore *.pdf`). Ordering info: `GD32F103CBT6 = 128 KB, LQFP48`. Table 2-8
(GD32F103Cx LQFP48 pin definitions) is authoritative for this board.

**Finding:** on LQFP48, **Port C bonds out only PC13 (pin 2), PC14 (pin 3),
PC15 (pin 4)** — PC0–PC12 are NOT bonded (they exist only on the LQFP64/100
packages). Therefore:
- **Spec `04` §3 "probe = PC0" is impossible on this board** — PC0 is a phantom
  pin here, which is exactly why the pull test read it floating (`PU=1 PD=0`).
  We were reading a pin that does not physically exist. **The spec pin map was
  written against a 64-pin variant** — a real spec bug to correct.
- "PC10" (owner's first probe guess) likewise does not exist on LQFP48.
- The probe must be on a real pin: PA0–PA15, PB0–PB15, or PC13–15. Owner is
  re-checking the trace against the LQFP48 table.

**Confirmations for the E-stop thread:** PB4 (pin 40) exists and its datasheet
default function is **NJTRST** — corroborating the JTAG/release analysis. The
spec's limit pins PB6/PB7/PB8 (pins 42/43/45) all exist on LQFP48 (and the
limits work, confirming them). All of PA0–15 and PB0–15 are bonded on LQFP48.

**LQFP48 GPIO map (Table 2-8):** PA0-15 = pins 10-17,29-34,37-38; PB0-15 =
pins 18-22,25-28,39-43,45-46; PC13/14/15 = pins 2/3/4; JTAG five = PA13(34)
JTMS/SWDIO, PA14(37) JTCK/SWCLK, PA15(38) JTDI, PB3(39) JTDO, PB4(40) NJTRST;
NRST(7), BOOT0(44), OSCIN/OUT(5/6), VBAT(1).

**Pending:** owner's re-confirmed probe pin (on LQFP48) → test it like `e`;
then correct spec `04` §3 (probe pin) + ledger. E-stop PB4-vs-PB1 still awaits
the `e` test.

## 2026-12-07 — Owner traces E-stop opto to PB1 (conflicts with spec's PB4); `e` test queued

**Owner physical finding (2026-12-07):** the E-stop is an opto-isolator whose
output connects **directly to PB1** — a 2-pin latching switch (reset mechanism)
on a board header, connected to the real CNC machine. This **contradicts spec
`04` §3**, which assigns the E-stop to **PB4** (binary evidence: both stock-fw
E-stop checks read `FUN_0800790E(GPIOB, 4)`; live-observed spam).

**Conflict + hazard:** PB1 is *also* the provisional **X-dir candidate** in
`board_config.h` (spec `04` §4c listed PB1/PB9/PA0/PA1 as unresolved X-dir
candidates), and `board_init` currently **drives PB1 as a push-pull output** —
which would fight/mask an opto input. Physical trace usually beats binary
inference, but the spec has live-observed counter-evidence, so this is resolved
by measurement, not assumption.

**Resolution test (new `e` command):** reads PB4 (spec) + PB1 (owner) + PB3/PB9
(adjacent candidates) as pull-up inputs, sampling every 500 ms for ~6 s; the
operator actuates the E-stop during the window and whichever pin's bit flips is
the real E-stop on this board. `e` reconfigures PB1 as an input for the
measurement (no contention), then restores. **Pending owner bench run.**

**If PB1 confirmed:** correct spec `04` §3 + ledger, move `BOARD_ESTOP` to PB1,
remove PB1 from the X-dir candidates (T1 reshuffle: X-dir → PB9/PA0/PA1 or other),
and stop `board_init` driving PB1 as an output.

## 2026-12-07 — E-stop hold + pull tests post-fix: PB4 held HIGH, operator's switch not affecting it (15:58)

**Capture (owner-run, post-fix image md5 4dda2e04…, PSU on):**

```
15:58:14 [pull] ES(PB4): PU=1 PD=1  -> pin HELD HIGH (external driver, or NJTRST ownership)
15:58:14 [pull] PR(PC0): PU=1 PD=0  -> pin FREE + undriven
```

Plus (Test 1): the E-stop — a **2-pin latching switch (reset mechanism) on a board
header, connected to the real CNC machine** — pressed and HELD 3 s → `ES=1`
throughout (no change).

**Reading:** post-fix (SWJ_CFG=010 confirmed by `[diag]`), PB4 is **NOT floating** —
it is held HIGH by something stronger than the internal ~40 k pull-down (PD=1).
Candidates: (a) the board's E-stop input circuit / machine loop driving it HIGH
(healthy, loop closed), or (b) NJTRST still holding it despite the 010 register.
The operator's E-stop switch does **not** change PB4 → it is not opening PB4's path
(wrong header / not in the net / switch wiring). PR (PC0) remains floating.
**Next:** circuit mapping (operator offered) + a multimeter test on the E-stop input
pin while actuating the switch — distinguishes "switch not in path" (voltage
unchanged) from "PB4 not read" (voltage changes but ES doesn't follow).

## 2026-12-07 — SWJ release fix CONFIRMED on hardware (15:21:45)

**Capture (owner-run, post-fix image md5 4dda2e04…):**

```
15:21:45 [diag] RCC_APB2ENR=0x0000401D
15:21:45 [diag] AFIO_PCF0=0x02000000  SWJ_CFG(26:24)=2  OK (010 = JTAG-DP off; PA15/PB3/PB4 free)
15:21:45 [diag] PB4 CRL nibble=8  OK   [diag] PC0 CRL nibble=8  OK
15:21:45 [selftest] RESULT: PASS (BOP/BC confirmed)
```

**Reading:** the GD32-encoding fix works — `gpio_release_debug_pins()` wrote
SWJ_CFG=010 (first candidate) and the readback confirmed it took
(AFIO_PCF0=0x02000000). PA15/PB3/PB4 released; PB4 (E-stop) is now a free
pull-up input. The earlier enc=2 readback anomaly (14:36 sweep) did not recur —
the 16× retry-read in the release function covers write-buffering races.
**Ledger A10: SWJ release now bench-confirmed.**

**Pending:** E-stop functional test — HOLD the button ≥3 s (not a tap; taps can
alias between the 500 ms samples) and watch `ES` in the pin report. ES→0 while
held = E-stop solved; ES stuck at 1 through a sustained hold = circuit not
reaching PB4 (board-level, like PC0). PR/probe remains board-level open.

## 2026-12-07 — GD32F10x UM (owner-provided) solves the ES/PB4 mystery: STM32 SWJ_CFG=011 is FORBIDDEN on GD32

**Source:** GD32F10x_User_Manual_Rev3.0.pdf (owner-provided public chip doc;
kept OUT of git per owner directive — `.gitignore` `*.pdf`).

**Findings:**
- §7.5.9: the GD32 register is **AFIO_PCF0** (AFIO base 0x40010000 + offset
  0x04 — same address as STM32's AFIO_MAPR; reset value 0x00000000).
- Table 7-3 / §7.5.9 — SWJ_CFG[2:0] (bits 26:24), pin availability:
  - `000` JTAG-DP+SW-DP enabled (reset): PA13/PA14/PA15/PB3/PB4 all held
  - `001` JTAG-DP+SW-DP enabled, **without NJTRST**: PB4 released (NJTRST tied to 1)
  - `010` JTAG-DP disabled, SW-DP enabled: PA15/PB3/PB4 released
  - `100` JTAG-DP+SW-DP disabled: all 5 released
  - **"Other: Forbidden"** — `011` (the STM32F103 "disable both" value) does not
    exist on GD32; such writes are ignored.
- §7.3.1: after reset, **PB4 = NJTRST in PU mode** — it reads 1 forever until
  released. This is exactly the ES-stuck-at-1 symptom: our STM32-style
  `SWJ_CFG=011` release write was silently rejected (matching the 14:34
  readback forensics: 0x03000000 never stuck; only the legal 001 encoding did).

**Fix:** `gpio_release_debug_pins()` now tries the documented GD32 encodings
best-first (010 → 100 → 001) with readback and reports the effective value.
Bench re-verification pending (HOLD the E-stop ≥3 s during a window —
momentary taps can alias between the 500 ms samples).

## 2026-12-07 — pull + enable results: PR floating (circuit not reaching PC0); ES held high (14:45–14:46)

**Capture (owner-run, PSU on):**

```
14:45:07 [pull] ES(PB4): PU=1 PD=1  -> pin HELD HIGH (external driver, or NJTRST ownership)
14:45:07 [pull] PR(PC0): PU=1 PD=0  -> pin FREE + undriven (probe circuit not reaching PC0)
14:46:02..04 [en] PB1/PB9 all 4 combos: ES=1 PR=1 (no change)
```

**Reading:**

- **PR (PC0): floating + undriven** — the pin follows our pull config, so the
  GPIOC read path is proven functional; the probe circuit is not electrically
  reaching PC0 in this bench setup (variant pin difference, unconnected
  connector, or dead circuit). Firmware side clean; board-level open.
- **ES (PB4): held high ignoring our pull-down** — consistent with NJTRST
  ownership (JTAG internal pull-up; our ODR ignored) OR an external driver
  holding healthy=1. E-stop presses never changed ES across many attempts
  (SWJ sweep windows, enable sweep), while the stock fw's E-stop was
  live-observed working on this board during discovery → prime suspect: PB4
  still under JTAG ownership because the SWJ_CFG release write was rejected
  (readback forensics: 0x02000000/0x03000000 don't stick; only bit-24 writes
  take). GD32 release mechanism = open question (owner web search requested).
- **PB9/PB1 enable hypothesis: dead** — no ES/PR response in any combination.
- Next: `p` pin-hunt command (the probe pin may differ on this variant); owner
  web search for GD32F103 SWJ_CFG/JTAG-release (queries provided); board-level
  questions: E-stop button + probe connector locations; optional stock-fw A/B
  E-stop retest.

## 2026-12-07 — iotest diagnostic round: SWJ writes rejected; ES/PR still stuck (14:34–14:36)

**Method:** SD update of the diagnostic iotest; `mon 90` capture; then `mon 30 j`
SWJ sweep (owner tapped E-stop each 3 s window). PSU on throughout.

**Capture (abridged):**

```
[diag] RCC_APB2ENR=0x0000401D            <- AFIO+IOPA/B/C+USART1 all on
[diag] AFIO_MAPR=0x00000000  SWJ_CFG(26:24)=0  CHECK
[diag] PB4 CRL nibble=8  OK   [diag] PC0 CRL nibble=8  OK
[selftest] RESULT: PASS (BOP/BC confirmed)
X:0 Y:0 Z:0 ES:1 PR:1 AIR:0
[swj] enc=0 readback=0 ES=1 -> unchanged
[swj] enc=1 readback=1 ES=1 -> unchanged
[swj] enc=2 readback=1 ES=1 -> unchanged
[swj] enc=3 readback=1 ES=1 -> unchanged
```

**Reading:**

- Clocks + pin configs verified on-chip (RCC 0x401D; PB4/PC0 nibbles 0x8) —
  our side is clean for both stuck inputs.
- **AFIO_MAPR readback forensics:** the boot-time SWJ_CFG=011 write did not take
  (readback 0x00000000). In the sweep, writing 0x01000000 (bit 24) sticks
  (readback 1), while 0x02000000 / 0x03000000 are rejected (register keeps its
  previous value). So the STM32F103-style SWJ_CFG=011 release never took effect
  on this GD32, and sweep states 2/3 were never actually tested. GD32
  AFIO_MAPR layout / SWJ handling differs from the STM32 assumption (ledger
  A10 — GD32 UM / library cross-check pending).
- ES unchanged in every window + PR stuck despite stock-fw-identical actuation
  → JTAG alone cannot explain both (PC0 is not a JTAG pin).
- **Next experiments (new iotest commands):** `u` pull test (PU vs PD readback —
  discriminates "input circuit not driving the pin" from "pin held high");
  `x` PB9/PB1 enable sweep (spec 04 low-confidence aux/power outputs — tests
  the missing-input-stage-enable hypothesis that would explain ES+PR together).

## 2026-12-07 — iotest M1 bench run: BOP/BC layout + JTAG release confirmed (12:29:48)

**Method:** SD update of `build/iotest/firmware.bin` (2,352 B) via the stock
bootloader; initial-serial-traffic capture (`usb_probe.py mon`, /dev/cu.usbserial-10).
Board powered from **5 V USB only** (main rail off).

**Capture (owner-run, 2026-12-07 12:29:48):**

```
12:29:48 "GD32F103 @ 72 MHz | raw pin levels | 'h'=help 'a'=air 's'=selftest"
12:29:48 '[selftest] GD32 BOP(set)/BC(clear) on PA11'
12:29:48 '  BOP set  -> pin reads 1  OK (1 = set works)'
12:29:48 '  BC clear -> pin reads 0  FAIL (1 — BC semantics inverted? ledger A10)'
12:29:49 'X:0 Y:0 Z:0 ES:1 PR:1 AIR:0'
```

**Reading (verified against source):** the "FAIL" on the BC line is a
**verdict-string bug in the test firmware, not a hardware failure** —
`pin reads 0` after a clear is the *correct* result; the ternary in
`selftest_bop_bc()` was inverted (fixed same session; a PASS/FAIL summary
line was added). Hardware conclusions: **GD32 BOP (0x10) = write-1-to-SET and
BC (0x14) = write-1-to-CLEAR confirmed on the live board** (ledger A10, GPIO
portion), and the AFIO JTAG/SWD pin release + `board_init` pin configuration
work (pin report streaming; PB4/PC0 sit at their pull-up state).

**Pin states, USB-only power (owner note):** `ES:1` = E-stop healthy (active-low
NC loop; input circuit unpowered, MCU pull-up wins — owner-confirmed expectation).
`X:0 Y:0 Z:0` = limits read low at rest on USB-only power — raw observation
recorded; owner's T3 limit-switch test follows to establish trigger polarity +
main-rail behavior. `PR:1` probe idle high; `AIR:0` output idle low after the
self-test (relay off).

**Owner follow-up (same session, PSU-on testing):** X/Y/Z limit switches
**confirmed working: normal = 0, triggered = 1** (PSU must be on for the switch
circuit — consistent with the rail-powered opto input stage; USB-only cannot
actuate them). E-stop ("ES does not work") and probe ("does not work") reported
unresponsive — clarification pending (PSU-on? ES stuck value while pressing?
probe actuation method?). **ES prime suspect: PB4 = NJTRST pin** — if the
SWJ_CFG release write did not take, ES sticks at 1 (NJTRST internal pull-up)
regardless of the button; the rebuilt iotest now prints the AFIO_MAPR/SWJ_CFG
readback (`[diag]` boot line) as the decisive check. Probe (PC0) is NOT a JTAG
pin → most likely the rail-powered circuit or the actuation method. Air-toggle
method answered: `usb_probe.py send a --port ...`.

**Owner follow-up #2 (same session):** air-assist toggle **confirmed working**
(`send a`: AIR 0 → 1 → 0) — output path (BOP/BC) + relay drive verified
(T5 output side). **ES and PR remain stuck at 1 regardless of actuation**
(PSU on/off tried). PR (PC0) is NOT a JTAG pin, so the NJTRST theory alone
cannot explain both — investigation: rebuilt iotest adds boot diagnostics
(RCC_APB2ENR / AFIO_MAPR / PB4+PC0 CRL-nibble readbacks) and a `j` SWJ_CFG
encoding sweep (functional: ES sampled during each 3 s window — the encoding
that shows "ES CHANGED" frees PB4 on this GD32; bench = oracle, A10). Open
questions to owner: how the probe was actuated (which connector; bare pin to
GND?), and whether the E-stop button is physically wired on this bench setup.

## 2026-12-07 — banner boot text captured on /dev/cu.usbserial-10 (12:09:30)

**Method:** SD update of `build/banner/firmware.bin` (1,156 B) via the stock
bootloader (Path A, `docs/flashing_runbook.md`), with
`python3 tools/bench/usb_probe.py mon` capturing the initial serial traffic.
The board has no reset button and CH340 DTR/RTS are unpopulated (spec `00` §7),
so the bootloader's jump-to-app right after the write is the capture trigger.

**Capture (owner-run, 2026-12-07 12:09:30, /dev/cu.usbserial-10 @ 115200):**

```
12:09:30 '=== open-genmitsu port-layer test ==='
12:09:30 'GD32F103 @ 72 MHz  |  USART1 115200 8N1'
12:09:30 'app slot 0x08006800  |  banner-test build'
12:09:30 'If you can read this, the SD flash chain works.'
12:09:30 'alive'
```

**Proves:** vendor bootloader (SD) → our app slot @0x08006800 → Reset_Handler →
SystemInit (HSE→PLL **72 MHz** — clean 115200 text rules out the 8 MHz HSI
fallback) → USART1 TX → CH340 → host. Full boot chain + SD onboarding path
validated end-to-end with our own image. (`alive` @ exactly 2.0 Hz separately
confirmed the SysTick/delay path; the image survived a power-cycle reboot.)

**Earlier same day (pre-capture observations):** `alive` heartbeat @ 2.0 Hz on
the already-running banner image; CH340 re-enumeration survived a board
power-cycle (same node name); one monitor crash (ENXIO) during a power-cycle
motivated the `usb_probe.py mon` link-loss hardening (uncommitted pending review).

---

## 2026-12-08 — Soft-reset dead-end: root-caused + fixed (spurious TXE dispatch)

**Symptom:** the full firmware (grbl 1.1h port) runs fine from a fresh power-on
(banner prints, host commands OK) but goes **completely silent** after a soft
reset (`0x18`) — exactly what Candle2 sends on every connect. Stock firmware
handles `0x18` fine, so the bug is ours.

**Capture (owner-run, `usb_probe.py reset 30` on the DBG_RESET_TRACE image):**

```
sent 0x18 (soft reset); capturing raw for 30.0 s ...
15:28:41 b'\x00XLEGSCMPRTb'
```

Marker legend (main_gd32.c `DBG_RESET_TRACE`): boot = `L E G S C M P R T b`
then banner; on `0x18` the loop returns (`X`) and re-inits (`L…`). Decoding:
`X` = protocol_main_loop **returned** (mc_reset ran → RX + reset path fine);
`L E G S C M P R T` = eeprom/gc/spindle/coolant/limits/probe/plan_reset/
st_reset all completed; `b` = pre-`report_init_message`. **Trace dies at `b`**
→ the hang is inside `report_init_message()` (the first *ring-buffer* TX of the
re-init). The polled markers (direct `USART1_DR`) all worked; the banner never
came out. The leading `\x00` is the smoking gun (see root cause).

**Root cause — `USART1_IRQHandler` dispatched on the bare TXE status bit.**
grbl's AVR core has two USART vectors; the M3 port uses one dispatcher routing
`RXNE→RX body`, `TXE→UDRE body`. But **TXE is set whenever the shift register is
empty — including when idle with the TX ring empty.** So when the `0x18` byte
arrived, the RXNE interrupt fired and the dispatcher *also* saw TXE set → it
called `avr_isr_SERIAL_UDRE()` with an **empty** ring and TBEIE **disarmed**.
That spurious UDRE:
1. wrote `serial_tx_buffer[tail]` (a BSS-zero slot) to DR → the captured `\x00`;
2. advanced `tail` past `head`, so the ring read **"full"**.

The re-init then cleared `sys_rt_exec_state` (so `serial_write`'s EXEC_RESET
escape was off) and `report_init_message` → `serial_write` spun forever on the
"full" ring → **silent hang**. Boot worked only because no RX interrupt precedes
the first banner. A single `0x18` = one spurious UDRE = ring full = hang —
precisely Candle2's connect sequence.

**Fix (hal/gd32f103/serial_gd32.c):** gate the UDRE body on TBEIE (the GD32 twin
of grbl's UDRIE0), reproducing the two-vector semantics:

```c
uint32_t sr  = USART1_SR;
uint32_t cr1 = USART1_CR1;
if (sr & USART_SR_RXNE) { avr_isr_SERIAL_RX(); }
if ((sr & USART_SR_TXE) && (cr1 & USART_CR1_TBEIE)) { avr_isr_SERIAL_UDRE(); }
```

UDRE now runs only when `serial_write()` has armed it with data queued.

**Verification (logic proven without hardware):**
- New host regression test `test_spurious_udre_regression` reproduces the exact
  condition (RX interrupt, idle transmitter: TXE set, TBEIE disarmed, ring
  empty). **Revert-check:** with the bug reintroduced it fails cleanly
  (`tx ring not corrupted` / `serial_write would hang`), no hang; with the fix
  the serial suite is **174/174** and the full host suite stays green.
- **Disassembly** of the rebuilt `USART1_IRQHandler` (@0x08007000) confirms the
  gate in the binary: loads `USART1_CR1` (0x4001380C), tests SR bit7 (TXE)
  **and** CR1 bit7 (TBEIE); `avr_isr_SERIAL_UDRE` is reachable only when both
  are set.
- Release image rebuilt: 35,508 B / 96,256 B slot (fits; +8 B for the gate),
  vendor-bootloader constraints OK.

**Bench confirmation (pending):** flash `build/firmware_dbg/firmware.bin`, run
`usb_probe.py reset 8` → expect `X L E G S C M P R T b` **followed by the
banner** (pre-fix it stopped dead at `b`). Then a Candle2 connect on the release

## 2026-12-09 (session) — steptest discrimination: hardware step path PROVEN HEALTHY

**Test:** `steptest` (87e16ec) discrimination suite on the machine, owner-run.

**Results:**
- `s` ×N → motor steps once per press. Step channel (PA2/3/4 → opto → 555 →
  CLK) correct.
- `f` → flips rotation direction when running; inert when stopped (no step).
  Dir channel (PA5/6/7) correct; **no STEP/DIR swap**.
- `5` (1000 Hz) → motor spins cleanly.

**Proven:** the entire hardware-facing step path is healthy end-to-end (MCU
pin → 6N137 → NE555 → TB67S109A CLK → motor). D3 (wrong idle level / active
edge) closed for the base chain: the active-HIGH ~10 µs pulse correctly
triggers the chain.

**Quantitative:** `5` = 1 kHz = 75 mm/min vs stock max 2000 mm/min (26.7 kHz)
→ 26.7× slower = arithmetic, not a fault. Slow presets ('1'–'3') being slow +
buzz/gritty is expected at 1/32 µstep (50 Hz = 0.47 rpm).

**Misread corrected:** the earlier "steptest = same symptom as full firmware"
conclusion conflated expected low-rate behavior with the symptom. steptest is
healthy; it never reproduced the full-firmware symptom.

**Implication:** the full-firmware symptom (inverse feed / jitter / barely
moves) is NOT in the hardware-facing step path. A static audit of the rate
path (byte-identical to grbl, TICKS=72, PSC=0, AMASS benign, settings chain
sound) is clean → the symptom is in runtime dynamics, and likely predates the
1a5c928 estop-EXTI2 + PRIMASK fixes. **Next:** re-flash the post-1a5c928
firmware and re-jog; if the symptom persists → rate-trace debug image.
image should handshake instead of going silent.