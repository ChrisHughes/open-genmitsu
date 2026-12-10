# 16 — Stepper Step-Path & TB67S109A Driver Interface (clean-room handoff)

> 2026-12-09 · Source: stock app image `genmitsu/firmware_dump.bin` (**full 128 KB flash,
> 0x08000000–0x08020000** — the earlier "97,280 B / 0x6800–0x1E400" note was wrong; that is
> `firmware.bin`) + Ghidra decompile (`analysis_output/decompiled_all.txt`) + objdump disasm.
> Answers the clean agent's five vendor-firmware questions about the TB67S109A step path.
> Every claim cites a function address, literal-pool slot, or RAM address.

## 0. Correction to an earlier working note (do not propagate)
A mid-analysis note claimed `0x40010C00` = GPIOC and therefore "E-stop = PC2, alarm = PC3".
**That is wrong and is retracted.** STM32F103 / GD32F103 GPIO base map:
`GPIOA = 0x40010800`, `GPIOB = 0x40010C00`, `GPIOC = 0x40011000`.
Confirmed two ways: (a) the literal-slot values themselves, (b) the clock-enable helper
`FUN_08007D62(n,1)` — `n=4` ↔ GPIOA (stepper init `FUN_0801350A`), `n=8` ↔ GPIOB (alarm init
`FUN_0800D1D8`). Therefore **spec-15's port labels were correct**: E-stop = **PB2**, driver
alarm = **PB3**, limits = **PB6/7/8**; probe = **PC0** (`DAT_08014534` = `0x40011000` = GPIOC,
read by `FUN_08014142`). No change to spec-15's pin table is needed for the ports.

## 1. Step/dir/enable pin map (confirms the clean agent)
`FUN_0801350A` (stepper GPIO init) configures three GPIOA descriptors via `FUN_080077E8`:
| Mask | Pins | Role | Site |
|---|---|---|---|
| `0x8000` | PA15 | **ENABLE** (shared, all drivers) | `0x08013520` |
| `0x001C` | PA2/PA3/PA4 | **Step X/Y/Z** (clock) | `0x08013538` |
| `0x00E0` | PA5/PA6/PA7 | **Dir X/Y/Z** | `0x08013550` |

This matches the clean agent's "step PA2/3/4 + dir PA5/6/7, pin map confirmed identical." ✓
(The earlier working note "PA6/7 = HC245 panel bus" was wrong — PA5/6/7 are dir outputs.)

## 2. Q1 — DMODE0/1/2 microstep resolution: **HARDWIRED, not MCU-driven**
A full sweep of GPIO *output* configuration in the app finds, on GPIOA, only PA15 (ENABLE),
PA2/3/4 (step), PA5/6/7 (dir); on GPIOB only PB1/PB9 (aux) plus the safety inputs and
USART3/SPI. **No GPIO is configured as a microstep-select output, and no "write-once, never
toggled" pin exists other than PA15.** ⇒ The TB67S109A's resolution pins (DMODE0/1/2) are tied
on the PCB to a fixed level; the MCU cannot change microstep resolution at runtime. The
resolution follows from §3 + §6 (steps/mm = 800 ⇒ 1/32).

## 3. Q2 — vendor default steps_per_mm ($100–102)
Live `$$` capture (`genmitsu/settings.txt`, also spec-08 §5):
**$100 = $101 = $102 = 800.000** steps/mm. (Upstream GENERIC default = 250; vendor deviation
×3.2.) `$110–112 = 2000` mm/min max rate, `$0 = 10` µs step pulse, `$3 = 2` (dir invert X+Y),
`$4 = 0` (step-enable invert = false).

## 4. Q3 — move_period (TIM2 ARR) from feed rate
**ISR side (definitive):** the TIM2 motion ISR `FUN_0801305C` is a **pure copy — no arithmetic**:
- `TIM2->ARR = block[+2] − 1`  (`ldrh [r0,#2]` → `subs #1` → `strh [0x40000000,#44]` @ `0x080130FA–0x08013102`)
- `TIM2->CCR1 = block[+0]`  (`ldrh [r0,#0]` → `strh [r1,#32]` @ `0x08013108–0x0801310C`)
- dir pin word = `block[+0x10] XOR *0x200000AA` (@ `0x0801314E–0x08013158`)

This confirms "ARR = move_period − 1"; move_period is precomputed upstream in the planner-fill.

**Fill side (structural):** the feed→period conversion lives in `FUN_08013634` (block-queue
fill, called from `FUN_0800F49A`/`FUN_0800A8D8`/`FUN_0800A9FA`). It is **single-precision
IEEE-754 float**, not integer grbl-style. Helper identities (decoded):
`FUN_08018D9A`=add, `FUN_08018EAE`=mul, `FUN_08018E3E`=sub, `FUN_08018E4A`=div,
`FUN_08019288`=float→int trunc, `FUN_0801924C`/`FUN_0801A984`=int/float convert.
Constants observed in the pipeline:
- `0x38AEC33E` ≈ **1/12000** (literal `DAT_08013BF8`/`DAT_08013FF4`) — µs↔minute scaling
- `0x42700000` = **60000.0** (literal `DAT_08014008`) — seconds/minute
- `0xF4240` = **1,000,000** (literal `DAT_08014004`) — Hz scaling
- `0x3F000000`=0.5, `0x3F800000`=1.0, `0x40000000`=2.0 (ramp/arc shaping)
- `DAT_0800CCB8` = `0x3C23D70A` ≈ **0.01** (per-unit scale, via `FUN_0800CAD2`)
There is a **7-level power-of-two prescaler ladder** selecting a right-shift:
thresholds `base/8000, /4000, /2000, /1000, /500, /250 (0xFA), /125 (0x7D)` against a
1e6-scaled rate (`FUN_08013634` tail). The period is stored **16.16 fixed-point (`<<8`)** and
saturated at `0xFFFF` (stored as −1). Block fields are copied `<<8`-scaled
(`block[i] = src[i]<<8` for i=0..2 and i=12, @ `0x080136B6–0x080136E6`).

**Reconstructed formula (best effort):** `move_period_µs ≈ 1e6 / (feed_mm_min/60 × steps_per_mm)`
— the standard grbl step-rate relation, implemented in float with the 1/12000 + 60000 constants
as the unit conversion. Top rate at $110=2000, $100=800: `2000/60 × 800 = 26,666 steps/s =
26.7 kHz` (matches the clean agent's F2000 math exactly). **Caveat:** the exact algebraic
combination of constants is not fully traced (the decompiler mangles the float register
flow across `FUN_08013634`'s two code chunks); the ISR copy, the constant set, the prescaler
ladder, and the 16.16 scaling are definitive, but treat the closed-form as reconstructed.
**Pulse width:** `$0 = 10` µs on the CCR1 side — far inside the TB67S109A min CLK pulse
width (300 ns / 250 ns), so pulse width is not a constraint.

## 5. Q4 — ENABLE + chopping-oscillator drive states
**ENABLE = PA15**, MCU-driven, **shared across all three drivers** (single pin). Toggled per
motion state via the BSRR helpers `FUN_08007942` (set) / `FUN_08007946` (reset), called from
`FUN_08012F68` / `FUN_08012FE4` on each TIM2 tick (`0x08013044/0x08013050`, `0x08012F76/82`).
Polarity comes from config byte `+0x48` bit 2. With `$4 = 0` (stepenable invert = false) and the
TB67S109A's active-low `nEN`, the firmware drives **PA15 LOW to enable** the drivers, HIGH to
release (idle / after the `$1` timeout).
**Chopping oscillator: internal / hardwired — no MCU pin.** The TB67S109AFTG performs fixed
off-time current chopping internally (auto-mixed decay); there is **no external oscillator or
chop-mode GPIO** anywhere in the firmware (the only "set-once" output is PA15). So chopping is
not MCU-controlled and is not a rebuild variable beyond choosing an equivalent driver.

## 6. Q5 — one CLK pulse = one **microstep (1/32)**, not one full step
`$100–102 = 800` steps/mm. The TB67S109A's maximum is 1/32 microstep, and DMODE is hardwired
(§2). With an **8 mm/rev leadscrew** (standard 3018): `200 full-steps/rev × 32 = 6400 µsteps/rev
÷ 8 mm/rev = 800 steps/mm` — an exact match. ⇒ **One rising-edge CLK pulse = one 1/32
microstep**; the drivers are factory-set to 1/32.
Cross-check: F2000 → `2000/60 × 800 = 26.7 kHz` pulse train = `26.7k/6400 rev/s × 8 mm =
33.3 mm/s = 2000 mm/min` ✓.
(Alternatives 4 mm/rev + 1/16 or 2 mm/rev + 1/8 also yield 800, but 8 mm/rev + 1/32 is the
standard 3018 configuration and the TB67S109A's native maximum. The robust conclusion either
way: **one pulse = one microstep, not one full step** — a full-step reading would require an
absurd 0.25 mm/rev lead.) Bench confirm: leadscrew pitch + DMODE tie level.

## 7. Driver-alarm (nALM) on PB3 — refined alarm codes
PB3 is the wire-OR `nALM` line (pull-up input, cfg `0x48`, `FUN_0800D1D8`; idle HIGH, any
fault pulls LOW). Polarity (`FUN_0800D1AC`): expected level = HIGH (8) by default; the invert
bit (config `+0x48` bit 7) flips expected to LOW. Detection (`FUN_0800D204`):
`(GPIOB->IDR & 8) != expected`. Polled from the TIM2 motion ISR (`FUN_0800D220` ← `FUN_0801305C`
@ `0x080131B6`). **Two alarm codes from `FUN_0800C4D0`** (refines spec-15 §3): if PB3 is
**already active at the check** → **alarm 4** (`FUN_080145E4(4)`); if PB3 **changes state during
the move** → **alarm 5** (`FUN_080145E4(5)`). This is the hardware fault path relevant to a
stall/"inverse-feed" symptom: a driver fault pulls PB3 LOW → alarm 4/5.

## 8. Relevance to the "inverse-feed" symptom
The clean agent has validated the rate math (grbl-1.1h parity; ~3% AMASS cycles_per_tick cap
error at F10, **not** an inversion), so inverse-feed is **not** timing arithmetic. The
vendor-firmware facts that bear on it:
- **Dir handling:** dir pins PA5/6/7, dir-invert XOR word `*0x200000AA`, and **`$3 = 2`
  (X+Y dir inverted by default)**. If the rebuild's dir-invert mask or pin assignment differs
  from the vendor's, X/Y would move inversely — a strong candidate for "inverse-feed".
- **CLK edge:** the TB67S109A is **rising-edge** clocked; one pulse = one microstep (§6). If the
  rebuild drives CLK with the wrong polarity/edge, the driver mis-steps.
- **Resolution:** if the rebuild assumes a different microstep fraction than the hardwired 1/32,
  the result is a **constant speed error** (steps/mm mismatch), not an inversion — consistent
  with the clean agent's note.

## 9. Open items (clean room / bench)
1. **Confirm DMODE hardwire** on the physical board (continuity: DMODE0/1/2 → VREF/GND); expect
   the 1/32 tie implied by §6.
2. **Confirm leadscrew pitch** (8 mm/rev expected) to lock the 800 steps/mm = 1/32 inference.
3. **Trace the exact float constant chain** in `FUN_08013634` if the rebuild needs bit-exact rate
   parity (the structure + constants + ISR copy here are sufficient for functional parity).
4. **Bench:** verify PA15 ENABLE polarity (LOW = enabled) and the PB3 `nALM` wire-OR behavior
   (jog into a physical stop / pull a driver fault, watch PB3 + alarm 4/5).
5. **Dir-invert parity:** confirm the rebuild's `$3` default and dir pin order match the vendor
   (PA5/6/7 = X/Y/Z dir, `$3 = 2` inverts X+Y).

## 10. Artifacts
- `genmitsu/firmware_dump.bin` (full 128 KB flash image, base `0x08000000`)
- `genmitsu/settings.txt` (live `$$` / `$I` / status capture)
- `genmitsu/analysis_output/decompiled_all.txt`, `callers.txt`, `xrefs_periph.txt` (Ghidra)
- Disasm: `arm-none-eabi-objdump -D -b binary -marm -Mforce-thumb --adjust-vma=0x08000000
  genmitsu/firmware_dump.bin`
---

# Clean-room review (open-genmitsu, 2026-12-09)

Cross-check of the handoff above against the current tree (`stepper_gd32.c`,
`cpu_map_gd32.h`, `board_config.h`, `board_defaults.c`) and the grbl 1.1h submodule.
Citations above are taken at face value; the items below need reconciliation before
the step path is treated as final. No firmware was changed for this review.

## Confirmed / consistent with our port
- **Pin map (§1):** PA15 enable, PA2/3/4 step (X/Y/Z), PA5/6/7 dir — matches
  `board_config.h` exactly. ✓
- **steps/mm (§3):** $100–102 = 800 — matches `board_defaults.c`. ✓
- **ENABLE polarity (§5):** $4=0 ⇒ drive PA15 LOW to enable. Our `st_wake_up()`
  drives `STEPPERS_DISABLE` (PA15) LOW when `BITFLAG_INVERT_ST_ENABLE` is clear
  ($4=0). Polarity matches. ✓
- **1 pulse = 1 microstep (§6):** our engine emits one step-pin pulse per step event;
  the TB67S109A CLK rising edge consumes one microstep. Model matches. ✓
- **ARR = move_period − 1 (§4):** our TIM2 ISR sets `TIM2_ARR = cycles_per_tick − 1`.
  Same relation. ✓

## D1 — §3/§8/§9.5 "`$3 = 2` inverts X+Y" contradicts grbl's bit convention
grbl's `$3` (`dir_invert_mask`) is consumed by `st_generate_step_dir_invert_masks()`
as a **per-axis bit mask**: bit 0 = X_AXIS, bit 1 = Y_AXIS, bit 2 = Z_AXIS
(`nuts_bolts.h`: X_AXIS 0 / Y_AXIS 1 / Z_AXIS 2). So **`$3 = 2` = bit 1 = Y only**,
not X+Y (X+Y would be `$3 = 3`). Two readings, opposite consequences:
  (a) the supplement mis-stated the value/convention (`$3=2` is Y-only), or
  (b) the vendor fw's `$3` does not follow grbl axis-bit semantics (`board_defaults.c`
      already suspects "the vendor fw's `$3` handling evidently deviates").
Why it matters for the "inverse-feed" hunt: our `board_defaults` ships **`$3 = 0`**
(X/Y not inverted) + Z-only via `BOARD_DIR_INVERT_AXIS_MASK` (A14). If stock really
inverted Y (reading a), our Y runs opposite to stock. **Action:** resolve what `$3=2`
inverts on the stock machine (dirty-agent re-read, or first-motion bench check of
X/Y/Z direction vs stock). Do not change `$3` until resolved.

## D2 — §6 microstep inference is under-determined, and (DMODE hardwired) cannot
explain a stock-vs-rebuild difference
800 steps/mm is consistent with **both** 1/32 µstep + 8 mm/rev (§6's pick) and
1/8 µstep + 2 mm/rev (2 mm TR8×2 is the common 3018 leadscrew). §2 establishes DMODE
is hardwired on the PCB — the **same** resolution for the stock fw and our rebuild —
and 800 is the vendor-calibrated value for this exact hardware, so our rebuild using
800 reproduces the stock machine's absolute speed regardless. A µstep/steps-per-mm
mismatch is therefore **not** a behavior suspect for "stock works, rebuild jitters";
it only affects our understanding/docs. **Action (owner, non-destructive):** confirm
leadscrew pitch (mm/rev) + DMODE0/1/2 tie levels (photo of the driver board; no
heatsink removal) to close the §6 inference for the record.

## D3 — the step pin's idle level / active edge is not recorded (§1/§4 are silent)
The supplement documents the pin map, ARR, dir XOR word, and enable, but not the
**electrical idle level or active edge of the step (CLK) line**. Our engine idles step
LOW and pulses HIGH (`BOARD_STEP_ACTIVE_HIGH = 1`; `st_reset`/`st_wake_up` drive the
step port to the invert-mask idle = 0). The chain is opto (6N137, inverting) + NE555
one-shot (edge-triggered) before the driver CLK. If stock idles step HIGH, or the 555
triggers on the opposite edge, an active-high pulse may not trigger (or may
double-trigger) the driver. **Action:** dirty-agent to decode the stock step-pin idle
level (GPIO ODR at rest / during motion), or owner to confirm the 555 trigger edge.
Prime jitter suspect alongside D1.

## D4 — §4 vendor step-pulse write site / closed form is "reconstructed"
§4 nails the ISR copy (ARR, CCR1, dir XOR) but flags the feed→period closed form as
reconstructed and does not record **where** the stock fw writes the step pin (GPIO
write in the ISR? a TIM2 channel? a hardware 555 trigger off the update event?). Our
TIM2 (rate) + TIM3 (width one-shot) + atomic-GPIO step write is faithful grbl parity
and produces the same $0-width pulse, but we cannot assert bit-exact pulse-shape
parity with stock. Low priority for functional parity; note for the record.

## Symptom analysis (the "inverse-feed" / ~30 Hz jitter)
The prior clean-room trace established the rate math is grbl-1.1h parity (not an
inversion). This review adds: the firmware's slowest step output under AMASS
saturation is on the order of hundreds of Hz — **well above the observed ~30 Hz** —
so the jitter is not a clean slow step train; it points to a secondary effect.
Ranked candidates:
  1. **Direction inversion (D1):** X/Y dir opposite to stock ⇒ the machine feeds the
     wrong way. Direction inversion alone yields smooth wrong-direction motion, so it
     likely co-exists with (2)/(3) rather than fully explaining a "barely moves" jitter.
  2. **Step-signal integrity (D3):** malformed / dropped / edge-wrong CLK through the
     opto+555 ⇒ driver mis-steps or the 555 free-runs.
  3. **Driver thermal/current oscillation:** TB67S109A output stage cuts out on
     TSD/ISD (LO/nALM → the PB3 wire-OR node, spec 15) then auto-recovers ⇒ the motor
     vibrates at the recovery cadence. Our fw does **not** monitor PB3 for alarms
     outside G38 probe cycles, so it would be blind to this. (Bench: does a driver
     heatsink get hot during the jitter? does PB3 go Low?)
**Owner clarification needed before more code:** what "feed rate is inverse" means
(direction vs speed vs no-scaling), and whether the jitter is the same symptom or
distinct.

## Recommended isolation (proposed, pending owner go-ahead)
A minimal grbl-free `steptest` bench image (the spindletest pattern): drive one axis
(then all three) with a serial-set step rate / direction / step count, no planner. It
isolates the step signal chain + driver from grbl motion logic and lets us (a) confirm
1-pulse = 1-microstep tracking at a known slow rate, (b) test direction cleanly,
(c) sweep pulse width, (d) see whether the driver stalls at a clean known rate.
Non-destructive (slow rates only). Built on the same `board_init_io` + TIM2/TIM3
## Owner symptom answers (2026-12-09) — closes the clarification request above
1. "Inverse feed" = **speed**: a higher F command makes the motor go *slower*
   (option B), not a direction issue.
2. The ~30 Hz jitter is a **separate** symptom: "barely any movement from
   stepper" — the motors barely move at all, at any setting.
3. The jitter rate is **inversely** related to F: F10 = fastest jitter,
   F2000 = slowest.

**Read:** an inverse jitter-vs-F relationship + "barely moves at any F" is not
producible by the grbl rate path (re-verified: the `inv_rate`→`cycles` math is
correct and non-inverting; the AMASS-saturated floor is still ≫ 30 Hz). The
suspects stay with the hardware-facing step path: D3 (signal chain / active
edge), D1 (direction), driver/enable. The recommended isolation image has
**landed**: `test/steptest_main.c` + `make steptest` (4,004 B) — grbl-free
direct TIM2 step-rate / TIM3 pulse-width train with serial axis/rate/dir/
enable control, reporting the actual ARR/PSC/Hz. Its bench result gates the
next fix (grbl path vs hardware).
bring-up the real engine uses.