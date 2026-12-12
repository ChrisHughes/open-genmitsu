# 19 — Panel UI State Machine (Blueprint · DRAFT)

> **DRAFT — for owner review, not yet a build contract.** Designs the offline-panel UI state
> machine from spec 13 §2 (target UX) + spec 18 §4 (vendor 8-state model) + spec 10 (architecture:
> UI in `features/`, ATC = `features/atc` on jog/probe primitives). Built with explicit extension
> points for the owner's four future use-cases: **ATC, spindle reverse, MPG, software calibration.**

## 0. TL;DR

A **mode-based state machine** on the GD32 driven by **normalized input events**, with a
**persistent status bar**, per-mode screens, and two injected seams — **render** (ST7735S) and
**action** (grbl commands). The keypad decode (`features/keypad`) is already the input front-end.
Baseline = status / menu / jog / prepare / file / run / settings / alarm; **ATC, calibration, MPG
and spindle-reverse are additive modes + input sources, not rewrites.**

## 1. Principles

1. Clean-room **behavioral** contract (spec 13/18), not vendor byte-parity.
2. **Testable**: pure state machine + injected render/input/action seams (the air_assist / keypad
   pattern) — host-unit-testable with mocks, no hardware.
3. **Lean**: fits the 96 KB slot; no UI framework; hand-rolled ST7735S (spec 18 §0).
4. **Layered** (spec 10 §4b/§4c): board data in `hal/board`, drivers in `drivers/`, UI logic in
   `features/`; no board names inside `features/`; capability flags gate features.

## 2. Architecture

```
 input sources                 UI core (features/ui)          injected seams
 ─────────────                 ────────────────────          ──────────────
 keypad (ADC ladder → key) ─┐
 MPG   (future)             ─┼→ ui_event_t → mode state ─┬→ render → st7735
 host  (future)             ─┘             machine      └→ action  → grbl
                                             │
                                       status bar (drawn every frame)
```

- **Input seam** — every source becomes a `ui_event_t {type,key}` (KEY / MPG / HOST / TICK). The
  UI core never touches ADC/GPIO; `features/keypad` (`keypad_decode`) is the KEY front-end.
- **Action seam** — handlers emit a `ui_action_t` (G-code line, `$J=` jog, settings write, realtime
  byte) through an injected function → a thin grbl adapter. The state machine stays grbl-free.
- **Render seam** — screens are layout data + injected draw primitives over `drivers/st7735`.

## 3. Mode state machine

A central dispatcher calls the current mode's `enter / tick / on_event / draw`; handlers may request
a transition. The status bar is drawn every frame beneath the mode screen.

**Baseline (v-panel):**

| Mode | Behavior | Vendor ref |
|---|---|---|
| `STATUS` | home: status bar + hints; SELECT → MENU | 0 (idle) |
| `MENU` | Jog / Prepare / File / Settings / [Tools] / [Calibrate] | 1 |
| `JOG` | axis + step + direction, hold-to-jog, limit auto-suspend | 5 / 0 |
| `PREPARE` | Spindle / Probe / Zero>XY / Zero>XYZ / Start / Reset (wizards + confirm) | 2 |
| `FILE` | SD browser | 3 |
| `RUN` | SD run: progress, feed-hold, resume | 4 / 6 / 7 |
| `SETTINGS` | grouped editor (machine / limits / spindle / safety) | 1 |
| `ALARM` | cause + recovery actions + one-key ack (modal overlay) | overlays |

**Future (additive modes / sources):** `TOOLS` (ATC), `CALIBRATE` (wizards), a spindle page
(M3/M4/M5 + direction), and MPG as a `JOG` input source.

## 3b. Manual / DRO mode — owner's primary hands-on use-case (2026-12-11)

The owner's headline manual-milling workflow: a mode that makes the machine behave like a **3-axis
mill with a DRO**. Elements:

- **Large X/Y/Z delta readout** — the dominant screen element: work position (delta from the zero
  point) in big glyphs, live from grbl's realtime `WPos`.
- **Easy zero, no homing required** — a one-key "zero here" that sets the work-coordinate offset at
  the *current* position, so calibration / positioning works **irrespective of the homing position**.
- **Jog** — the axis keys move; watch the delta to position by eye (manual calibration). Hold-to-jog
  and/or step jog.
- **Spindle on/off** — an easy toggle in this mode, so it is a complete manual-mill console.

This is the natural home for a future **MPG handwheel** as a precise-jog input, and it subsumes the
earlier "calibration" idea.

**Owner decisions (2026-12-12) + stock-manual confirmation (offline-controller manual p.29-33).**
The panel has 6 axis keys + STEP + SELECT + BACK/ENTER. Resolved keymap for this mode (tunable in
`features/ui_panel3018/ui_panel3018.c`):

- **Axis keys (X±/Y±/Z±) always jog** — never repurposed (owner answer 1 + 7).
- **STEP** cycles the jog step size (0.1 / 1 / 10 mm) — matches the stock "manual moving distance
  option (×0.01 / ×0.1 / ×1)" (manual p.29/31).
- **SELECT** advances an on-screen action menu `[Zero, Clear, Spindle, (Dir), Back]` — it never jogs
  and never fires an action directly (owner answer 7: a key must not do something other than its label).
- **BACK/ENTER** activates / confirms the highlighted menu item.
- **Zero** = a *temporary* `G92` at the current position (home / machine position preserved), and a
  **Clear** option (offered once a zero is set) = `G92.1` back to the underlying coordinate system.
  grbl 1.1h confirmed: G92 "remains active unless G92.1 disables it" (`grbl/grbl/gcode.c`), so it does
  not clear home — exactly the owner's requirement (note 2).
- **Spindle** toggles on/off in this menu; **Dir** (CW/CCW) appears only with the spindle-reverse
  compile gate (a DIY mod, owner answer 5).

Stock Prepare-page + zero flow confirmed on manual p.31 (Spindle / Probe / Home / Zero-XY / Zero-XYZ /
Start Project / Reset; Zero "sets the work origin to the current position"). DRO → realtime `WPos`;
jog → `$J=G91 …` (step-per-press in P1; hold-to-jog is a refinement driven by HAL release events);
spindle → `M3`/`M5` (+`M4` under the reverse gate) + `S`.

## 4. Persistent status bar (spec 13 §2.1)

**Owner decision (2026-12-12, note 3):** the stock status bar is deliberately minimal — it shows only
**which page you are on** and **whether an SD card is inserted**, plus the alarm/limit indicator the
stock banner raises on a limit / E-stop (manual p.33). The rich numeric DRO lives in the JOG screen
(§3b), not the banner. `ui_status_t.sd_inserted` feeds the SD indicator; the page label comes from the
current mode. (The earlier "beat the stock defects" idea of a numeric banner is deferred — keep the
banner lean per the owner.)

## 5. Action seam ↔ grbl

`ui_action_t` kinds: `GCODE_LINE`, `JOG` (`$J=G91 …`), `SETTINGS_SET`, `REALTIME` (feed hold /
reset), `STATUS_REQ`. grbl 1.1h already provides `$J` jog + realtime control; a thin adapter maps
actions into the port surface. The status bar reads grbl's realtime status. The UI runs as a
cooperative task in the main loop (scan keys → update UI → feed grbl), distinct from host-serial mode.

## 6. Future use-case extension points

- **ATC (G3):** `features/atc` = T-code + fixture-station state machine **built on the jog/probe
  primitives** (spec 10 §4.6). UI `MODE_TOOLS`: tool table, select T, run change flow, touch-off.
- **Spindle reverse:** M4 is already a v1 output (air-assist relay). UI: direction (CW/CCW/off) in
  the status bar + a spindle page to set M3/M4/M5 + speed. Low UI cost.
- **MPG:** an input source emitting MPG events (per-axis pulse counts) consumed by `MODE_JOG`
  alongside keys. Needs the pin map (ledger A20).
- **Calibration:** `MODE_CALIBRATE` wizards (steps/mm, axis alignment, probe offset) reusing the
  jog + probe primitives; settings-backed.

## 7. Proposed layout

Two layers, split so the board-agnostic seam stays thin (owner size constraint, 2026-12-12):

- **`features/ui/`** — the board-agnostic **contract + minimal runtime**, board-name-free:
  `ui_types.h` (events / actions / status / render+action seam typedefs — types only, ~0 flash),
  `ui.{c,h}` (the `ui_t` context + a SINGLE `ui_board_ops_t {on_event,tick,draw}` + null-guarded
  emit/draw helpers). **No** per-mode function-pointer table, **no** board state, **no** widget/layout
  engine. Measured ARM `-Os`: core = 274 B flash.
- **`features/ui_panel3018/`** — the **concrete** UI for the 3018-PROVer V2 / 3020-PRO MAX V2 /
  3020-PRO Ultra offline-panel family (owner note 5): keymap + `switch(mode)` state machine + every
  screen + layout + board state, written for this panel's 9-key ladder + 128×160 ST7735S. It shares
  only `features/ui/`. A future board (different buttons / screen / touch) is a sibling folder sharing
  the same types — never forced to populate a generic framework. Measured ARM `-Os`: panel = 2,458 B
  flash + 76 B RAM (total UI ≈ 2.7 KB ≈ 2.8% of the 96 KB slot).

Optional DIY features are `#if`-gated **at the point the code lives** (`UI_ENABLE_ATC`,
`UI_ENABLE_SPINDLE_REVERSE`, default off), so the shipped binary carries no dead conditional when a
gate is off (gates on adds only +117 B). HAL binding `hal/gd32f103/ui_gd32.c` (wires render/input/
action). Keypad decode stays `features/keypad`; LCD stays `drivers/st7735` + `hal/gd32f103/lcd_gd32.c`;
ADC stays `hal/gd32f103/adc_gd32.c`.

## 8. Baseline build plan (each increment host-tested)

1. **P1** — core + status bar + `JOG` + `MENU` + keymap (no SD).
2. **P2** — `PREPARE` wizards + `ALARM` recovery.
3. **P3** — `FILE` / `RUN` (needs the SD-read stack, already bench-proven).
4. **P4** — `SETTINGS` editor.
5. **P5+** — future: ATC / calibration / MPG / spindle pages as capability-flagged add-ons.

## 9. Owner resolutions (2026-12-12) — supersedes the open-questions list

The owner reviewed the blueprint + the stock offline-controller manual (p.29-33). Resolutions:

1. **SELECT is a dedicated "select next item" key; jog controls always jog** (answer 1). Menus use
   SELECT to advance the selection and BACK/ENTER to activate.
2. **ATC is a DIY mod — not part of the stock build.** It is a compile option (`UI_ENABLE_ATC`) that
   encapsulates hard-coded G-code tool-change moves (`features/atc`), so others can invent different
   ATC schemes. UI `MODE_TOOLS` is gated.
3. **MPG is not mapped yet** — pins opaque; owner to investigate (ledger A20). Deferred.
4. **Calibration:** stock firmware does not expose calibration in its UI; calibration-type options are
   deferred to later extension work. (The Manual/DRO mode §3b covers the owner's positioning need.)
5. **Spindle direction is a DIY mod — gated by a compile flag (`UI_ENABLE_SPINDLE_REVERSE`), off by
   default.** When on, direction (CW/CCW) appears under the spindle toggle in the DRO menu.
6. **"Mode set"** — the owner was unsure what this referred to; the baseline mode list (§3) stands as
   proposed, with TOOLS (ATC) compile-gated.
7. **DRO-mode keymap (§3b):** do NOT repurpose STEP / SELECT away from their labels. STEP cycles the
   jog step; SELECT cycles an on-screen `[Zero, Clear, Spindle, (Dir), Back]` menu; BACK/ENTER toggles
   / activates the highlighted item. **Zero = a temporary G92** (home preserved) with a **Clear**
   option (G92.1) back to global coords.
8. **SD job-start flow (note 1):** starting a job from SD lets you jog the spindle to the work starting
   point, then hit enter to start — the FILE/RUN flow (P3) must expose this.
9. **Settings (note 4):** the stock settings page is Jog Feed, Spindle RPM, Probe Feed, Probe Tool
   Height, Z-Rise Height — all stored / relayed (SETTINGS mode, P4; landed early, host-tested).
10. **Board segmentation (note 5):** the UI is segmented into `features/ui_panel3018/` for this
    controller's screen size / control scheme; other Genmitsu boards get sibling folders (§7).