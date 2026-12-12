# 09 — Wireless Controller (ESP32 module)

## 1. Artifact

`Genmitsu_Wireless_Controller_v1.1.1.bin` — **ESP32 firmware image**, not a mainboard
component:

- ESP-IDF **v4.4.4**, Arduino-lib-builder toolchain, build date **2023-04-20**.
- Version banner `v1.1.1`.
- Runs on the ESP32 (Xtensa LX6) — vanilla Ghidra has **no Xtensa backend**; analysis
  will use `esptool image_info`, string extraction, and (if needed) the
  `ghidra-xtensa` processor module.

## 2. System role — **resolved from app-image strings (2025-12-05)**

Not a transparent bridge. The ESP32 runs its **own JSON-RPC control plane** and a GRBL
UART client:

- **Network side:** TCP port **10086** (`.data` @0x30040; also `@async_udp`,
  `ESP32HTTPClient`, Basic-auth strings). AP SSID prefix `Gmt_Grbl_` + MAC suffix
  (`%s%02X%02X%02X` @0x1A80); STA mode with `/wifi_list` scan endpoint; SPIFFS
  (`@/spiffs`), hostname `esp32-<mac>`.
- **Command vocabulary (JSON, observed verbatim at 0x12B8–0x1920):**
  `vs` (version `Genmitsu_v1.1.1`), `ls` (wifi list), `cn`/`rf` (connect/WiFi creds),
  `rs` (run/pause/continue/stop), `hs` (home), `ar`+`ft`+`be`+`po` (file list /
  transfer with progress / begin-execute / progress), `rr` (run record), `ed`/`rp`/`rc`
  (edit/reset/clean?), `fe` (feed?), `ota` (ESP32-side OTA `{"cmd":"ota","rst":"ing"}`),
  `cf` (config file). Filesystem paths: `/done.bin`, `/run_record`, `/pending_*`.
- **Mainboard side:** UART at **115200** (baud table 9600…230400 @0x2754; app config
  word 115200 @0x300BC next to the port constant). It forwards GRBL (`G-code`,
  `$J`, realtime) to the mainboard and renders status strings it recognizes:
  `Idle`, `ALARM`, `Door`, `[PRB`, `[MSG:Reset to continue]`, `[MSG:Check Limits]`,
  `[MSG:Pgm End]`, `Grbl`, `error:9` — i.e. it is a **GRBL protocol client**, same
  wire protocol as the CH340 path.

## 2b. The "shared TX/RX" claim — corrected topology (user board info, 2025-12-06)

- The **sold** wireless unit is standalone-powered and plugs into the board's **USB**
  port — the same CH340→USART1 line the host uses. ⇒ Real sharing is
  **wireless-unit vs host on USART1** (one peer active at a time; the firmware's
  USART1 mode word switches behavior).
- The board carries an **unpopulated header labelled "wifi module"**
  (GND / 3.3V / TX / RX) — the intended onboard-ESP32 footprint, almost certainly the
  3.3 V UART we resolved as **USART3 (PB10/PB11)** with the `CHECK`/`OK` handshake
  (`06` §3b). The offline panel uses the 5 V control header.
- Therefore the vendor's "wireless vs offline controller share TX/RX" claim does not
  hold in the sold configuration (different UARTs); the incompatibility is a firmware
  session/mode limitation, not electrical. Optional 2-minute continuity check
  (wifi header ↔ PB10/11) remains available to confirm.

### 2c. REVISION (2026-12-10 — owner clarification): the USART3 auth is NOT a boot gate — do not implement

Full protocol decoded (`17_SD_FILE_IO_AND_UPLOAD.md` §8): at every boot `main`
runs an **encrypted challenge-response on USART3** (9600) with **no exit on
failure** — `while (iVar5 != 0) iVar5 = FUN_080187E6()` (hello: wait `'C'` →
send `"CHECK"` → expect 0xB0 or `"OK"`) followed by `do {...} while (uVar6 < 4)`
(two cipher challenges `FUN_08018946`/`FUN_08018A28`, LCG keystream
1103515245/+12345, constants `5D 61 48 A6` @`0x0801BAC0` etc.). **RETRACTED by
owner (2026-12-10): this is NOT a boot gate.** The "wifi module" header is not
populated hardware; the board boots and runs jobs fully standalone with no USART3
peer. The decompiled "no-exit gate" is a **Ghidra control-flow artifact** — proof:
`main`'s gate variable `cVar7` decompiles as a local that nothing writes. The
protocol + constants above are kept **for the record only**; **implement NONE of
the USART3/wifi-module path** in the rebuild (no hardware exists, and the secrets
are unusable in clean-room). The sold ESP32 unit docks on **USB** (shares USART1)
and has its **own SD slot** for `ft`/`be`. **Dump-vs-owner caveat (2026-12-10):**
`FUN_080187E6` *can* return 0 (the `"OK"`/`0xB0` success paths), so the decompiled
`while(iVar5!=0)` loop genuinely blocks with no USART3 peer — yet the owner's board
boots standalone. Therefore either the dump ≠ the owner's running image, or
something on the owner's hardware answers USART3 at boot. Unresolved; moot because
the path is not implemented. The owner's 3 control schemes (USB-PC / offline
controller / wireless) are **independent** — the GRBL controller is fully
operational standalone with no wireless module. Data-path conclusion is
unchanged and strengthened: the unit's G-code flows as **plain grbl on USART1**
(ESP32 parses `error:9`/status strings; the USART3 RX ring has **no runtime
consumer** — pointer-alias scan found only the auth functions), and the JSON
vocabulary (`ft`/`be`/`ar`/...) is app↔unit only.

## 3. Remaining open items

- Q6 (hardware): CH340 auto-reset network — unrelated to the ESP32 module; still open.
- Q7 residual: continuity-test the control header ↔ PB10/PB11; confirm the ESP32 module's
  connector is the control header (photo inspection).
- ESP32-side: which GRBL commands does `fe`/`rr` map to (needs Xtensa disasm or a
  sniffer capture; low priority for the rebuild — we define our own protocol).

## 4. Rebuild implications

- open-genmitsu v1: **no wireless support** (upstream GRBL has none; users add ESP32
  bridges externally). If we later add support, define a clean protocol on a **separate**
  UART (USART2) to avoid the vendor's contention design.