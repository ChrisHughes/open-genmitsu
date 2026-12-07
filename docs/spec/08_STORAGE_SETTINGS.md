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
- RAM mirror: `DAT_08009554`, 0x400 bytes.
- **Magic byte `0x0B` at offset 0.** `FUN_0800947C` copies the page to RAM; if the
  flash byte ≠ 0x0B the RAM copy is cleared to `0xFF` (factory-default state).
- `FUN_080094C4` writes payload bytes into the RAM mirror and appends a
  **running-sum checksum byte**, then calls `FUN_08009420`.
- `FUN_08009420` erases the page and reprograms it halfword-wise, skipping `0xFFFF`
  halfwords (no wear-leveling: same page rewritten on every save).

## 3. Consequences

- Settings **are persisted** — the earlier "app never writes flash" claim is wrong
  (Q1 resolved). The page sits outside the app image (code ends `0x0801AA02`), so
  settings survive SD-card updates.
- `0x0801F108` is a separate **update flag word** (referenced via bootloader pointer
  tables at 0x08003480/0x0800BE0C/0x08014C74/0x08014CDC; currently `0xFFFFFFFF`).

## 4. Rebuild implications

- open-genmitsu defines its **own** layout (clean-room): last 2–8 KB, wear-levelled
  (A/B pages), CRC-32, magic + version byte. Vendor layout is *not* read (interop
  out of scope v1).
- Keep `$0`–`$132` semantics; vendor extensions in `$133+` (see `10` §4.3).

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