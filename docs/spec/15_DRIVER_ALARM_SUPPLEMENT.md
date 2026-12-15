# 15 — Driver-Alarm Pin: Supplementary Findings (clean-room handoff)

> 2026-12-08 · Source: stock app image `genmitsu/firmware_dump.bin` (GD32F103C8T6,
> 0x08006800–0x0801E400) + Ghidra/objdump. Purpose: locate the MCU pin carrying the
> TB67S109AFTG wired-OR driver alarm (`nALM`/`LO`), and correct the e-stop pin in `04`.
> Every claim cites a function address, literal-pool slot, or RAM address.
>
> **⚠️ 2026-12-13 — §3–§4 (and the TL;DR bullets below) are SUPERSEDED by `20_ALARM_SYSTEM.md`
> (spec 20).** Spec 20 (full-flash + Ghidra) corrects the core framing here: **PB3 is the *probe*
> pin — the stock fw has NO driver-alarm concept and NO background PB3 polling** (PB3 is read only
> at probe-cycle sites + the `Pn:` status report, never during normal motion); **alarm 4/5 are
> probe-fault codes**, not driver-alarm codes; there is **no "stall ⇒ Check Limits" reaction** (a
> driver fault outside a probe window is simply not seen); and with `$6=1` **active = PB3 HIGH**
> (not the "idle HIGH / fault pulls LOW" assumed below). The E-stop = PB2 finding stands. Read
> spec 20 first; the sections below are kept for the record.

## TL;DR
- **E-stop is PB2, not PB4.** `04` §3 is wrong (mask `4` = GPIOB bit 2).
- **PB2 is NOT the driver alarm** — its EXTI2 ISR is a no-op stub; PB2 is the *polled* e-stop.
- **PB3 is the leading candidate** for the wired-OR alarm/interlock line: pull-up input,
  polled from the TIM2 motion ISR, sets alarm trigger-flag bit 6, read on the alarm-code-5 path.
- **No dedicated "driver alarm" code exists.** A stall surfaces via the **limit** path
  (alarm code 1) — corroborates the "stall ⇒ Check Limits" hypothesis.
- **Hardware confirmation (schematic/continuity) is still required** before committing PB3.

## 1. E-stop pin correction — PB2 (not PB4)
All three e-stop checks call `FUN_0800790E(GPIOB, 4)`. `FUN_0800790E(port,mask)` returns
`(port->IDR & mask) ? 1 : 0`. Mask `4` = **bit 2 = PB2**; PB4 would be mask `0x10`.

| Site | Function | Call site | Port literal |
|---|---|---|---|
| TIM4 tick ISR | `FUN_0800AFE8` | `0x0800B246` (`movs r1,#4`) | `0x0800B55C`=0x40010C00 |
| UI "Check Estop" screen | `FUN_0800D9CC` | `0x0800DC52` (`movs r1,#4`) | `0x0800E020`=0x40010C00 |
| safety/limit monitor | `FUN_0800FB9C` | `0x0800FC50` (`movs r1,#4`) | `0x0800FF30`=0x40010C00 |

Active-low: result 0 (pin LOW) ⇒ e-stop handling ⇒ `[MSG:Estop is activated!]` (code 0xC).
Matches the live "loop open ⇒ spam" observation. **Action:** fix `04` §3 "PB4 E-stop" → **PB2**.

## 2. PB2 EXTI2 handler is a no-op (rules PB2 out as the alarm)
`FUN_0800B9B8` arms **EXTI line 2 ← GPIOB**: `FUN_08007A14(1,2)` (port-idx 1=GPIOB, line 2),
GPIO descriptor `{mask 0x0004, cfg 0x28}`. Handler `0x0800BA10`:
```
bl  FUN_0800790E   ; r0 = (GPIOB->IDR & 4)   [reads PB2]
movs r0, #4        ; <-- overwrites the read (result discarded)
bl  FUN_0800713E   ; clear EXTI->PR line 2
pop {r4,pc}
```
The PB2 sample is thrown away; the ISR only clears the pending bit. PB2 is the e-stop, detected
by **polling** (TIM4/UI), not by this EXTI. ⇒ **PB2 is not the driver-alarm input.**

## 3. PB3 — leading candidate for the wired-OR driver alarm
- **Config = pull-up input.** `FUN_0800D1D8` descriptor `0x48030008` → GPIOB pin mask `0x0008`
  (PB3), config byte `0x48` = input pull-up. A pull-up is exactly what a wire-OR'd open-drain
  `nALM` line needs (idle HIGH; any fault pulls LOW). Contrast PB2 = `0x28` (pull-down), which
  fits the e-stop, not an alarm.
- **Read path.** `FUN_0800D204` = `(GPIOB->IDR & 8) != *0x20000076`.
- **Polled from the motion ISR.** TIM2 ISR `FUN_0801305C` @ `0x080131B6` → `FUN_0800D220` →
  `FUN_0800D204`. Catching a driver stall/fault during motion is where an alarm line belongs.
- **Raises an alarm-subsystem flag.** On a PB3 change, `FUN_0800D220` does `*0x20000028=0`,
  copies 12 B `0x200005A0→0x200005AC`, and **sets bit 6 (`0x40`) of flag byte `0x20000029`**.
- **On the alarm-code-4/5 path.** `FUN_0800C4D0` reads PB3 (`FUN_0800D204`): if PB3 is
  **already active at the check** it raises **alarm 4** (`FUN_080145E4(4)`); if PB3 **changes
  state during the move** it raises **alarm 5** (`FUN_080145E4(5)`). `FUN_08011B7E` reads PB3
  together with the limit mask. (Refined 2026-12-09; see `16` §7.)

Caveat: `04` earlier labeled PB3 "door? unused?". Firmware evidence makes PB3 a monitored
safety/alarm input, but the TB67S109AFTG `nALM` tie is **not yet proven** — see §9.

## 4. No dedicated driver-alarm code exists
MSG printer `FUN_08011350` emits grbl-style codes 1–10, 0xB, 0xC only; no "driver alarm" string.
Every alarm-code setter traces to limit/homing logic: **1** ← `FUN_0800A9B0` (hard limit);
**6/7/8/9** ← homing/debounce `FUN_0800A9FA`; **2** ← `FUN_0800AC88`; **3/4/5/6** ← homing/move
routines incl. `FUN_0800C59E` (realtime e-stop). ⇒ A stall is **not** reported via a dedicated
pin+code; it surfaces as a **limit** event. Corroborates "stall ⇒ Check Limits."

## 5. Limit subsystem (contrast)
Limits **X/Y/Z = PB6/PB7/PB8** (mask `0x1C0`), raw IDR via `FUN_08007920` in `FUN_0800A96E`;
conditional XOR invert; remap table @`0x0801AA0E`={0x40,0x80,0x100}→bits 0/1/2; returns a 3-bit
mask. Hard-limit handler `FUN_0800A9B0`: clears EXTI PR lines 6/7/8 (`0x40/0x80/0x100`), then
`FUN_0800C59E()` (stop) + `FUN_080145E4(1)` (alarm 1). Limits own EXTI lines 6/7/8.

## 6. Alarm-subsystem RAM (corrected)
| Item | Address | Writer/reader |
|---|---|---|
| Alarm code | **0x2000002A** | `FUN_080145E4` sets (literal `DAT_0801463C`), `FUN_080145EE` clears — under `cpsid` |
| Trigger/flag byte | **0x20000029** | `FUN_080145D4` masks bits (literal `DAT_08014638`); **PB3 sets bit 6** |
| (earlier mis-note) | 0x200000F4/F8/FC | were literal-pool slots, not the real vars |

## 7. GPIO input-read map
Readers: `FUN_0800790E(port,mask)`=bool `(IDR&mask)`; `FUN_08007920(port)`=raw 16-bit IDR;
`FUN_08007928(port,mask)`=ODR bool.

| Pin | Function | Reader / site |
|---|---|---|
| PB2 | **E-stop** (active-low) | `FUN_0800790E(GPIOB,4)` ×3 (§1); EXTI2 no-op (§2) |
| PB3 | **driver-alarm candidate** / interlock | `FUN_0800D204` ← TIM2 ISR, `FUN_0800C4D0`, `FUN_08011B7E` (§3) |
| PB6/7/8 | limits X/Y/Z | `FUN_08007920` in `FUN_0800A96E` (§5) |
| PC0 | probe | `FUN_08014142` (GPIOC bit 0) |
| PA0/PA1 | MPG quadrature | EXTI1 handler `FUN_0800B91C` |
| PB0 | input floating, timer-related | `FUN_0800AD48` (cfg 0); not a safety input |

## 8. GPIOB input elimination
| Pin | Config | Verdict |
|---|---|---|
| PB0 | input, no pull (cfg 0) | ruled out for wire-OR (no pull-up); timer use |
| PB2 | pull-down (cfg 0x28) | **e-stop** (§1/§2); pull-down wrong for wire-OR alarm |
| PB3 | **pull-up (cfg 0x48)** | **leading driver-alarm candidate** (§3) |
| PB6/7/8 | pull-up | limits X/Y/Z |
| PB1/PB9 | output PP | aux outputs, not inputs |
| PB10/11 · PB12–15 | AF/PP | USART3 · SPI2/SD |

## 9. Open items (clean room / bench)
1. **Prove PB3 ↔ TB67S109AFTG `nALM`:** schematic photo or continuity from driver `nALM`/`LO`
   to PB3. (Owner owes wiring photo.)
2. **Trigger-flag bit 6 (`0x40` @ 0x20000029):** find the consumer that decodes it → confirm it
   maps to an alarm/limit condition vs. a cover interlock.
3. **Disambiguate PB3:** driver-alarm vs. door/cover interlock vs. both (wire-OR could combine).
4. **Re-verify descriptor decode** (`0x48`=pull-up / `0x28`=pull-down) against `FUN_080077E8` if
   the PB2/PB3 pull directions matter to the rebuild.
5. Bench: jog an axis into a physical stop; observe whether PB3 (not just PB6/7/8) changes state.

## 10. Artifacts
- `genmitsu/firmware_dump.bin` (97,280 B app image, 0x08006800–0x0801E400)
- `genmitsu/analysis_output/decompiled_all.txt`, `callers.txt` (Ghidra)
- Full disasm: `arm-none-eabi-objdump -D -b binary -marm -Mforce-thumb --adjust-vma=0x08000000
  genmitsu/firmware_dump.bin > /tmp/full_disasm.txt`

---

# Clean-room review (open-genmitsu, 2026-12-08)

Review of the supplement above against the bench-verified facts in this repo. Citations in
the supplement are taken at face value; three items below need reconciliation before the
pin map is treated as final.

## Accepted as new / confirmed
- **PB2 EXTI2 handler is a no-op** (§2) — consistent with our design: E-stop is *polled*
  (TIM4 tick); EXTI2 is armed but unused for detection. No change needed.
- **No dedicated driver-alarm code in firmware** (§4) — stalls/faults surface via the limit
  path (alarm 1). Corroborates that any driver-alarm handling is either hardware-side or
  folded into an existing input.
- **Alarm RAM map** (§6): flag byte `0x20000029` (PB3 sets bit 6), alarm code `0x2000002A`
  (set `FUN_080145E4` / clear `FUN_080145EE`, under `cpsid`). Recorded for the rebuild.
- **E-stop = PB2, active-low, polled** (§1) — matches our bench-verified map; the three call
  sites add citation depth. Our `04` §3 already carries the PB4→PB2 correction (PB4 = NJTRST
  misread), so the supplement's "fix 04" action item is already done here.

## Collision 1 — §7 "PC0 = probe" regresses a disproven claim
`04` §3 (corrected 2026-12-07, **bench-verified**): the probe pin is **PB3**; the original
PC0 claim was a **phantom pin** on LQFP48 (Port C = PC13-15 only) that read floating. The
supplement's "PC0 / `FUN_08014142` (GPIOC bit 0)" probe attribution contradicts this.
**Action:** re-verify the port-base decode — GPIOB base `0x40010C00` vs GPIOC `0x40011800`,
IDR offset `0x08`; a mask-8 read of `0x40010C08` is **PB3**, not PC0.

## Collision 2 — §3 "PB3 = leading driver-alarm candidate" vs bench-verified PB3 = probe
PB3 is the **probe** input: owner physical trace + datasheet Table 2-8 + bench-verified
(`04` §3). The supplement's own PB3 evidence does not exclude — and in fact matches — the
probe function:
- *Polled from the TIM2 motion ISR* → grbl's `probe_state_monitor()` is called **per
  stepper-ISR tick** (`probe.c`: "called by the stepper ISR per ISR tick").
- *12-byte copy on pin change* (`0x200005A0→0x200005AC`) → grbl's probe capture is exactly
  a 12-byte position snapshot: `memcpy(sys_probe_position, sys_position, sizeof(...))` with
  `int32_t sys_position[N_AXIS]` (3×4 B, `system.h:154`). Alarms do not snapshot position.
- *Pull-up input, idle high, Low on event* → probe switch-to-GND; **also** exactly what the
  TB67S109A `LO` open-drain output needs (datasheet §6.6: external pull-up, Low on TSD/ISD).
- *Read on an alarm-code-5 path* → in grbl's code space, alarm 5 =
  `EXEC_ALARM_PROBE_FAIL_CONTACT` (`system.h:45`) — a **probe** alarm. (The vendor MSG
  printer has its own code space incl. 0xB/0xC, so this is a hint, not proof.)

**Reconciliation hypothesis (most likely):** PB3 is a **wired-OR node** — depth-probe switch
+ TB67S109A `LO` (one per axis, open-drain) + possibly a cover interlock, sharing a single
pull-up. A driver fault during motion then pulls PB3 Low and is *seen by the firmware as a
probe/limit-class event* — which also explains §4 (no dedicated alarm code) and the
"stall ⇒ Check Limits" behavior. The supplement's §9.3 raises exactly this ("wire-OR could
combine"). Firmware pin-behavior evidence alone cannot distinguish "probe only" from
"probe ∪ LO"; only hardware tracing can.

## Decisive test (owner, hardware — non-destructive)
Continuity from **TB67S109A pin 38 (LO)** (pin 44 on the AFNG package): where does each
driver's LO go?
- **PB3** → wired-OR confirmed. Firmware impact: none for the pin map (our PB3 probe input
  already reads the node); a "PB3 Low outside a probe cycle ⇒ driver-fault alarm" policy is
  a small, optional M3 feature.
- **PA15 enable rail / motor-power cut** → hardware interlock; firmware does not monitor
  it; document only (complements the E-stop interlock).
- **E-stop aggregate** → folds into the existing PB2 path; document.
- **LED only** → no firmware involvement.
- **A separate MCU pin** → LQFP48 is nearly full (PA9/10 USART1, PA13/14 SWD, PA12 USB);
  needs a dedicated discussion.

Also confirm: the depth-probe connector lands on PB3 (expected, per the 2026-12-07 trace).

## Status
Pin map stays as-is (PB3 = probe) until the LO trace lands. M2(b) is unaffected either way —
the stepper engine does not touch the alarm path. If wired-OR is confirmed, the fault-policy
feature is scoped into M3 (alarm reporting), not M2.

## Owner ruling (2026-12-08) — dual-purpose PB3 working assumption
Owner: **PB3 is a dual-purpose pin** — during a depth-probe command (G38.x) its signal is the
probe trigger; outside probe mode the same signal indicates driver-alarm status. The two uses
are mode-gated (mutually exclusive by firmware mode). grbl source check: the probe monitor is
gated by `PROBE_ACTIVE` (`stepper.c:406` — `probe_state_monitor()` runs in the step ISR **only**
during an active probe cycle), and `motion_control.c:273` pre-checks the probe pin before a G38
cycle (probe-already-triggered ⇒ alarm). **Nuance:** G38.x *is* motion (steppers move during a
probe cycle), so exclusivity comes from firmware mode-gating, not an idle stepper. **Consequence
for the rebuild:** vanilla grbl ignores PB3 outside probe cycles, so the "alarm outside probing"
behavior needs **our own board-gated PB3 poll** (small M3 feature, `board_config` knob). Status:
working assumption accepted; the LO-continuity trace remains pending as confirmation. Bring-up
test plan updated in `IMPLEMENTATION_PLAN.md`.