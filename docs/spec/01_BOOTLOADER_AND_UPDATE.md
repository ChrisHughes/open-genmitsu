# 01 — Bootloader & Update Mechanism

> Region `0x08000000–0x080067FF` (**[VENDOR]** — not part of upstream GRBL). The rebuild
> must provide an equivalent or better bootloader; this spec defines the *required
> behavior* observed in the stock unit.

## 1. Reset & init

- Vector table #1: SP=`0x20002F48`, reset=`0x08000151`.
- `0x08000150` reset → `FUN_08000254`: RCC/PLL init, flash latency, **VTOR=0x08000000**.
- Trampoline `0x08000131`: sets SP, calls `FUN_08005E88` (runtime init), then **unconditionally**
  enters the updater `FUN_0800226C` on every boot.

## 2. SD updater (`FUN_0800226C`)

1. Open/read SD via the on-board FAT/SD driver (bootloader region):
   | Addr | Role |
   |---|---|
   | `0x08004A78` | SD file open/search (root dir, exact name `firmware.bin`) |
   | `0x08004BE4` | SD file read (256-byte chunks) |
   | `0x0800508C` / `0x08005502` | file close / delete |
2. **Found** → stream chunks to `0x08006800 + n*0x100` via `FUN_0800277C` → `FUN_080029F2`:
   - FMC: unlock `FUN_0800046E`, sector erase `FUN_080004F8`, halfword program `FUN_080029AA`,
     lock `FUN_08000486`; IRQs disabled during write; length param in **bytes** at the
     `FUN_0800277C` boundary (halfwords internally). ~~Multi-page continuation path is
     buggy~~ **CORRECTION (dirty agent 2026-12-10): the multi-page continuation path is
     DEAD CODE in the vendor flow** — the updater always passes 256 B chunks to
     256 B-aligned destinations, so `FUN_080029F2` never crosses a 1 KB page
     (`uVar1 = min(128, 512−uVar4) = 128` always). The param_1-drift/skip quirk is real
     code but unreachable; bench 35.5 KB successes are consistent. Keep "single-page
     writes" as rebuild guidance only. Evidence: `17_SD_FILE_IO_AND_UPLOAD.md` §9.
   - Verify: word@`0x08006804` top byte == `0x08` **only** (no CRC/size/signature).
   - `FUN_080027DE`: check word@`0x6800` & 0x2FFE0000 == 0x20000000, set MSP, jump to app.
   - Delete `firmware.bin` from SD; report "Update completed".
3. **Not found** → validate app (reset vector) → jump, else LCD `No System!` error loop.

## 3. Update image contract (rebuild must honor or supersede)

- `firmware.bin` = **app region only** (bytes `[0x6800:]`), FAT12/16/32, SD root.
  ~~exact lowercase name~~ **CORRECTION (dirty agent 2026-12-10): the name match is
  8.3 and CASE-INSENSITIVE** — `FUN_080043A4` uppercases a–z while tracking case
  bits; `FIRMWARE.BIN`/`Firmware.Bin`/`firmware.bin` all match. "Lowercase" was
  convention, not enforcement. Stock image size 97,280 B (covers `0x6800–0x1E400`).
- SD slot exists only on the Offline Controller; mainboard has none.
- Self-healing: bootloader never overwritten; interrupted update retries from SD next boot.

## 4. Recovery

- Factory ROM bootloader (chip ROM, not in dump) over USART1, stm32flash-compatible ISP;
  entered via BOOT0+reset (bench: soldered wire — see photo). Writes from `0x08000000`.

## 5. Rebuild requirements / improvement targets

- **[REQUIRED]** Keep an SD auto-update path compatible with the contract above (community
  trust + recovery story), but **add** integrity: image CRC32 + size check before erase,
  and keep a golden-copy/fallback region if flash budget allows.
- **[REQUIRED]** Add a software path into the factory ROM bootloader (`$B`-style hook:
  disable IRQs → reset RCC to HSI defaults → MSP/PC from system-memory vector). Blocked on
  nailing the GD32F103 system-memory address (spare-board test). Prior art: `ota/` and
  `make_patch3.py` in this folder.
- **[RESOLVED 2025-12-06]** CH340 DTR#/RTS# are **not connected** (board inspection) ⇒ no
  auto-reset; bootloader entry = BOOT0 wire or SD path. The `$B`-style hook remains
  valuable for our own bootloader (G5 USB-update).
- **[RESOLVED 2025-12-06]** Settings persist in the app's 1 KB FMC page @0x0801E000
  (`08_STORAGE_SETTINGS.md`); they survive power cycles and SD updates.

## 6. Updater verification & SD-compat contract (2025-12-06)

- The vendor updater (`FUN_0800226C`) streams **any** `firmware.bin` at SD root in 0x100
  chunks with a progress bar and deletes it after "Update completed" — **no crypto or
  signature check in the updater loop** (only file presence; reset-vector sanity at jump).
- The strict version/encryption gate lives in the **app** (`EFirmware version error`,
  `SYSTEM encryption authentication failed`, `00` §7) and is replaced by our image, so
  existing units can accept our SD builds as long as the **placement contract** holds:
  filename `firmware.bin` at SD root, app binary at `0x08006800`, valid reset vector.
- Bootloader also reads a flag word at boot (`FUN_0800224C`, "Load Data" path; flag @
  0x1F108 / RAM 0x2000002C alias) — preserve as optional compat detail.