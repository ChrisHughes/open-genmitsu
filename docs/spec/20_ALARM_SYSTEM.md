# 20 — Alarm System: State Machine, Latch/Unlock, and the PB3 Probe/Alarm Line

> 2026-12-13 · Source: stock app image `genmitsu/firmware_dump.bin` (full 128 KB flash,
> base `0x08000000`) + Ghidra decompile (`analysis_output/decompiled_all.txt`) + objdump
> + literal-slot RAM resolution (method in §12).
> **Purpose:** definitive behavioral spec of the alarm system — how alarms are raised,
> what latches, what clears it, and how the dual-purpose **PB3** line (depth-probe
> signal OR'd with the stepper-driver alarm) is actually processed downstream.
> **Supersedes/corrects:** `15` §3–§4 and `16` §7 (the "PB3 = driver-alarm input"
> framing) and the polarity claim in `15` §3. Details in §0.

## 0. Corrections to earlier docs (read first)

1. **PB3 is implemented as the *probe pin*, not a driver-alarm input.** The firmware
   has no driver-alarm concept. PB3 is read with `$6` (probe-pin-invert) semantics,
   reported as `Pn:P` (grbl's probe letter), and sampled by exactly three sites (§9).
   The TB67S109A `nALM` wire-OR is a *hardware* fact (owner); electrically a driver
   fault is indistinguishable from probe contact, and the software disambiguates only
   by **time window**: inside an armed G38.x cycle a PB3 event means contact; outside
   it, the firmware simply does not look.
2. **Alarm codes 4 and 5 are probe-fault codes, not driver-alarm codes.** Code 4 =
   "trigger condition already present at probe-cycle start"; code 5 = "required probe
   trigger never arrived by end of move" (grbl's `ALARM_PROBE_FAIL` equivalent).
3. **PB3 is sampled during motion only while the probe-cycle armed flag
   (`0x20000028`) is set — which only the probe executor sets.** During normal
   G0/G1/G2/G3 routing PB3 is never read; there is no background polling of PB3
   (the TIM4 tick ISR watches PB2 e-stop and PB6/7/8 limits only). Spec-15 §3's
   "polled from the motion ISR … catching a driver stall during motion" therefore
## 1. TL;DR

- **State byte `0x2000058C` is the latch.** The alarm-code byte `0x2000002A` is a
  one-shot report token: the executor prints `ALARM:<n>` and clears it immediately.
- **Any nonzero alarm code → state = Alarm(1) → g-code locked out with `error:9`**
  (byte-identical behavior to upstream grbl's `STATUS_SYSTEM_GC_LOCK`). `$` commands
  remain reachable in Alarm.
- **The latch clears only via `$X`, a successful `$H`, or reset.** Nothing auto-clears
  it — not queue drain, not limit/e-stop release, not realtime `0x18`.
- **`FUN_0800C59E` is the "everything off" stop** (queue flush + spindle/air off +
  motor disable + alarm 3/6). It is wired to PB2 e-stop, limits, homing fail, abort,
  realtime `0x18`, `$C`, `$RST` — **never to PB3**.
- **PB3 has exactly three readers** (§9.3): probe-cycle entry gate (alarm 4),
  probe-cycle in-flight handler (armed-flag gated, position snapshot), and the status
  report (`Pn:P`). **A driver alarm outside the probe window is report-only**: motion
  is not stopped, the spindle is not stopped, no alarm is raised, and execution of
  successive g-code continues with silently diverging position tracking.
- **Mid-probe driver fault = phantom probe trigger.** Owner intent: useful — if metal
  contact is not made, the motor stalls out, the driver alarms, the same GPIO fires,
  and the firmware captures the stall point as the probe position. Accepted by design;
  not a hazard to mitigate.

## 2. RAM map — the alarm cluster

Resolved from literal-pool slots in the flash image (each `DAT_0800xxxx` in the
decompile is a pointer slot; values read from `firmware_dump.bin`):

| Addr | Meaning | Key writers / readers |
|---|---|---|
| `0x20000028` | **probe-cycle armed flag** | set: `FUN_0800C4D0` @ `0x0800C530` (the *only* setter); cleared: `FUN_0800D220` on PB3 event, `FUN_0800C4D0` epilogue; read: TIM2 ISR gate @ `0x080131B6`; zeroed by `main` (slot `0x0800C08C`) |
| `0x20000029` | **event-flag byte** (IRQ-masked OR via `FUN_080141B6`, masked-clear via `FUN_080145D4`) | bit map in §10.2 |
| `0x2000002A` | **alarm code** (one-shot) | set: `FUN_080145E4(code)` @ `0x080145E4` (under `cpsid`); cleared: executor @ `0x0800F4DA` (`FUN_080145EE`), and `main` init |
| `0x2000002B/2C` | detail-request flags (panel/wireless status channel) | realtime `0x90–0x97` / `0x99–0xA0` |
| `0x20000076` | **PB3 expected-active-level byte** (from `$6`) | `FUN_0800D1AC` @ `0x0800D1AC`; read by `FUN_0800D204` |
| `0x2000058C` | **machine state byte (the latch)** | full writer inventory §7.1 |
| `0x2000058D` | abort sub-flag | set by executor on stop-request flag `0x10`; breaks `FUN_0800C4D0` wait loop |
| `0x2000058E` | state sub-flags (bit `0x40` = PB3-event sub-flag) | executor flag-`0x40` handling |
| `0x200005A0` → `0x200005AC` | position counter → **probe-capture buffer** (12 B, 3-axis) | `FUN_0800D220` on PB3 event; `FUN_0800C4D0` epilogue on normal completion |
| `0x20001DC4` | runtime config struct; `+0x48` = flags byte (live `0xD8`) | bit map: bit0=$13, bit1=$32, bit2=$4, bit3=$21, bit4=$22, bit5=$20, bit6=$5, **bit7=$6** |
   overstates coverage: it holds for probe cycles only.
4. **Polarity, live config (`$6=1`): active = PB3 HIGH.** `FUN_0800D1AC` leaves the
   expected-level byte `*0x20000076 = 0` when the `$6` flag bit is set, and
   `FUN_0800D204` reports active when `(GPIOB->IDR & 8) != *0x20000076` → **PB3 HIGH
   = active** (§9.2). This matches the owner's hardware observation ("goes high" on
   driver alarm). Spec-15 §3's "idle HIGH; any fault pulls LOW" reasoning (open-drain
   active-low `nALM` + pull-up) assumed an un-inverted signal chain and is **not
   supported** by the live-config firmware behavior; the OR front-end must present
   active-HIGH at PB3 (inversion stage and/or active-high probe circuit). Hardware
   confirmation = bench item (§11.1). The internal pull-up is then a fail-safe default:
   a floating/disconnected line reads HIGH = active = probe cycles refused.
5. **Bit-number fixes** to `DIRTY_AGENT_QUESTIONS.md` Q19/Q22: in `FUN_0800C4D0`,
   `param_3` **bit 3** selects the probe expected-level invert (set for G38.4/G38.5
   "away" modes; passed to `FUN_0800D1AC`), **bit 4** is the "no-error variant"
   selector (set for G38.3/G38.5; chooses end-of-move snapshot vs alarm 5). Q19
   attributed both to bit 3. Q22's "`0x2000002A` = state" is wrong: `0x2000002A` is
   the one-shot alarm *code*; the state/latch byte is `0x2000058C` (§2–§3).