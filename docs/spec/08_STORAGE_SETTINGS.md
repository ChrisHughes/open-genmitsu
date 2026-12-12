# 08 — Storage & Settings Persistence — **RESOLVED** (2025-12-05 extraction pass)

> Evidence: `analysis_output/decompiled_all.txt` (FUN_080071xx–080094xx),
> `analysis_output/xrefs_periph.txt` (FMC 0x40022000 refs from app region),
> `analysis_output/literals.txt`, raw-dump scan of `firmware_dump.bin`.

## 1. Mechanism [VENDOR]

The app carries its **own FMC flash driver**, separate from the bootloader's:

| Fn | Role | Evidence |
|---|---|---|
| `FUN_0800718E` | FMC unlock (KEY regs @ `0x40022000+4/+8`) | xrefs 0x40022000 |
| `FUN_080071C2` | status poll (SR bits → 1 busy / 2 / 3 / 4 ready) | decompiled |
| `FUN_080071F2` | poll-with-timeout → 4 OK / 5 timeout | decompiled |
| `FUN_08007218` | **sector erase** | decompiled |
| `FUN_0800741A` | **halfword program** | decompiled |
| `FUN_0800745A`, `FUN_08007582`, `FUN_0800761E` | multi-word program / erase+program sequences | decompiled |

## 2. Storage layout [VENDOR]

- Flash base **`0x0801E000`**, size **1 KB** — pointer stored in `DAT_08009550`
  (verified by scanning `.data` in the dump; region is 78 % erased w/ sparse data,
  i.e. a *live* page).
- RAM mirror: `DAT_08009554` → **`0x20000108`**, 0x400 bytes (full page copy).
- **Magic byte `0x0B` at offset 0.** `FUN_0800947C` copies the page to RAM; if the
  flash byte ≠ 0x0B the RAM copy is cleared to `0xFF` (factory-default state).
- **Main block = offset 1, 108 bytes** — a copy of the runtime **config struct @
  `0x20001DC4`** (copy-source pointer literal `DAT_08012B04`). mirror[i] ↔
  struct[i−1].
- **Checksum = saturating "sticky non-zero" accumulator** at mirror[109] (page
  offset 110) — **NOT a running byte sum**: `c = 0; for each block byte b:
  c = b + (c != 0)`. Verified empirically: computed `0x1` matches the stored value
  on the live page. (`FUN_080094C4` appends it, then calls `FUN_08009420`.)
- Extra blocks at offsets **512 / 768 / 900** (spares).
- `FUN_08009420` erases the page and reprograms it halfword-wise, skipping `0xFFFF`
  halfwords (no wear-leveling: same page rewritten on every save).
- **Save triggers:** `$` commands only — dispatcher `FUN_080141C6`, parser
  `FUN_08009584`, saver cluster `FUN_080126C0 / 6E2 / 6F4 / 716`. No periodic or
  sleep-triggered save found.
- **No version / struct-size byte** in the 108-byte block (magic + checksum only);
  mismatch → defaults, no migration path.

## 2b. Byte→$ map [VENDOR — not grbl `settings_t`]

Decoded from the `$$` printer `FUN_080113D8` + live flash reads (@0x1E001+).
Config struct @ `0x20001DC4`; page offset = struct offset + 1. Axis block values
are **pre-scaled IEEE-754 floats**:

| setting | struct off | type | live value |
|---|---|---|---|
| $100-102 | 0x00/04/08 | float steps/mm | 800.0 |
| $110-112 | 0x0C/10/14 | float mm/min | 2000.0 |
| $120-122 | 0x18/1C/20 | float ×3600 (mm/s²) | 180000.0 (displays 50) |
| $130-132 | 0x24/28/2C | float, sign-flipped (max travel) | −300/−200/−80 (displays +) |
| $0 | 0x30 | u8 step pulse µs | 10 |
| $2 / $3 | 0x32 / 0x34 | u16 step/dir invert masks | 0 / 2 |
| $1 | 0x36 | u8 idle delay ms | 25 |
| $10 | 0x37 | u8 report mask | **1** |
| $11 / $12 | 0x38 / 0x3C | u32 junction dev / arc tol | 0.010 / 0.002 |
| $30 / $31 | 0x40 / 0x44 | u32 max/min RPM | 10000 / 0 |
| flags | 0x48 | bit0=$13 bit1=$32 bit2=$4 bit3=$21 bit4=$22 bit5=$20 bit6=$5 bit7=$6 | 0xD8 |
| $23 | 0x4A | u16 homing dir invert | 3 |
| $24 / $25 | 0x4C / 0x50 | u32 homing feed / seek | 100 / 500 |
| $26 | 0x54 | u16 homing debounce | 250 |
| $27 | 0x58 | u32 homing pull-off | 2.0 |

**`$4`/`$5`/`$6` match grbl 1.1h natively — NOT a vendor rename.** (The earlier
"vendor-renamed vs grbl 1.1" claim was a misread against an old grbl; in the 1.1
series — incl. our pinned 1.1h — the meanings are already as follows, verified
against `grbl/grbl/settings.c` cases 4/5/6 + `settings.h` bits 2/6/7, and the
vendor flag byte is bit-identical: bit2=$4, bit6=$5, bit7=$6.)
`$4` = **step-enable invert**, `$5` = **limit-pin invert**, `$6` = **probe-pin
invert**. The rodata names @0x080114E0/F8/0x08011510 ("stepenable invert",
"lims pin invert", "probe pin invert") corroborate grbl's own help strings.
Consequence: keeping grbl's `settings.c` verbatim (D-2) yields the correct
`$4/$5/$6` for free; grbl's native `$4` consumer (`st_wake_up()`, `stepper.c:227`
→ `STEPPERS_DISABLE_PORT/BIT`) maps onto PA15 with no remap. See Q11/Q18/Q19.

## 3. Consequences

- Settings **are persisted** — the earlier "app never writes flash" claim is wrong
  (Q1 resolved). The page sits outside the app image (code ends `0x0801AA02`), so
  settings survive SD-card updates.
- `0x0801F108` is a separate **update flag word** (referenced via bootloader pointer
  tables at 0x08003480/0x0800BE0C/0x08014C74/0x08014CDC; currently `0xFFFFFFFF`).
  **CLARIFICATION (dirty agent 2026-12-10, per Section A + §H/S5):** resolved as
  **bootloader-only** — no app-side code writes it, and the app has no reset path
  that could use it (the app's only AIRCR writer never sets SYSRESETREQ/VECTRESET).
  The two app-region addresses listed above (0x08014C74/0x08014CDC) are not
  corroborated as 0x1F108 references by Section A and should be re-verified; treat
  the flag as bootloader-internal ("Load Data!" screen path via `FUN_0800224C`).
  The spec-01 "RAM 0x2000002C alias" hypothesis remains **unsupported**
  (0x2000002C = realtime detail-flag byte 3). Rebuild may leave the word erased
  unless bootloader-compat testing requires it.

## 4. Rebuild implications — DECIDED: behavioral parity (Option B), 2026-12-07

- **Serialization = grbl's own `settings.c`/`eeprom.c` logic** (D-2, unmodified
  library), adapted to a single GD32 flash page. Flash byte-layout is
  grbl-shaped, NOT byte-identical to the vendor page — byte-level interop is out
  of scope v1; behavioral parity (`$$` values, persistence, SD-update survival) is
  the target.
- **Rationale (owner directive):** match stock behavior exactly before customizing;
  no byte-interop requirement. The earlier A/B wear-levelling proposal was an
  unrequired "improvement" (stock does no wear-leveling; settings write only on
  `$` commands) — **dropped**.
- **Flash placement:** one page at **`0x0801E000`** (1 KB), reusing the vendor's
  settings page address. Our image (0x6800–0x1DFFF) ends before 0x1E000, so it
  never touches the page ⇒ **settings survive SD updates by design** (A17).
  Vendor `firmware.bin` (ends 0x1E400) *could* clobber the page on a stock-bin
  update — a stock→stock quirk, not our concern.
- **`$133+` extensions** (AIRASSIST_MODE etc.) ride grbl's settings space (D-2); the
  vendor used none of them (spec 08 §5).
- **Machine defaults baked into the board profile** (owner directive, 2026-12-07):
  the `3018_prover_v2` default block adopts the vendor live values (`$$`, §5/§6):
  `$3=2`, `$5=1`, `$6=1`, `$10=1`, `$21=1`, `$22=1`, `$23=3` (shipped as **`$23=7`**
  — corrected homing; see spec 07 / decision log), `$24=100`, `$27=2.0`, `$30=10000`,
  `$100-102=800`, `$110-112=2000`, `$120-122=50`, `$130-132=300/200/80`. Implemented
  as a board-profile default-override of grbl's `DEFAULT_*` (defaults.h is
  `config.h`-guarded, so a board block can supply these without editing the
  unmodified submodule).
- **Migration note for end users (owner directive):** flash bytes differ from stock
  ⇒ the stock settings page is not read. **Users must `$$`-dump their settings
  before migrating** and re-enter them (or rely on the baked board defaults).

## 5. Live settings snapshot (2025-12-06, `$$` over USB serial)

```
$0=10 $1=25 $2=0 $3=2 $4=0 $5=1 $6=1 $10=1 $11=0.010 $12=0.002 $13=0
$20=0 $21=1 $22=1 $23=3 $24=100 $25=500 $26=250 $27=2.000
$30=10000 $31=0 $32=0
$100-102=800  $110-112=2000  $120-122=50  $130-132=300/200/80
```

Observations [LIVE]:

- **No `$133+` settings exist** — the vendor did not use the free setting space; panel
  behavior is not settings-driven.
- Vendor deviations from upstream defaults: `$3=2` (dir invert), `$5=1` (limit invert),
  `$6=1` (probe invert), `$10=1` (serial-only status reports — explains the reduced
  status fields), `$21/$22=1`, `$23=3`.
- Vendor help-text typos confirmed live: "max rata", "x aixs" — useful fingerprint.
- Settings persisted across the session's `$X` (page survives; see §1–3).

## 6. Vendor defaults vs upstream GENERIC (live `$$` vs `grbl/grbl/defaults.h`)

| $ | Vendor live | Upstream GENERIC | Deviation |
|---|---|---|---|
| 3 | 2 | 0 | dir invert X+Y |
| 5 | 1 | 0 | limit pins inverted (NC switches) |
| 6 | 1 | 0 | probe inverted |
| 21 | 1 | 0 | hard limits ON |
| 22 | 1 | 0 | homing ON |
| 23 | 3 | 0 | homing dir X+, Y+ |
| 24 | 100 | 25 | homing feed |
| 27 | 2.0 | 1.0 | homing pull-off |
| 30 | 10000 | 1000 | max spindle rpm |
| 100–102 | 800 | 250 | steps/mm |
| 110–112 | 2000 | 500 | max rate mm/min |
| 120–122 | 50 | 10 | acceleration mm/s² |
| 130–132 | 300/200/80 | 200/200/200 | max travel |

Identical to upstream: `$0,1,2,4,10,11,12,13,20,25,26,31,32`. Rebuild board profile
should adopt the vendor values as the `3018_prover_v2` default block.