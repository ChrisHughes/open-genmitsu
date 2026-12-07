# 03 — G-code / M-code Parser Spec

> Parser function: `FUN_08009584` (app region). Upstream reference: gnea/grbl `gcode.c`
> (1.1f-generation). **[UPSTREAM]** unless tagged **[VENDOR]**.

## 1. Modal state bytes (parser struct @ `0x2000054C`)

| Command | Write | Bit meaning |
|---|---|---|
| M3 | `[+0xA] = 0x10` | SPINDLE_CW |
| M4 | `[+0xA] = 0x20` | SPINDLE_CCW |
| M5 | `[+0xA] = 0x00` | spindle stop |
| M8 | `[+0x9] = 0x40` | COOLANT_FLOOD |
| M9 | `[+0x9] = 0x00` | coolant off |
| M7 | — | **unsupported** → error code 0x14 |
| M0/M2 | `[+0x8] = 3` | end-of-program group (with M30) |
| M30 | same group as M0/M2 | program stop |

Bit layout matches upstream `planner.h` `PL_COND_FLAG_*`: 0x10 CW, 0x20 CCW, 0x40 flood,
0x80 mist; spindle mask 0x30, accessory mask 0xC0. **[UPSTREAM]**

### 1b. M-code acceptance table (decoded 2025-12-06, parser `0x4d` branch)

- **Accepted:** M0, M1, M2, M3, M4, M5, M8, M9, M30. **Anything else → error 0x14**
  (unsupported) — M6, M7, M48… all rejected. **[VENDOR]** (upstream 1.1f accepts M6/M7.)
- **Duplicate word in one line → 0x15**; malformed/missing-value forms → 0x17.
- Spindle/coolant state written to the **single modal struct @RAM `0x2000054C`**,
  reached through **two literal-pool aliases** (slot `0x08009948` for the M0–M3
  branch, slot `0x08009D30` for the M4/M5/M8/M9 branch) — one struct, not copies
  (confirmed by Ubuntu-era raw disasm, `ghidra_analysis_output11.txt`: both slots
  hold `0x2000054C`). M3→`[+0xA]=0x10`, M4→`0x20`, M5→`0x00`; M8→`[+0x9]=0x40`,
  M9→`0x00`; M0→`[+0x8]=3`, M1→no-op, M2→`[+0x8]=value`.

## 2. Commit path (parser → runtime)

- The realtime applier `FUN_0800F946` reads a *different* runtime struct (literal
  `0x20000508`): `r4 = [A+9] | [A+8]`; spindle-stop SM struct @ `0x2000058C`.
- Modal state is committed to the runtime struct on block execution (grbl-style
  `mc_mm_plan`/block-state sync). **[UPSTREAM pattern, VENDOR addresses]**

## 3. Realtime applier (`FUN_0800F946`)

- @ `0x0800FA50`: `r0 = state & 0x30` → pump driver `FUN_08012E96` (**[VENDOR]** coupling of
  spindle bits to the air-assist output — the root cause of the M3/pump bug).
- @ `0x0800FA74`: `r0 = state & 0x40` → aux setter `FUN_080093CE` (**[VENDOR]** flood→PA11).
- Handles spindle-stop sequences, sleep (state 0x80), e-stop paths; sleep pump-off @
  `0x0800F9E8` (safety, preserved in all patches).

## 4. Event processor (`FUN_0800F49A`)

- UI/panel M7–M9 override toggles: `bVar7 & 0xC0` → toggles bit 0x40 of coolant state byte →
  aux setter. This is where the offline-panel coolant toggle drives PA11. **[VENDOR]**

## 5. Command set (serial)

- Standard grbl: `$$ $0-… $J=… $H $X $SLP $C $J $Nx` plus `?`, `!`, `~`, 0x18.
- Extended realtime chars `0x84–0xA2` set override/flag bits only (no update trigger). **[TBD exact semantics]**
- Status report format: resolved in `07` §3 — states + MPos/WPos/Bf/FS/Pn/WCO/Ov;
  **`Pn:` emitted only when a limit is active** (live-confirmed); `$10=1` default trims
  fields further. The old `|MPo:…|A:` transcription was wrong.
- Jog with auto Z-probe cycles: `$J=G91Z-50F…` patterns used by the offline UI. **[VENDOR]**

## 6. Settings ($$)

Stock dump (`settings.txt`): standard grbl $0–$132 set; `$3=2` (dirport invert), `$5=1`, `$6=1`
(invert probe/limits), `$21=1`, `$22=1`, `$30=10000`, `$32=0`; `[OPT:VZL,35,254]`.
Persistence mechanism **resolved** → `08_STORAGE_SETTINGS.md` (1 KB FMC page @0x0801E000).

## 7. Rebuild notes

- Keep upstream `gcode.c` semantics; vendor delta is essentially: (a) M7 removed, (b) spindle
  bits wired to an aux output, (c) extra status fields. All three become **config options**
  in the rebuild (laser/air-assist mapping, status format).
- The rebuild's M-code table should support M7 (mist) since upstream does; PA11 behavior
  becomes a user-configurable pin map.