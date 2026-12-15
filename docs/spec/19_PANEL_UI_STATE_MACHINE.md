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
| `STATUS` | boot splash: centered "open-genmitsu"; auto-advances to MENU after ~1 s of ticks (a key press skips sooner; boot-only — MENU is the root and has no item that returns here) | 0 (idle) |
| `MENU` | 2×2 icon grid of large cells (Jog / Prepare / Settings / [Tools] — row-major, rect-composed icons + labels); SELECT advances, BACK/ENTER activates. Root hub: no "Back" item (owner 2026-12-12 round 3 — it led to a dead-end splash page) | 1 |
| `JOG` | axis + step + direction, hold-to-jog, limit auto-suspend | 5 / 0 |
| `PREPARE` | Spindle / Probe / Zero>XY / Zero>XYZ / Start / Reset (wizards + confirm) | 2 |
| `FILE` | SD browser | 3 |
| `RUN` | SD run: progress, feed-hold, resume | 4 / 6 / 7 |
| `SETTINGS` | grouped editor (machine / limits / spindle / safety) | 1 |
| `ALARM` | cause + recovery actions + one-key ack (modal overlay; **dismissal ≠ clearing** — the fault state persists and the status bar keeps warning, round-4c note) | overlays |

> Implementation note (owner bench 2026-12-12): the original "home page" was a dead
> end, so STATUS became a transient boot splash and MENU (the icon grid) is the hub
> you land in. `ui_tick()` no longer forces a redraw — a tick dirties the screen
> only when the board's tick handler changes something (otherwise a static splash
> would repaint the full panel every beat).
>
> Round 3 (owner bench 2026-12-12): the grid is 2×2 large cells (64×72 px, 24×24
> icons) — the first 4-across row wasted the panel — and MENU's "Back" item is
> gone (it led to the dead-end splash); the sub-screens keep their Back → MENU.
> Bench fixes from the same round: the 5×7 font's 'u' glyph read as 'v' (broken
> bottom-right), and the LCD RAM window needed xoff=2 (the ST7735S visible area
> is GRAM columns 2..129 / rows 1..160; xoff=1 left one column of unpainted,
> white RAM visible at an edge). SD detection became hot-plug: a ~1 Hz
> CMD0-only presence poll (`sd_present()`) updates the status-bar flag while
> running, instead of a boot-only probe.
>
> Round 4 (2026-12-12): **ALARM is real.** uitest's read-only pin monitor
> reflects the actual E-stop (PB2, active-low — owner-verified) into
> `status.alarm` and the limit pins (PB6/7/8, active-high — spec 04 bench fact)
> into `status.limit_pins`; both are input-only reads (no motion path, no
> grbl, actions still log-only). Limits show the status-bar `LIM` indicator
> only — no screen latch in the bench harness (no motion to stop; the full-fw
> latch arrives with grbl). The DRO `WPos` readout stays a seam until the
> grbl integration.
>
> Round 4b (owner bench 2026-12-12): the round-4 ack design ("refuse to clear
> while held") was **intrusive** — the E-stop circuit is PSU-rail dependent, so
> on USB-only supply PB2 reads pressed constantly and the overlay became
> inescapable ("no point having ENTER = ack if it can't be dismissed").
> Revised to the owner's semantics: the ALARM screen **appears automatically**
> on a new `status.alarm` assertion and **clears itself automatically** when
> the state drops (the normal press/release case needs no key at all);
> **ENTER = ack dismisses and the dismissal holds** for the current assertion
> (no re-latch — one keypress makes a stuck-pressed pin usable); a fresh
> assertion after a clear re-arms and re-shows. The harness now mirrors the
> pin LEVEL into `status.alarm` (no latch of its own). Implementation: an
> edge tracker (`alarm_seen`) in `p_tick` is the whole mechanism — no re-latch
> flag; the ack emission (REALTIME reset) stays for the future grbl adapter.
>
> Round 4c (owner, 2026-12-12 — safety-critical clarification): **clearing the
> banner is not clearing the alarm.** The stock fw keeps its alarm banner up
> until the fault actually clears; likewise here the 4b ack dismissal is only a
> UI convenience — the alarm *state* is independent of the banner:
> (a) the status bar keeps warning with a **red exclamation triangle** while
> `status.alarm` is up (replaces the round-4 "ALRM" text — 12×12 at x=54,
> rect-composed); (b) **action-seam safety invariant**: `ui_emit_action` drops
> motion/energizing intents (`JOG` / `SPINDLE` / `GCODE`) while `status.alarm`
> is true — no CNC operation of any kind until the fault actually clears;
> recovery channels (`REALTIME` reset, `SETTINGS_SET`, zero) are never gated,
> so nothing deadlocks. The panel-side gate is defense in depth; the backend
> remains the authority (grbl enforces STATE_ALARM natively) and the future
> action adapter must never route motion around it (§5).
>
> Round 5 (owner bench 2026-12-12): two fixes from the owner's bench report.
> (1) **The alarm triangle was invisible**: `ui_draw_rect` takes CORNER
> coordinates `(x0,y0,x1,y1)`, but the icon passed `(dx,dy,w,h)` → every rect
> came out degenerate (`x1<x0`). Fixed; the host mock now records rect
> geometry, so this bug class is caught in tests (all rects asserted valid +
> the triangle's red bands asserted present in the status bar). (2)
> **Settings values were invisible**: newlib-nano (`--specs=nano.specs`)
> silently DROPS `%f` output unless `_printf_float` is force-linked (~10 KB —
> rejected by the lean budget). All numeric UI text now goes through
> integer-only formatters (`p_fmt_fixed` / `p_fmt_dro` in
> `ui_panel3018.c`) — **`%f`/`%e`/`%g` are banned in firmware-linked code**.
> Settings rows are now "Label: value" (stock parity, per-field decimals —
> the tool height shows 3 like the stock screen; units don't fit the
> 128 px / 6 px-per-glyph budget, so they are omitted). The same fix repairs
> the DRO axis rows, the jog Step row, and the probe G-code string (which was
> silently malformed — a latent safety issue once the probe goes live).
> Division stays 32-bit (M3 hardware SDIV; int64 division pulls ~2 KB of
> libgcc helpers — measured on the bench build).
>
> Round 5b (owner 2026-12-12 — minor): displayed precision must not exceed
> what the X± step can produce ("why display 4 significant figures if I can
> only increment or decrement in steps of 1"). Decimals are now DERIVED from
> the step (`p_step_dec`: integer step → 0 decimals, 0.1 → 1, 0.01 → 2, cap
> 2); the hand-set per-field `dec` is deleted, so display and step can never
> drift apart again. Settings: "Probe Ht: 1" (was "1.000"). The jog Step row
> uses the same rule: "Step 0.1" / "Step 1" / "Step 10" (was "Step 1.0").
> The DRO WPos rows keep 2 decimals — those values come from grbl, not from a
> step-quantized key.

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
banner lean per the owner.) Round 4: the indicators are live — fed by uitest's
read-only pin monitor on the real PB2 / PB6-8. Round 4c: `status.alarm` → a
**red exclamation triangle** (12×12 at x=54, rect-composed; owner: the
universal fault symbol — and it keeps warning while the ALARM banner is
dismissed, because dismissing the banner is not clearing the alarm, §3
round-4c note); `status.limit_pins` → `LIM` (x=81).

## 5. Action seam ↔ grbl

`ui_action_t` kinds: `GCODE_LINE`, `JOG` (`$J=G91 …`), `SETTINGS_SET`, `REALTIME` (feed hold /
reset), `STATUS_REQ`. grbl 1.1h already provides `$J` jog + realtime control; a thin adapter maps
actions into the port surface. The status bar reads grbl's realtime status. The UI runs as a
cooperative task in the main loop (scan keys → update UI → feed grbl), distinct from host-serial mode.

**Safety invariant (owner 2026-12-12 — safety critical): alarm state blocks operation.**
While `status.alarm` is true, `ui_emit_action` drops `JOG` / `SPINDLE` / `GCODE` actions — the UI
never emits motion/energizing intents while a fault is live; the fault must actually clear first
(dismissing the ALARM banner does not clear it). `REALTIME` (reset / feed hold), `SETTINGS_SET`, and
zero actions are never gated, so recovery cannot deadlock. The backend remains the ultimate
authority: grbl 1.1h natively refuses motion in STATE_ALARM, and the adapter must map all motion
through grbl — never drive steppers/spindle directly while an alarm is up.

**Landed (panel milestone, grbl-integration session — the firmware image IS the panel console).**
The adapter above is now real, hardware-agnostic and host-tested
(`features/ui_adapter/ui_adapter.{c,h}`, 72/72 checks):

- **Outbound** — `ui_adapter_format_action()` maps every `ui_action_t` to grbl input:
  `JOG` → `$J=G91 {axis}{±}{dist:.2f} F{feed}` (F omitted when ≤ 0), `SPINDLE` → `M3`/`M4 S{rpm}`
  / `M5`, `GCODE` → verbatim passthrough, `ZERO` → `G92 {axis}0 …` subset of the axis mask,
  `ZERO_CLEAR` → `G92.1`, `STATUS_REQ` → the `EXEC_STATUS_REPORT` flag (host `?` equivalent),
  `REALTIME` → emit codes the glue turns into the same actions grbl's RX ISR takes for
  `0x18` (`mc_reset()`) / feed-hold (`EXEC_FEED_HOLD`). Settings: only `SPINDLE_RPM` has a
  grbl 1.1h home (`$30`, clamped 0..65535); the other four vendor settings stay panel-local
  (no grbl equivalent — persistence is the M3 / ledger A17 seam). Integer-only formatting
  (round-5 rule) + bounded 32-bit math throughout.
- **Injection path** — lines go through `serial_inject_line()` (port surface, `serial_gd32.c`):
  a PRIMASK-guarded write into the RX ring, the exact path host input takes. grbl's own parser,
  line handling, and STATE_ALARM lockout therefore apply unchanged to panel commands — the
  alarm invariant above is enforced three times over (`ui_emit_action`, the adapter path,
  grbl itself). Best-effort: a full ring drops the remainder (UI lines are short).
- **Clock** — `protocol_main_loop()` spin-calls `serial_read()` while the RX ring is empty
  (grbl's own idle spin); `serial_read()`'s empty path calls a registered idle hook
  (`serial_set_idle_hook`). The UI runs cooperatively off that hook — no grbl edits, no extra
  timer ISR: key scan 20 ms, UI tick 50 ms, status refresh 100 ms, throttled by the DWT cycle
  counter (free-running, no ISR). Known limitation: during a planner-full busy-wait the UI
  briefly pauses and resumes when grbl drains; a full-screen redraw costs a few ms of polled
  SPI2 while incoming bytes keep buffering in the RX ring (ISR-driven) — ample headroom at
  115200 for panel-era traffic (hostlink streaming is v2).
- **Inbound** — `ui_adapter_status_update()` fills `ui_status_t` from a plain machine snapshot:
  grbl state bitflags → {alarm, mstate} priority mapping (alarm/sleep > door/hold > jog >
  cycle/homing > idle), WPos via grbl's report.c formula
  (`machine − (coord_system + coord_offset [+ tool_length_offset on the TLO axis])`, steps → mm
  with a divide-by-zero/NaN guard), physical E-stop OR'd into `alarm` (the pin wins — matches
  the bench-verified uitest semantics), limit pins masked to the three axis bits. The glue
  change-detects the snapshot (`ui_set_status` always dirties) so an idle panel costs zero LCD
  traffic; the DRO refreshes at the 100 ms cadence during motion. `sd_inserted` is false in the
  v1 firmware (no SD feature — P3); spindle/feed readouts are commanded-state tracking.
- **Wiring** — `hal/gd32f103/ui_machine_gd32.{c,h}` is the only UI TU that links grbl globals;
  `main_gd32.c` calls `ui_machine_gd32_start()` once (after pin/serial/settings init and the
  `sys.state` setup). The reset loop is untouched. `syscalls_gd32.o` joins the firmware link
  (the panel's integer-only `snprintf` pulls newlib's stdio/malloc machinery — the same
  `_sbrk` shim the bench images already use).

Image budget after integration: **47,220 B / 96,256 B slot (49%)**, RAM ≈ 6.7 KB / 20 KB.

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
   **Semantics (owner 2026-12-14):** Probe Tool Height + Z-Rise Height are inputs to the
   post-probe work-surface math — the probe measures Z from 0 down to the probe test pad,
   `pad_Z + Probe Tool Height` = spoilboard/bed height, minus Z-Rise Height (clamps/fixtures
   under the work) = work surface. The math is not implemented yet. Probe Tool Height does
   NOT cap the descent: the stock probe line is a fixed relative travel (spec 18 §3.2
   `G21 G91 G38.2 Z-50 F<feed>`), so the PREPARE probe emits that stock-parity fixed descent
   independent of Probe Tool Height (owner 2026-12-14 — the earlier Probe-Ht travel cap was
   an undocumented inference that caused a false PROBE_FAIL_CONTACT).
10. **Board segmentation (note 5):** the UI is segmented into `features/ui_panel3018/` for this
    controller's screen size / control scheme; other Genmitsu boards get sibling folders (§7).

## 10. MPG + LCD render-performance design (2026-12-12, agent analysis — DRAFT)

**Requirement (owner):** the MPG wheel must drive the on-screen DRO **without blocking the jog
path** — "don't lose steps on the expensive LCD redraw" — preferring region-only updates (the
axis-number area) over full repaints.

### 10a. Architectural facts first

- **Steps cannot literally be lost by LCD work.** Step pulses are generated in the TIM2 ISR
  (`stepper_gd32.c`), independent of the main loop. What a blocking redraw *does* degrade:
  (1) jog-command latency (MPG deltas wait for the idle hook), (2) key responsiveness (the 20 ms
  key-scan poll is starved), (3) the serial RX ring — 128 B @ 115200 ≈ **11 ms** window, shorter
  than a full redraw (host bytes, incl. 0x18/feed-hold, drop if the host is streaming; the
  physical E-stop EXTI stays the authoritative safety net), (4) DRO lag.
- **Measured cost model (why the owner's concern is well founded).** SPI2 data phase =
  APB1/8 = **4.5 MHz** (~2–2.5 µs/byte incl. polling overhead). A full JOG-screen redraw today:
  body fill 128×144×2 B = 36,864 B ≈ **65 ms** of wire alone; DRO text via `st7735_draw_text`
  emits **one 1×1 `fill_rect` per lit pixel** (each = CASET/RASET + RAMWR transaction ≈ 12 B
  overhead) ≈ 9 ms for the three 9-glyph fields; status bar ≈ 7 ms + text. Total ≈ **~80–100 ms
  blocking per redraw**. `ui_set_status()` marks dirty on *every* WPos change, so during motion
  the hook is redraw-saturated at the 100 ms status cadence. (The "a few ms" comment in
  `ui_machine_gd32.c` lines 37–40 understates a full frame — correct it during implementation.)

### 10b. Fix stack (phased; each independently bench-verifiable)

1. **Dirty-rect DRO fast path (owner's proposal — correct).** `jog_draw` caches the last string
   per axis field; on a redraw in JOG mode whose only changes are the `wpos` strings, repaint
   **only the changed axis-field rects** (per-field memcmp; an untouched axis costs zero SPI).
   No full-body fill. Lives in `ui_panel3018` — the board module owns its own geometry, keeping
   the `features/ui` seam thin (2026-12-12 thin-seam decision). Cost: one field ≈ 60×11 px window
   ≈ 1.3 KB ≈ **~3 ms @4.5 MHz, <1 ms @18 MHz** — vs ~90 ms today (**30–90×**). Later refinement
   if ever needed: per-character diff (only the changed digit cells).
2. **Buffered text streaming (`drivers/st7735/st7735_text.c`).** Rewrite `st7735_draw_text` to
   render the string into a staging buffer and stream **one windowed RAMWR** instead of per-pixel
   fill_rects. Signature unchanged — `st7735_t` already carries begin/cmd/data/end, and the host
   tests keep recording through the same mock. ~5× on all text; prerequisite for (1) to pay off.
3. **Hook ordering — jog before draw.** The idle hook becomes: keys → **MPG delta drain**
   (inject `$J=G91`, smoothness cap per poll) → status refresh → **draw last** (the only
   unbounded work). MPG input: the EXTI ISR only bumps a volatile counter (µs-scale per edge;
   single-digit-% CPU at fast wheel speeds); the drain deltas a **cumulative** counter, so even
   if a draw stalls the hook, **no position is lost** — the counter is authoritative and the
   deltas are exactly what the wheel turned. Batching only affects feel, never accuracy.
4. **SPI clock bench knob.** LCD data phase 4.5 MHz → 9/18 MHz (`spi2_set_psc()` already exists;
   ST7735S write-cycle max ≈ 20 MHz per datasheet; the HC245 bus is fast; the SD is deselected
   on the shared bus). Full-frame wire time 72.8 ms → 18.2 ms @18 MHz. One-line bench-tunable
   knob (config-not-guesses rule); SD keeps its own lower init clock.
5. **Deferred: chunked full redraws** (row-band interleaving across hook calls). Only if the
   bench shows mode-change full repaints still hurt. With 1–4 a full redraw is ~25–45 ms and
   user-initiated/rare; chunking adds torn-frame + renderer-state complexity — earn it with
   measurements, don't pre-pay it.

### 10c. Safety + scope notes

- RX-ring overflow during redraws is bounded and host-only; optional mitigation if v2 hostlink
  streaming needs it: ring 128 → 256 B (+128 B SRAM; ~13 KB free of 20 KB).
- The render design is **input-source-agnostic**: until dirty-agent Q24–Q28 answer how the
  pendant's axis-select/step lines wire in, the DRO fast path serves the panel's own axis keys
  + STEP ladder identically; adding `UI_EVT_MPG` as a source (per §6) changes the event feed,
  not the render path.
- Build order: (2) text streaming → (1) DRO fast path → (3) hook ordering (with the MPG driver,
  section I questions) → (4) SPI knob on the bench. (2)+(1) are pure/host-testable today.