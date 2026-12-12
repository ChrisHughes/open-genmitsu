# 17 — SD File I/O, Serial Upload Path & Bootloader Update (Section H)

> Dirty-agent deliverable, 2026-12-10. Sources: `analysis_output/decompiled_all.txt`,
> `callers.txt`, `strings.txt`, direct `struct` reads of `firmware_dump.bin` (base
> `0x08000000`), string extraction from `Genmitsu_Wireless_Controller_v1.1.1.bin`.
> Inline answers with full evidence: `DIRTY_AGENT_QUESTIONS.md` §H (S1–S8 + hygiene).
> This doc is the consolidated reference for the clean rebuild.

## 1. System topology (as resolved by Section H)

| Link | Peripheral | Pins / baud | Role |
|---|---|---|---|
| Host / CH340 | USART1 @`0x40013800` (ISR vec53 → `FUN_080124FA`) | PA9/PA10, 115200 | plain grbl (G-code, `$`, realtime) |
| Wireless unit (sold) | shares USART1 line | — | plain grbl client (see §7) |
| Factory/service header "wifi module" | USART3 @`0x40004800` (ISR vec55 → `FUN_080184F0`) | PB10/PB11, 9600 (config word `0x2580`) | **vestigial auth code — header NOT populated on this board; do NOT implement** (see §8) |
| SD card | SPI2 @`0x40003800` | PB12–15 (owner note O1; slot physically on the panel ribbon) | read-only FatFs in app; bootloader updater |
| Panel LCD/keys | GPIO bit-bang (PC13/14/15, PB4/5, PA12; key byte `0x2000002D`; UI mode byte `0x2000002E`) | — | offline controller UI (modes 0–7) |
| `FUN_0800AD48` peripheral | `0x40012400` + GPIOB | — | **not SD**; single-purpose non-SD peripheral, identity unresolved |

USART2 (vec54) → default handler: inert. TIM2 ISR not installed (stepper = TIM3,
vec44 → `0x0801305D`; tick/e-stop = TIM4, vec45 → `0x08013315`).

**Topology correction (2026-12-10 — owner clarification):** the "wifi module"
header (USART3 / PB10-PB11) is **not populated hardware** on this board. The sold
ESP32 wireless unit is a separate device that docks on **USB** (shares USART1 with
a PC host) and carries its **own SD slot** for `ft`/`be` file transfers. The board
boots and runs jobs fully standalone with no USART3 peer, so the decompiled
"no-exit auth boot gate" (§8) is a **Ghidra control-flow artifact** — proof: the
gate variable `cVar7` is decompiled as a local that nothing writes, so Ghidra
mishandled `main`'s flow here. **The USART3 auth path must NOT be implemented**
(§8). The sold ESP32 v1.1.1 binary shows no conclusive auth support regardless.

## 2. SD hardware & init (`FUN_080157DC`)

Primitives: `FUN_08015692(cmd, arg, crc)` = SD command (`0x40|cmd` + 32-bit arg +
CRC byte, waits ≤32 bytes for response start-bit-clear, returns R1 or 0xFF;
CMD12 gets an extra 0xFF). `FUN_080153D8` = SPI byte; `FUN_08015608(buf,n)` =
SPI read n (sends 0xFF); `FUN_08014648` = SPI byte w/ SR poll (SR@+0x08 bit1
RXNE / bit2 TXE, DR@+0x0C). `FUN_08015544`/`FUN_08015576`/`FUN_080155B8` =
GPIO/CS/busy helpers. SPI init `FUN_080153E4` (config {0x104,2,1,0x200,0x28,0,7},
descriptor-level; register prescale derivation partial).

Sequence:

1. `FUN_08015544` → `FUN_080153E4` (SPI init, low speed).
2. **10 × 0xFF** = ≥80 clocks.
3. **CMD0** (arg 0, CRC 0x95) **×20 retries** until R1 == 0x01.
4. **CMD8** (arg 0x1AA, CRC 0x87):
   - R7 == 1 (SDHC): check voltage-pattern bytes `01 AA`; **CMD55 + ACMD41
     (arg 0x40000000, HCS=1) ×3 attempts**; **CMD58** → OCR **CCS (bit 0x40)**:
     set → type **6 (SDHC/SDXC)**, clear → type **4 (SDSC)**.
   - R7 ≠ 1 (legacy): CMD55 + ACMD41 (arg 0): R1 < 2 → type **2 (SDSC v2)**
     (ACMD41 loop ×3 until R1==0); R1 ≥ 2 → type **1 (MMC)** (**CMD1** loop ×3).
     Then **CMD16 = 0x200 (512)** — legacy path only (SDHC fixed-512 by spec).
5. `FUN_08015576` (CS high) → **`FUN_0801545A` = SPI re-config (data-phase clock
   switch)** → card-type byte stored @**`0x200000BC`**; return 0 = OK, 0xAA = fail.

No CSD capacity math — SDSC/SDHC decided by CMD8+CCS; sector count from MBR/BRB.
Card presence: bootloader `FUN_0800383C`; app mount-state `FUN_080171A0`
(9=invalid path, 3=not mounted, 0=OK). Write-protect: no evidence. CD pin: open
(bench continuity test).

## 3. Filesystem contract

- **Bootloader driver** (0x08003xxx–0x08005xxx, separate from app): FAT12/16/32
  (`FUN_080040A6` fs_type field, 3=FAT32, +0x24 FAT32 offsets; `FUN_08003D5A`
  next cluster, 0xFFFFFFFF=end; FAT12 root `>>4`). Root + subdir traversal ('/'
  in `FUN_080043A4`). **8.3 names, case-insensitive**: `FUN_080043A4` uppercases
  a–z (`-=0x20`) tracking case bits, per-char table validation
  (`FUN_08003BF0(&DAT_08004864,c)`, invalid → error 6), '.' split.
  `FIRMWARE.BIN` == `firmware.bin` — spec `01` §3 "exact lowercase" is WRONG.
- **App FatFs** (0x08015xxx–0x08018xxx): standard port; FAT12/16/32 (exFAT
  unconfirmed); LFN enablement unconfirmed (8.3 builder `FUN_08016BC0` confirmed;
  f_open 64-byte stack work buffer suggests limited _MAX_LFN — partial).
- Max file size: no explicit cap (32-bit sector/cluster math; FAT32 → 4 GiB−1).
  Bench: 35.5 KB firmware.bin updates succeed repeatedly.
- Card-full/write-error: **N/A** — app never writes (§4); bootloader never writes
  SD (only post-flash delete). Bootloader screens: "No firmware.bin!",
  "Delete file error", "No System!".

## 4. App-side file operations (S1) — read-only in practice

**Zero app→bootloader-region calls** (verified: no callee `0x08004000–0x08005FFF`
from caller ≥ `0x08006800`). App inventory:

| Op | Addr | Notes |
|---|---|---|
| f_mount | `FUN_080171CA` | volume table @`DAT_08017230`; main loop: drive 0, 560 B stack FATFS |
| f_open | `FUN_080171F0` | **both call sites mode=1 (FA_READ\|FA_OPEN_EXISTING)** |
| f_read | `FUN_08017376` | |
| f_gets | `FUN_080180A0` | SD-run line source |
| f_write | `FUN_08017542` | **ZERO callers — dead code** (FA_WRITE check → error 7; sector-aligned; cluster alloc `FUN_08016108`) |
| f_close | `FUN_08017808`/`FUN_08017750` | call sites 0x0801053E, 0x080109F2 |
| f_opendir/f_readdir | `FUN_080179CE`/`FUN_08017A40` | browser mode 3; "0:/" @0x2F3A30; 80 entries |
| disk_read | `FUN_0801595E` | CMD17/18 via cmd primitive |
| disk_write | `FUN_080159CE` | CMD24/25+CRC — reachable only via f_write ⇒ dead |
| path parse / dir search / name build | `FUN_08016E3E` / `FUN_08016CFC` / `FUN_08016BC0` | |

No unlink/mkdir/getfree/lseek callers. **The stock app cannot write SD.** The
only SD mutation in the system = bootloader post-flash delete (`FUN_08005502`).

Bootloader FAT ops: mount `FUN_08004A52`, open `FUN_08004A78`, read
`FUN_08004BE4`, close `FUN_0800508C`, unlink `FUN_08005502`, dir match
`FUN_08004258`, path parse `FUN_080043A4`, cluster walk `FUN_080040A6`, card
check `FUN_0800383C`, SD/SPI re-init `FUN_08005C8E`.

## 5. Serial protocol & mode words (S2)

Mode byte `0x2000002E` (RX gate via `DAT_080126A0`), values 0–7:

| Mode | Meaning |
|---|---|
| 0 (boot) | jog — keys/MPG synthesize `$J=G91 …` via `FUN_08019704` → `FUN_080121BA`; serial G-code also processed |
| 1 | menu (`FUN_0800D9CC` → writes 2 or 5) |
| 2 | menu (`FUN_0800DDF0` → can write 3) |
| 3 | file browser |
| 4 | SD run — RX ISR realtime-only |
| 5 | `FUN_0800E390` |
| 6 | file detail ("Ready"/"Enter:Start"/size) |
| 7 | completion ("Engraving completed" + time + Repeat) |

Second gate: `0x2000005D` e-stop latch (TIM4) — when 1, RX accepts only `?`.

RX bytes (`FUN_08012092`, shared by USART1 ISR + SD-run push `FUN_080121BA`):
0x18 → `FUN_0800C59E` safety stop; `!`/`?`/`~` → `FUN_080141B6(8/1/2)` = IRQ-masked
OR into realtime flags `0x20000029`; 0x00–0x7F → 254 B ring @`0x20001C44`
(head `0x2000008D`, tail `0x2000008C`, **overflow = silent drop**); ≥0x80 vendor:
0x84→flag 0x20, 0x85→0x40 only if 0x20 set, 0x90–0x97→`FUN_080145FA(1..0x80)` →
word `0x2000002B` (axis), 0x99–0x9C+→`FUN_0801460A` → word `0x2000002C`.

`$` dispatcher `FUN_080141C6`: grbl-standard `$$ $C $G $X $H $I $J= $N $n=` plus
vendor **`$RST={#,$,*}`** (settings restore `FUN_0801272C(2/1/0xFF)` + event 9 +
`FUN_0800C59E`) and **`$SLP`** (→ realtime flag 0x80 @`0x20000029`).

**No file-transfer mode exists.** No line-prefix/escape/byte interception routes
to a file handler. (`FUN_08019704` = formatter, not an RX component.)

## 6. SD-run mechanism (S4)

Mode-4 block in main loop (`FUN_0800FB9C` region; f_close @0x0801053E/0x080109F2):
per iteration f_gets one line → `FUN_080121BA` pushes bytes one-at-a-time through
`FUN_08012092` → same ring + dispatch as serial (parser `FUN_08009584`, `$`
dispatcher, error gate `(*0x2000058C & 0x21) == 0`).

- Flow control: none explicit; ring overflow = silent drop (practically never:
  loop drains ring each iteration, pushes one line).
- Realtime honored mid-run (mode-4 ISR = realtime-only).
- Bad line → "error:N" (`FUN_0801130E`), **run continues** (parser return
  ignored); alarm/lockout → subsequent lines "error:9", file still read to EOF.
- EOF (len 0, key != '\b') → mode 7.
- **File NOT deleted/renamed after run** (only f_close).

Parity baseline for `$RUN`: line-by-line f_gets → ring/dispatch, no
backpressure, continue-on-error, no delete.

## 7. ESP32 wireless controller (S3)

`ft`/`be`/`ar`/`po`/`rs`/`hs`/`rr`/`fe`/`cf`/`ed`/`rp`/`rc`/`lgo`/`lgf`/`vs`/`ls`/
`cn`/`rf`/`ota` = **app↔ESP32 JSON-RPC over WiFi (TCP 10086)** — not the
mainboard wire. Mainboard side = **plain grbl on USART1** (ESP32 binary parses
`Idle`/`ALARM`/`Door`/`[PRB`/`[MSG:*]`/`error:9` → grbl client).

- `ft` = app→unit upload to **the unit's own SD slot** (owner-confirmed 2026-12-10; supersedes the earlier SPIFFS `/pending_*` reading) (`{"cmd":"ft","prog":N}` →
  `{"cmd":"ft","rst":"success"}`; base64 payloads).
- `be` = unit streams stored file as plain G-code + realtime (`{"cmd":"be",
  "fname":…,"progress":…}`; `{"cmd":"be","warn":"pc_con"}` if host detected;
  `{"cmd":"be","rst":"success"}`).
- `ar` = list **unit's own storage** (`{"cmd":"ar","file_list":[{"fname":…},…]}`);
  `rr` `"rst":"no_sd"` = no file in unit storage (app "SD card" UI = controller
  storage; mainboard has no file-list handler — proven).
- `rs` = run/pause/continue/stop (→ realtime `!`/`~`/`?`); `hs` = home (`$H`).

## 8. USART3 factory authentication (S3 — new finding)

USART3 (PB10/PB11, 9600; ISR vec55 → `FUN_080184F0` → router `FUN_080184CC` →
32 B ring @`0x20003948`, count `0x200000F0` wraps 0x20, last-char `0x200000F1`;
TX `FUN_08018652` → `FUN_080091CC(base,c)` = DR write). Runs **every boot** in
`main` (`FUN_0800BAE4`), **no exit on failure**:

1. `FUN_0801852A(0x2580)` init; `FUN_0801860E` fetches 8 B key material
   (`FUN_080185CE` → `0x200000E0..E7`); 30× `FUN_0801862C` keystream warmup —
   LCG `x = x·1103515245 + 12345` (`FUN_08018CF4`; state @`0x200000F8`;
   multiplier @`0x08018D14` = 0x41C64E6D), output >>1 → rotating 16 B buffer
   @`0x20003968`.
2. **Infinite retry** `FUN_080187E6()`: wait peer `'C'` (send NUL meanwhile;
   timeout 0x800 → 1) → pre-write 0xC0 sentinel → send `"CHECK"` (delay-100/char)
   → response: **0xB0 = success (0)**; NUL-then-`"OK"` = success (3) after
   `FUN_08018C68` (8-round verify, tags 0x20+5i, 40 B key blob @`0x0801BAEC`
   via `FUN_08018B5E`); else 4/3.
3. **Retry until 4 successes**: `FUN_08018946(0x25,4,0xEF,0xA6,0x3C,0x28,0x56)`
   (cipher tag 0xA0; wait `'C'`; receive ≥11 B; decrypt; compare 8 B vs flash
   constant `5D 61 48 A6` @`0x0801BAC0` + key bytes @`0x200000E0`) and
   `FUN_08018A28(0x26,4)` (tag 0xA1; constants `3C 5D 20 5F CC`; success →
   **5-byte session token** from response[0xB..0xF] → `0x200000F2`). Failure →
   `FUN_0800BAD8(10)` (semantics unresolved).
4. Cipher: `FUN_08018660` key schedule (8 B in → 16 B block; nibble split
   >>4/&0xF; 16 rounds); `FUN_08018770` round function (alternating add/sub with
   key; key-nibble-driven index swaps). Constants: hello path-B key
   `EE 5D 3C 1F A6 3C 28 56`; blob `6E 83 F9 A2 29 15 44 4E` @`0x0801BB1C`;
   40 B blobs @`0x0801BAC4`/`0x0801BAEC` (differ one word: `14 00 16 00` vs
   `20 4E 16 00`).

**Rebuild guidance (REVISED 2026-12-10 — owner clarification): USART3 auth = DO
NOT IMPLEMENT.** The "wifi module" header is not populated hardware; the ESP32 unit
docks on **USB** (PC-identical protocol) and has its own SD slot. The board boots
and runs fully standalone with no USART3 peer, so the "no-exit boot gate" above is
a **Ghidra control-flow artifact** (the gate variable `cVar7` is mis-scoped as a
local nothing writes), not a real requirement. The protocol + constants are kept
**for the record only** — they rely on disassembled secrets and there is no
hardware to talk to, so they are explicitly out of scope for the clean-room
rebuild. The boot-screen strings ("SYSTEM / encryption / authentication / failed",
"E Firmware version error / …") are vestigial vendor-factory text; version-compare
float constants 2380.0/2320.0 @`DAT_0800BF24/BF28` = `0x4514C000`/`0x45108000`
(semantics partial, not needed for rebuild).

## 9. Bootloader update flow (S5 + hygiene)

`FUN_0800226C` (updater), every boot:

1. Init: `FUN_08002810`, `FUN_08002EDC`, `FUN_08005C8E` (SD/SPI re-init),
   `FUN_0800383C` (card check), `FUN_08004A52(0, DAT_08002638)` (mount),
   display clear; "Load Data!" screen conditional on `FUN_0800224C` flag
   (0x1F108 path — separate from the SD check, which is unconditional).
2. Open-probe `FUN_08004A78(DAT_08002660, "firmware.bin", 1)`; result →
   `*0x20000028`; close `FUN_0800508C`. Fail → §9.4 (app validation).
3. Found → "SYSTEM UPDATE" / "Checking SD card..." / "SD card Connected!" /
   "Finding firmware.bin..." / "firmware.bin OK." / "Start updating firmware..." /
   size read from `*(uint*)(FIL+0xC)` / "Firmware size:" + 7-digit number /
   progress step = ceil(size/100) / **`disableIRQ` for the whole loop** /
   per chunk: `FUN_08004BE4(FIL, buf@0x200004B8, 0x100, &nread)` →
   `FUN_0800277C(0x08006800 + n*0x100, buf, 256)` → progress bar + delay(0x14)
   until nread==0 (EOF) / progress 100 / "Update completed" / close / delay(500) /
   **delete `FUN_08005502("firmware.bin")`** ("Delete file completed"/"…error") /
   delay(10) / `enableIRQ`.
4. Not found (or after update): validate `(*(uint*)(0x08006804) & 0xFF000000) ==
   0x08000000` (reset-vector top byte) → `FUN_080027DE(0x08006800)` jump to app;
   else "No System!" red + delay(1000) → loop back to probe.

**Hygiene resolution:** streamer 3rd arg is **bytes** (`DAT_08002714>>0x13` =
0x08006800>>19 = 256); halfword index resets per call; 2 KB buffer @`0x200005B8`
flushes at 0x400 halfwords — never reached with 128-halfword calls; each call
ends in partial flush `FUN_080029F2(dest, buf, 128)`. dest always 256 B-aligned
→ `uVar4 ∈ {0,128,256,384}`, `uVar1 = min(128, 512−uVar4) = 128` → **never
crosses a 1 KB page → multi-page continuation (param_1 drift + skip) is DEAD
CODE**. Bench 35.5 KB successes consistent. Keep "single-page writes" as
rebuild guidance, not as a stock constraint.

**S5 resolution:** spec `07` §6 is WRONG. App's only AIRCR writer `FUN_08006B08`
(`*0xE000ED0C = 0x05FA0000 | param`; literals @`0x08006BD0` = VECTKEY,
`0x08006BD4` = AIRCR) called 3×: main @0x0800BAFA → 0x500; `FUN_08013478`
@0x080134C4 → 0x300; `FUN_0800B780` @0x0800B78A → 0x300. **No SYSRESETREQ/
VECTRESET ever set.** No IWDG/WWDG refs. No 0x1F108 app writes. Bootloader
always-probe explains O2 entirely.

## 10. Design path: upload firmware.bin → SD → reboot → flash

Stock has **no** app-initiated update/reset (§9). Our flow is a clean extension:

1. Host uploads `firmware.bin` over the serial-SD-upload bench feature
   (clean-repo design; no stock wire protocol to match — §5/S8).
2. App writes it to **SD root** (our rebuild adds f_write — stock app's is dead).
3. App triggers **NVIC_SystemReset** (our rebuild adds it — stock never resets;
   single AIRCR write `0x05FA0004`, or clean NVIC reset).
4. Stock bootloader (unmodified) probes SD root on boot, finds `firmware.bin`
   (case-insensitive 8.3), streams 256 B chunks to `0x08006800` with IRQs off,
   validates reset vector, **deletes the file**, jumps to the new app.

Expectations: file vanishes after success; tolerate absence on later boots;
image = app region only (bytes `[0x6800:]`), FAT12/16/32, root, 8.3 name.

## 11. Open bench items

1. ~~**USART3 peer identity**~~ **RESOLVED 2026-12-10 (owner):** the "wifi module"
   header is not populated hardware; the ESP32 unit docks on USB and has its own SD
   slot; the board boots standalone with no USART3 peer ⇒ the decompiled auth
   "boot gate" is a Ghidra artifact, not a requirement. **No bench item; do NOT
   implement the auth path (§8).**
2. **Card-detect pin**: continuity test panel-slot ribbon (CD line present?).
3. **`FUN_0800BAD8(10)`** semantics (auth-failure handler) — minor.
4. **`0x40012400` peripheral identity** (`FUN_0800AD48`) — candidate: panel/display
   interface; not SD.
5. **App FatFs LFN enablement** — partial; affects long-filename display parity.
6. **`FUN_0801570A`** (cmd10 + 16 B read) caller — partial; CID-like.