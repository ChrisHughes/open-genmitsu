# Bring-up / parity test ledger (real machine)

**Purpose.** Tests that need the *physical machine* and/or the owner (real motion,
E-stop, limit switches, pendant). Everything host-checkable already passes in
`make test`; this ledger is the on-hardware bring-up + stock-firmware parity record.
Run on loop-back. Living document — check items off, note divergences.

**Motion-safety hard rule:** every MOTION item needs the explicit owner go-ahead
(AGENTS.md rule 3). E-stop within reach; limits/E-stop walk-through before fast
moves. Read-only items (`?`, `$$`, serial trace) are always safe.

**Status legend:** `[ ]` pending · `[x]` pass · `[~]` partial · `[!]` issue /
divergence to resolve.

**Firmware under test:** `build/firmware/firmware.bin` (SD-flash via the stock
bootloader chain). Built 2026-12-12, **49,364 B / 96,256 B (51.3%) FIT**,
bootloader constraints OK. `make test` = 553 checks / 0 fails.

---

## 0. Pre-flight (no motion — always safe)

- [x] SD-flash `build/firmware/firmware.bin`; stock bootloader updates + jumps to app.
      *(Owner flashed the 2026-12-12 build — confirmed on the bench.)*
- [ ] Boot: banner lines + `alive` heartbeat on /dev/cu.usbserial-10 @115200.
- [ ] Panel boots to the **JOG/status screen UNLOCKED (no ALARM overlay)** — the
      2026-12-12 boot-safety change (`BOARD_HOMING_LOCK_AT_BOOT = 0`) drops grbl's
      power-up homing lock to match the stock firmware's switch-gated alarm model.
      If the ALARM overlay still appears on boot, that is a FAULT (an E-stop / limit
      is asserted, or the knob was not compiled in) — not expected.
- [ ] Serial trace shows `[key]`, `[act]`, `[mpg]`, heartbeat lines (1 Hz).
- [ ] **Key beep (new):** each panel-key press emits a ~600 ms pulse on the speaker
      line (PA13). Confirm audibly / on a scope; note the pulse length + polarity
      (active-high assumed — flip `BOARD_KEY_BEEP` / polarity if the bench disagrees).

## 1. Homing-lock recovery — the "DRO stuck at 0" fix (no motion until step 1.5)

- [ ] On the JOG page the DRO reads `+0.00` and does not move (faithful: no motion
      while locked).
- [ ] Press a JOG axis key → serial logs `[act] jog dropped: alarm up - clear first
      (host $X unlock / $H home)` and a `[key]` line with **no** `[act]` follow-on.
- [ ] MENU hub shows an **Unlock** cell (yellow open-padlock icon) while locked.
- [ ] Press **Unlock** → emits `$X` → grbl unlocks → ALARM clears → the Unlock cell
      disappears from the hub (it is context-dependent, locked-only).
- [ ] *(MOTION — owner go)* After Unlock, a JOG axis key moves the machine and the
      DRO updates live (real grbl WPos).

## 2. Panel Home (`$H`) — MOTION (owner go)

- [ ] MENU **Home** cell → emits `$H` → homing cycle runs (axes seek their limit
      switches), then the machine unlocks (homed).
- [ ] **E-stop interlock:** with the E-stop pin HELD, press Home → serial logs
      `[act] home dropped: E-stop held` and **NO motion** (the homing cycle is
      gated by the physical pin, not grbl state — owner invariant).
- [ ] Note: the PREPARE page *also* has a Home item (emits G-code `$H`, alarm-gated).
      Both paths work; the MENU one is the recovery-capable, E-stop-checked path.
      *(Flagged for owner: keep both, or drop the PREPARE duplicate?)*

## 3. MPG pendant jog emission — MOTION (owner go)

Setup: machine unlocked (via §1 or §2). Watch the serial trace + the DRO.

- [ ] **Sign:** wheel CW → `[mpg] d=+N …` (raw count increments positive).
- [ ] **No target = no motion:** with no axis selected (axis decodes `'-'`), turning
      the wheel logs `[mpg]` but emits **no** `$J` (counts dropped — safe).
- [ ] **×1:** axis=X, dial ×1 → `$J=G91 X±…` at **0.01 mm per count**; DRO moves in
      0.01 mm increments (one count = one second decimal place).
- [ ] **×10:** **0.1 mm per count**.
- [ ] **×100:** **1.0 mm per count**.
- [ ] **Direction:** CCW → the negative direction on the selected axis.
- [ ] **Each axis:** X / Y / Z dials each move their own axis.
- [ ] **E-stop interlock:** with the E-stop HELD, turning the wheel emits **no** `$J`
      (the JOG gate drops it — `status.alarm` ORs the E-stop pin).
- [ ] **Feed:** first MPG jog (no prior panel jog) runs at the 1000 mm/min fallback;
      after a panel jog the MPG follows that feed (last-commanded). Note the feel.

## 4. E-stop / limit / driver-fault safety invariants — MOTION (owner go)

> **Owner directive 2026-12-12 (round 2):** limit switches are **not** a power-cut
> mechanism — do not gate stepper power on them. Z routinely returns to home and
> legitimately trips its limit; X/Y have **both ends of travel wired to one pin**, so the
> firmware can't tell which direction was hit and can't safely stop a user-induced stall
> via limits. Real stall/fault detection belongs on the **stepper drivers' ALARM outputs**
> (TB67S109A `nALM`/`LO`), which the spec data shows are wire-OR'd onto the MCU. Findings
> + bench plan below.
>
> **⚠️ 2026-12-13 — spec `20_ALARM_SYSTEM.md` supersedes the spec-15/16 framing this section was
> originally built on.** Spec 20 (dirty-agent, from the full flash image + Ghidra) establishes that
> the stock firmware has **no driver-alarm concept and no background PB3 polling** — PB3 is the
> *probe* pin, read only at probe-cycle sites + the `Pn:` status report. The owner's hardware
> observation (nALM wire-OR'd to PB3) stands; the stock *software* just does not act on it outside
> a probe cycle. Corrected findings below.
>
> **✅ 2026-12-13 — CLOSED (owner decision, option a):** the project scope is to **support the
> current hardware as an open-source project — hardware modification is out of scope.** Stall /
> missed-step detection is a hardware limitation of this open-loop driver (§4.1 owner dx), so the
> driver-fault / PB3-poll feature is **closed as "won't build."** Findings recorded in §4.1.

### 4.1 What the firmware actually does (spec 20 authoritative + owner rulings)

| Path | Trigger | Cuts stepper power? | Mechanism / status |
|---|---|---|---|
| **E-stop** | PB2 EXTI2 falling edge → `mc_reset()` | **YES** — after the `$1` dwell (25 ms) | grbl kill → `st_go_idle()` → `steppers_disable_write()` → PA15 de-energized. **Works; matches stock** (spec 20: PB2 → the "everything off" stop). |
| **Limit X/Y/Z** | PB6/7/8 (NC optos, `$5=1`) | **NO — by design** (owner 2026-12-12) | LIM indicator + panel JOG/MPG gating only. Homing needs Z's limit; X/Y direction unknowable. **No power-cut wanted.** (Spec 20 notes stock DOES cut power on limits; owner ruling overrides — we stay alarm-only.) |
| **Driver `LO` fault** — winding short / over-temp / open-load (**NOT a stall**; owner dx 2026-12-13) | TB67S109A `LO`/`nALM` wire-OR'd onto **PB3** | **N/A — stock does not monitor it; a stall is undetectable on this hardware** | **Spec 20: stock fw has NO driver-alarm concept; PB3 (the *probe* pin) is never read outside an armed G38.x cycle.** The narrow `LO` criteria (no stall trip) explain why stock ignores it. See below. |

**Owner hardware diagnosis (2026-12-13): the `LO`/nALM line is much narrower than a "driver fault" —
there is NO stall detection.** Diagnosis of the TB67S109 shows its `LO` (alarm) output does **not**
assert on a motor stall; it asserts only on **(1) a motor-winding short-circuit, (2) over-temperature,
or (3) an open-circuit motor load**. Consequences:

- **A missed step / "stalled against something" is undetectable on this hardware** — an open-loop
  stepper with no position feedback (encoder / back-EMF / current-sense) cannot sense a mechanical
  stall in firmware. This is a **hardware limitation, not a firmware gap** — no PB3 poll or setting
  changes it.
- **PB3's activation criteria are narrower than the old "driver fault" framing** — only the three
  rare electrical cases above. That **explains the stock fw's behavior of ignoring PB3 outside probe
  cycles** (spec 20): the signal fires only on rare faults the driver *already* largely self-protects
  (over-temp → TSD shuts the output; short → over-current limit; open-load → the axis visibly doesn't
  move).
- **Spec 20's "mid-probe stall ⇒ phantom probe trigger" scenario does not occur for a mechanical
  stall** (a stall won't assert `LO`). A blocked probe simply never makes contact → the cycle correctly
  fails with **alarm 5** ("required trigger never arrived"). The phantom-trigger path exists in the
  stock *software*, but the hardware condition that would exercise it (stall→`LO`) doesn't happen.

**PB3 is the probe pin — there is no background driver-fault monitoring (spec 20 §0/§1/§9).**
The TB67S109A `nALM` outputs are wire-OR'd onto PB3 (hardware, owner), so electrically a driver
fault is indistinguishable from probe contact. The stock software disambiguates **only by time
window**: inside an armed G38.x probe cycle a PB3 event means contact (captured as the probe
position); outside it, the firmware simply does not look. Consequences (spec 20 §1/§9):

- **Alarm 4/5 are probe-fault codes, not driver-alarm codes** (4 = PB3 already active at probe
  start; 5 = required trigger never arrived by end of move). The earlier "stall ⇒ alarm 4/5 /
  Check Limits" reading (spec 15 §3–4) is **corrected**.
- **A driver fault outside a probe window is invisible** — motion is not stopped, the spindle is
  not stopped, no alarm is raised, and successive g-code runs on with silently diverging position.
- **Mid-probe driver fault = phantom probe trigger — accepted by design** (owner intent, spec 20
  §1): if metal contact is not made the motor stalls, the driver alarms, the same GPIO fires, and
  the firmware captures the stall point as the probe position. "Not a hazard to mitigate."
- **Polarity (spec 20 §0.4, corrects spec 15 §3):** with the shipped `$6=1`, **active = PB3 HIGH**
  (not "fault pulls LOW"). The internal pull-up is a fail-safe: a floating/disconnected line reads
  HIGH = active = probe cycles refused. Physical confirmation = bench item (§4.3). Our rebuild uses
  grbl's native `$6`/probe handling with `$6=1` (board_defaults), matching the stock config — so no
  code change; polarity is a bench-confirm item only.

**Alarm latch (spec 20 §1/§7):** the state byte is the latch; **any nonzero alarm code → Alarm →
g-code locked out (`error:9`, grbl `STATUS_SYSTEM_GC_LOCK`-equivalent)**; `$` commands stay
reachable. **The latch clears only via `$X`, a successful `$H`, or reset** — nothing auto-clears it
(not queue drain, not limit/e-stop release, not realtime `0x18`). This is grbl-native behavior, so
the rebuild already conforms.

**Why limits are out (owner 2026-12-12).** grbl's hard-limit reaction lives in the AVR
pin-change ISR, which is **stubbed inert** on this port (`cpu_map_gd32.h`) and no polled
replacement exists — so a limit trip today only drives the UI's LIM indicator + panel gating
(`p_limit_mask()` → `status.limit_pins`), never a motion stop or power cut. That matches the
owner's intent: homing legitimately trips Z's limit, and X/Y's dual-ended wiring makes
direction (and therefore a safe stop) unknowable. **Do not add limit→power-cut.**

### 4.2 Bench test plan (owner runs; MOTION — E-stop within reach)

**Setup.** PSU on, E-stop reachable. Optional: scope/logic-analyzer on **PA15** (stepper
enable/disable) and **PB3** (the wire-OR fault node). `$$` should show `$1=25`, `$5=1`,
`$22=1`.

**A. E-stop (the working safety path).**
1. During a jog, press the E-stop.
2. **Observe:** motion stops; after the `$1` dwell (~25 ms) the steppers de-energize
   (PA15 disable level / motors go free); grbl re-alarms; clear with `$X`/`$H`.
3. E-stop **held** → `$X` clears grbl's lock but JOG/MPG stay dropped (the pin is OR'd into
   `status.alarm` — "physical E-stop wins").

**B. Limit switches (indicator + gating only — no power cut expected).**
1. Unlocked JOG page. Jog an axis toward its limit (slow, small steps).
2. Trip the switch (jog into it, or manually actuate the opto).
3. **Observe:** status-bar **LIM** lights; panel JOG/MPG emission is gated.
4. **Expected: NO motion stop, NO power cut** (by design, §4.1). Confirm the LIM indicator
   + gating behave; record anything surprising. Repeat for X, Y, Z.
5. **Homing interaction:** run `$H` — Z should seek + release its limit normally (limits are
   disabled during the homing cycle), confirming the limit is a homing input, not a fault.

**C. Driver `LO` line — narrowed by owner diagnosis (2026-12-13); stall is NOT detectable.**
   The TB67S109 `LO` output fires only on winding short / over-temp / open-load — **not** on a motor
   stall — so there is **no stall behavior to test** (it doesn't exist in this open-loop hardware).
   The only bench items left on this line are the wiring + polarity confirmations (§4.3): LO continuity
   to PB3, and `$6=1` ⇒ active-HIGH. The "add driver-fault detection?" question is addressed in §4.3
   (recommendation: deprioritize — see there).

### 4.3 Open items to resolve

- [x] ~~Dirty-agent Q30~~ — **ANSWERED by spec 20 (2026-12-13).** Q30 asked what the stock fw does
      on a PB3 fault. Spec 20: outside a probe window PB3 is **not read at all** (no stop, no alarm,
      no power cut); inside an armed probe window it is a probe event (contact, or an accepted
      phantom trigger). The "probe-vs-alarm mode-gating" is the armed flag (`0x20000028`), set only
      by the probe executor. No further dirty-agent input needed on this.
- [ ] **LO continuity trace (owner hardware, still useful — no longer blocks anything):**
      continuity from each TB67S109A `LO`/`nALM` pin (pin 38; pin 44 on AFNG) — confirm it lands on
      PB3, and that the depth-probe connector lands on PB3. Confirms the wire-OR + probe wiring.
- [ ] **PB3 polarity bench confirm (spec 20 §11.1):** with `$6=1`, verify a driver fault / probe
      contact presents **HIGH** at PB3 (spec 20 §0.4 corrects the earlier "active-LOW" reading).
      Affects the probe path and any future driver-fault feature.
- [x] **Driver-fault detection — CLOSED 2026-12-13 (owner decision, option a): won't build.**
      Project scope (owner): **support the current hardware as an open-source project; hardware
      modification is out of scope.** The scoped "board-gated PB3 poll → driver-fault alarm + power
      cut" cannot catch a mechanical stall — the owner's TB67S109 diagnosis shows `LO` does **not**
      fire on a stall (only winding short / over-temp / open-load), and true stall/missed-step
      detection is **impossible in firmware on this open-loop hardware** (it would need added
      sensors = a hardware mod, out of scope). The narrow electrical-fault set `LO` *does* cover is
      rare and already largely self-protected by the driver (TSD / over-current) or mechanically
      obvious (open-load ⇒ the axis just doesn't move). **Decision: closed — no PB3 poll, no
      electrical-fault monitoring.** Findings recorded in §4.1 (owner hardware dx). Revisit only if
      a future hardware revision adds position feedback.
- [x] ~~Hard-limit→power-cut~~ — **dropped by owner 2026-12-12**: limits are a homing input
      + LIM indicator, not a safety power-cut (§4.1). No polled limit→alarm path to build.

## 5. Stock-firmware parity comparison (owner)

The owner compares this build's MPG/homing behavior against the **stock firmware**
on the same machine. Record divergences here → they resolve dirty-agent Q25 (feed /
step-value parity) and Q28 (gating / consuming modes).

- [ ] **Wheel direction** vs stock (CW/CCW → axis direction).
- [ ] **Per-count distance** at ×1 / ×10 / ×100 vs stock (our literal: 0.01 / 0.1 /
      1.0 mm per count; stock may differ — the owner noted the dial values are
      "unlikely to be a multiple of the stock 'step' value").
- [ ] **Axis mapping** (X/Y/Z dials) vs stock.
- [ ] **Feed rate** of the MPG `$J` vs stock (ours: last-commanded, fallback 1000).
- [ ] **Gating:** does stock consume the wheel in all modes or jog-only? Is it
      gated against alarm / E-stop / limits? (ours: any mode, alarm-gated — Q28.)
- [ ] **`$H` homing** behavior vs stock (cycle, unlock, direction).
- [ ] Findings recorded below → feed back into Q25 / Q28 + `board_config.h` knobs.

### Parity findings (owner notes)

- _(none yet)_

---

*Carried follow-ups (not motion): hard-limit reaction + stall alarm (§4.3 — both
gaps, see §4.1); MPG mode gating parity (Q28); PREPARE-vs-MENU Home duplication
(§2); spec 19 §10 phase 2 (buffered text streaming — the dirty-rect DRO fast path
landed 2026-12-12, `ui_panel3018` p_draw).*