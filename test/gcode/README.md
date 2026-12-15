# Safe G-code test suite (bench / M3 parity)

Conservative G-code files for exercising the machine's functionality on the
bench. **Run them in order** — the first two have no motion at all.

> **Motion-safety hard rule:** these files are *templates*. You (the owner) are
> at the machine — **review every file, verify clear travel, and keep a hand on
> feed-hold / E-stop before running anything that moves.** Nothing here is sent
> or run by the agent.

## The tests

| File | Moves? | What it proves |
|---|---|---|
| `t01_units.nc` | **No** | Wire + parse path: units, modal modes, dwell, spindle-off. **Start here.** |
| `t02_spindle.nc` | **No** | Spindle PWM (`M3`/`M5`). On this board `M3` also drives the PA11 air-assist / laser default — **keep clear; never look into a laser beam.** |
| `t03_xy.nc` | Yes | XY interpolation + limits: a small relative square at a safe Z lift. |
| `t04_arcs.nc` | Yes | Circular interpolation (`G2` with I/J): one bounded 180° arc + return. |

Each motion file uses **relative moves (`G91`)** from the post-home position so
the distances are predictable, a **low feed** (XY F600 / Z F300), and a **Z lift
to clearance** first. Values marked `<-- ADJUST / VERIFY` depend on your setup —
change them before running.

## How to run — over host serial (works today)

The production firmware does **not** run G-code from the SD card yet (that is the
SD-run increment being built now). Until it lands, send the files over the
USB-serial link — which *also* exercises M3 host-compat (Candle/GRBL-sender):

1. Flash the firmware (SD-update chain), open **Candle** on
   `/dev/cu.usbserial-10` @ 115200, and **connect**.
2. **Home** the machine (panel *Home* tile, or send `$H`).
3. Open a `.nc` file and **Run**. Watch the DRO + the panel alarm banner.
4. For a single line, `python3 tools/bench/usb_probe.py send "G21"` also works
   (single GRBL lines only — use Candle for whole files).

**Recommended order:** `t01` (no motion) → `t02` (spindle, no motion) →
`t03` (XY) → `t04` (arcs). If `t01` alarms, stop — the G-code path itself has a
problem, not the machine.

## How to run — from the SD card (once the SD-run increment lands)

Copy a `.nc` file to the card's **root directory** (8.3 name, e.g. `T03XY.NC` —
the FAT layer is root + 8.3 only for now). On the panel: **MENU → Prepare →
"SD Card"** (or the hub *Start* tile once homed) opens the file browser; select
the job and it runs from the card with on-screen progress + stop. *(This is the
piece being wired up now — the SD-run engine is built + host-tested; the panel
browser/run screen + boot mount are the remaining steps.)*

## Notes

- **G-code line length:** keep lines under ~120 chars (grbl's RX ring is 128 B;
  the SD-run engine truncates longer lines).
- **Comments:** `;` comment-only and blank lines are skipped by the SD-run
  engine; inline comments after code are fine. Candle sends the file as-is and
  grbl handles comments natively.
- **Units/modes:** every file sets `G21` (mm) explicitly and restores `G90`
  (absolute) at the end, so the machine is left in a clean state.