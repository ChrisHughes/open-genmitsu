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