# Flashing & Recovery Runbook — GD32F103 3018-ProVer-V2

> Establish a reliable flash/update/recovery loop **before** writing our firmware so
> we never brick the board. Grounded in `docs/spec/01` (bootloader/update) + `00` §3 (flash map).
> **Clean-room:** stock firmware images (backups/dumps) are vendor artifacts — keep them
> **outside** this repo. `.gitignore` already excludes `*.bin`/`*.elf`/`*.hex`.

## Flash map

| Region | Range | Note |
|---|---|---|
| Vendor bootloader | 0x08000000–0x080067FF | SD updater — do not overwrite unless recovery is proven |
| **App slot** | 0x08006800–0x0801DFFF | **96,256 B — our firmware lives here** |
| Settings page | 0x0801E000–0x0801E3FF | vendor 1 KB store (magic 0x0B) |
| Flag word | 0x0801F108 | vendor update flag (optional compat) |
| ROM bootloader | chip ROM (separate) | **cannot be corrupted by flash writes = permanent safety net** |

## Two flash paths

**Path B — ROM bootloader (stm32flash + BOOT0):** recovery / dev / factory. Chip ROM;
entered BOOT0 High + reset (bench soldered wire; CH340 DTR/RTS unconnected ⇒ no
auto-reset); USART1 @ 57600; full flash from 0x08000000. **Always available.**

**Path A — SD update (vendor bootloader):** field / community / product contract.
`firmware.bin` = app region only (bytes `[0x6800:]`), SD root, FAT16/32, exact lowercase
name. SD slot is on the **offline controller** (ribbon → control header). On reset the
vendor bootloader installs it (reset-vector sanity only — **no integrity check**, so our
build side must guarantee correctness), then deletes the file. Self-healing: an
interrupted update retries from SD on next boot.

**Boot verification without a reset button:** the board has no reset button and the
CH340's DTR/RTS are unpopulated (no auto-reset, `docs/spec/00` §7). The bootloader
**jumps to the app immediately after writing**, so the new firmware's boot output
appears on USART1 right away — capture the initial serial traffic after an update as
the boot-verification signal (`usb_probe.py mon`, see step 3 below).

## Brick-avoidance rules

1. **Back up first** (Path B full read) before any write — golden image = exact working state.
2. **Never enable flash protection** (avoid `stm32flash -j`); `-k` (unprotect) is safe.
3. **Do not write the bootloader region** (0x0–0x67FF) unless Path B recovery is proven.
4. **Verify before trusting** — `-v` (verify writes), `-C` (CRC), boot check via `tools/bench/usb_probe.py`.
5. **Keep BOOT0 accessible** throughout — it is the recovery path.
6. Our images: **size ≤ 96,256 B + valid reset vector @ 0x6800** before flashing (build-time check).

## Procedure (backup-first)

```sh
PORT=/dev/cu.usbserial-XXXX   # CH340. Enter ROM bootloader: BOOT0 High, pulse reset, then BOOT0 Low.

# 1. Golden backup (full flash) — save OUTSIDE the repo
stm32flash -b 57600 -r /secure/path/stock_backup.bin $PORT
stm32flash -b 57600 -C $PORT                       # record the CRC
stm32flash -b 57600 -r /tmp/verify.bin $PORT \
  && cmp /secure/path/stock_backup.bin /tmp/verify.bin && echo BACKUP-OK

# 2. Prove Path B write+restore
stm32flash -b 57600 -w /secure/path/stock_backup.bin -v $PORT
# BOOT0 Low + reset -> stock fw must boot:
python3 tools/bench/usb_probe.py probe             # $$ / status respond = alive

# 3. Prove Path A (SD update)  [needs offline controller]
# app-region image = bytes [0x6800:] of the backup -> SD root as firmware.bin (FAT16/32)
# start the capture FIRST (no reset button: boot output = initial traffic after update),
# then insert in panel + reset -> "Update completed" -> bootloader jumps to app:
python3 tools/bench/usb_probe.py mon 60    # expect boot banner / first serial traffic
python3 tools/bench/usb_probe.py probe     # $$ / status respond = alive

# 4. Successive-update stability: repeat step 3 (or Path B app writes) 2–3x.

# 5. Recovery drill (proves the safety net):
stm32flash -b 57600 -S 0x6800:0x2000 -o $PORT      # erase app pages only
# reset -> expect "No System!" / no GRBL reply. Recover via Path A or:
stm32flash -b 57600 -w /secure/path/stock_backup.bin -v $PORT
# reset -> confirm stock boots.

# 6. ONLY THEN flash our firmware (Path A = product contract, Path B = dev iteration).
```

## Bench test checklist

- [ ] Board enumerates (CH340 → /dev/cu.usbserial-*)
- [ ] ROM-bootloader entry reliable (3×)
- [ ] Full backup + CRC + read-back compare → golden image saved outside repo
- [ ] Path B write+verify restores stock → boots
- [ ] Path A SD update installs a test image → boots (if panel available)
- [ ] Boot banner observed on initial serial traffic after Path A update (no reset button; the SD-update jump-to-app is the boot-verification signal)
- [ ] Successive updates stable (3×)
- [ ] Recovery drill: corrupt app → "No System!" → recover → boots
- [ ] Settings survive an SD update (`$$` diff before/after) — closes ledger A17
- [ ] Our image passes build-time check (size ≤ 96,256 B + reset vector @ 0x6800)
