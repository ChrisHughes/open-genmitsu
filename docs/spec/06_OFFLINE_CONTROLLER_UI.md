# 06 — Offline Controller UI (vendor panel)

> The 3018-ProVer-V2 ships without a screen; the "offline controller" is an optional
> handheld panel that the **mainboard firmware serves** over the control header.
> This spec documents the vendor UI *server* side; the panel hardware itself is out of
> scope (see `09_WIRELESS_CONTROLLER.md` for the WiFi alternative).

## 1. Evidence of the UI feature set

All from `strings.txt` in the stock image **[VENDOR]**:

- Main menu: `MENU`, `SETTINGS`, `SYSTEM UPDATE`, `Zero>`, `XY`, `XYZ`, `Probe Tool Height`,
  `Z Rise Height`, `JOG Feed`, `Spindle RPM`.
- Flows: `Find firmware.bin...`, `Start updating firmware...`, `Updating...`,
  `Update success!`, `Update failed!` (SD updater invoked from panel).
- State server strings: positions, overrides, alarm text.

## 1b. Current UI inventory (string-derived, 2025-12-06)

- **Persistent status banner** — six fixed fields @0x0800B590–C8:
  `ALARM`, `HOLD`, `JOG`, `CHECK`, `DOOR`, `SLEEP` (state indicators, always visible).
- **Menu / actions:** `MENU`, `Jog Step:`, `Probe`, `Home`, `Zero>XY`, `Zero>XYZ`,
  `Start project`, `JOG Feed:`, `Spindle RPM:`, `Probe Feed:`, `Probe Tool Height:`,
  `Z Rise Height:`, `SYSTEM UPDATE`, `Enter:Start`.
- **Overlays / error states:** `Check Estop!`, `CHECK LIM!`, `Check Door`, `Sleeping`,
  `'$H'|'$X' to unlock`, `Caution: Unlocked`, `ALARM:`, `[MSG:*]` family
  (`Reset to continue`, `Check Limits`, `Pgm End`), SD-update flow strings
  (`SYSTEM UPDATE`, `Checking SD card...`, `Finding firmware.bin...`, `No firmware bin!`,
  `Start updating firmware...`, `Firmware size:`, `Update completed`).
- **Implied screen flow:** main menu → {jog w/ step select, home, zero XY/XYZ, probe
  wizard (tool height + Z rise + probe feed), spindle RPM, jog feed, start project (SD
  run), system update}; banner + overlays layer on top. Keypad matrix unknown (panel
  hardware not analyzed) — keys TBD.

## 1c. Captured screens (user photos, `genmitsu/screens/`)

`main_menu.png`, `main_menu - alarm.png`, `machine_control.png`, `settings.png`,
`sd_file_list.png`, `start_job_from_sd.png` — six screens covering menu, alarm state,
jog/motion control, settings editor, SD file browser, job start. Display: **128×160
color TFT, likely ST7735 over SPI** (user board trace). Driver-library identification
pending (visual traits or firmware init-sequence mining).

## 3c. Transport correction (user board trace, 2025-12-06)

The panel is **not** (only) a UART peer: it hangs on an **HC245 octal-transceiver bus**
gated by **PA6 (OE)** with **PA7** as data line A1; the ribbon carries the TFT
(ST7735 128×160 SPI) + buttons. USART3 (9600, `CHECK`/`OK` handshake) is therefore
re-attributed to the **unpopulated "wifi module" header** (onboard-ESP32 footprint) —
unconfirmed, continuity check optional. The HC245's remaining data lines (LCD SCK/
MOSI/CS/DC + key matrix) are unmapped — probe round pending.

Addendum (2025-12-06): the app's only hardware-SPI users are **SPI2 = SD card**
(`FUN_080153E4/1545A/154D0`, clock-mode variants). **SPI1 appears only in the
bootloader** (`FUN_0800110C`) — likely the bootloader's own text-LCD init. ⇒ the app
drives the panel TFT **bit-banged over the HC245 GPIO bus**, i.e. a vendor-custom
driver, not a stock open-source display library. Rebuild: pin a permissive ST7735
driver (TFT_eSPI / Adafruit class) + font pack instead; stock-library identification
is a nice-to-have only (visual traits pending from operator).

## 2. Architecture — **CORRECTED (2026-12-10): the panel is GPIO/bit-bang, NOT a UART terminal**

- ~~"dumb terminal" + `FUN_0800F6F6` parses inbound panel packets~~ **PHANTOM /
  WRONG.** `FUN_0800F6F6` does not exist in the firmware, and there is no inbound
  panel-packet parser. The offline panel is driven **directly by the mainboard over
  GPIO / a bit-banged bus** (HC245 transceiver + ST7735-class display IC), not as a
  serial terminal.
- The real UI processor is `FUN_0800FB9C` (main-loop UI dispatcher): it reads the
  key byte from `*0x…E03C` (current) vs `*…E040` (prev, edge detect), keeps the UI
  mode word, and calls the per-mode handlers `FUN_0800D9CC` (mode 1),
  `FUN_0800DDF0` (mode 2), `FUN_0800E390` (mode 5 jog). `FUN_0800F49A` = machine-status
  → `[MSG:*]`/banner printer; `FUN_0800F946` = state applier. See
  `18_OFFLINE_PANEL_LCD_AND_KEYS.md` for the full map.
- Jog/probe/spindle commands are translated into standard GRBL calls (`$J` jog via
  `FUN_08019704` formatter → `FUN_080121BA` push, probe cycle, spindle speed) rather
  than a parallel motion stack.

## 3. Transport — **USART3 resolved (2025-12-05)**

- **USART3 @0x40004800, PB10=TX / PB11=RX**, init `FUN_0801852A` (clocks, CR1 TE,
  RXNEIE, NVIC IRQ 39). RX ISR `FUN_080184F0` → 32-byte ring (`FUN_080184CC`);
  ring drained by the event processor (`FUN_0800F49A` family).
- USART2: table entry only, never initialized ⇒ inert (prior claim correct).
- The "shared TX/RX" confusion is resolved: the panel has a **dedicated second UART**,
  not a share of USART1. (Wireless controller claim re-checked in `09`/Q7.)
- Baud: **9600** — main (`FUN_0800BAE4`) calls `FUN_0801852A(0x2580)` (0x2580 = 9600),
  confirmed 2025-12-06; handshake `FUN_080187E6` retried in a loop until success.

## 3b. USART3 link handshake (`FUN_080187E6`, decoded 2025-12-06)

On link setup the mainboard, over USART3:

1. resets the RX ring; waits (≤0x800 polls) for byte **`C`** from the peer;
2. transmits **`CHECK`**; waits for a peer byte;
3. if the peer's first byte == `0xB0` → success path; otherwise transmits an 8-byte
   payload (`FUN_08018660` blob) and waits for **`O` / `OK`**;
4. returns 0 on `OK`, else 1–4 (timeouts / bad first byte).

Interpretation **[VENDOR]**: a startup/link-establishment handshake between the
mainboard and the panel (or wireless module). Payload/`0xB0` semantics **[TBD]** —
only needed for vendor-panel interop, out of scope v1.

## 4. Rebuild plan

- Upstream GRBL has **no** panel server; the open-genmitsu rebuild adds a clean-room
  protocol server implementing only the *behavioral* contract (menus, jog, probe,
  update trigger), not the vendor byte format (unless interop with an existing panel is
  desired — out of scope v1).