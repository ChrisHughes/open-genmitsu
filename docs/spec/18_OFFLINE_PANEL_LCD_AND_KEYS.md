# 18 — Offline Panel: LCD Display, Keystrokes & UI State Machine

> Dirty-agent deliverable, 2026-12-10. Purpose: hand the clean-room agent a
> complete, address-cited map of how the stock firmware drives the offline
> controller's **LCD** and **keypad**, so it can build a small UI for our machine.
> Sources: `analysis_output/decompiled_all.txt`, `callers.txt`, `strings.txt`,
> owner board photos (`genmitsu/screens/`), owner hardware notes.
>
> **Scope note:** this is the *offline controller* panel only. It is **one of three
> independent control schemes** (owner, 2026-12-10): (1) USB → PC, (2) this offline
> controller, (3) the wireless (ESP32) module — the wireless unit is a separate
> device that docks on **USB** and has its own SD slot (see `09`, `17` §7). The GRBL
> controller is fully operational standalone with no panel and no wireless module.
> Nothing in this doc depends on the USART3/wifi-module path (see §6 and `17` §8).

## 0. TL;DR for the clean agent

- **Display:** 128×160 color TFT — **Sitronix ST7735S COG** on hd17012c14 glass
  (owner 2026-12-10, §1.1; datasheet `ST7735S.pdf`). Driven by a **bit-banged
  GPIO/SPI bus** over a **dual-HC245 ribbon bus shared with the SD card + speaker**
  (§1.1). The init sequence + drawing pipeline decoded below (§2) are **valid**
  (ST7735S matches the `0xB1–0xB4/0xC0/0x36/0x3A/0x29/0x2C` stream).
  **Bare-metal minimalist (owner): hand-rolled driver — no TFT_eSPI / Adafruit_GFX**
  (preserve flash for features); do not replicate the vendor's byte-level driver.
- **Keys:** a small set of physical keys produces **ASCII control codes**
  `0x08` (back/prev), `0x09` (enter/select), `0x0A` (next/down); the firmware reads
  current vs previous to edge-detect presses (§3). The exact electrical scan (matrix
  rows/cols or an encoder-IC read) is **partially resolved** (§3.3) — bench-confirm
  before relying on pin-level parity.
- **UI:** an 8-state machine (mode word `0–7`) dispatched from the main loop
  (`FUN_0800FB9C`); each mode has a handler that draws screens and consumes keys
  (§4). Menus, jog, probe, spindle, file browser, SD run, completion are all here.
- **Clean-room:** implement the *behavioral* contract (states, menus, key actions,
  screen layout). The vendor's secret handshake / crypto (§6) is **out of scope and
  must not be implemented**.

## 1. Hardware topology (owner-confirmed + decoded)

| Item | Value | Evidence / confidence |
|---|---|---|
| LCD | 128×160 color TFT — hd17012c14 glass with a **Sitronix ST7735S COG** driver (owner 2026-12-10; datasheet `ST7735S.pdf`) | ST7735S = 128RGB×160 single-chip TFT controller; the §2.3 init (`0xB1–0xB4/0xC0/0x36/0x3A/0x29/0x2C`) is **verified valid** against the datasheet |
| LCD/SD bus | **shared SPI bus** over a **dual-HC245 ribbon bus** (OE hardwired always-on; controller DIR=VDD A→B); **shared by LCD + SD + speaker**. SD is in **SPI mode**: SCK/MISO/MOSI = PB13/14/15 (SPI2 AF), SD CS = **PB1**, LCD CS = **PB12**, LCD DC = PB9; SD read-back (MISO) returns on HC245 bit 7 → **PB14** | owner 48-pin trace + SPI-mode correction (§1.1, 2026-12-10). The earlier "SD CS = PB12" was a misread — PB12 is the *LCD's* CS. |
| Keys | **analog resistive-divider ladder on controller PB0** (connector pin 1, a direct ADC line — NOT on the HC245 bus) | owner trace (§1.1, 2026-12-10); decoded ASCII `0x08/0x09/0x0A` (§3) to re-verify vs the analog divider |
| Panel connector | 5 V control header (offline panel) | owner |
| Wireless unit | separate ESP32 device, docks on **USB**, own SD slot | owner (NOT the panel bus) |
| "wifi module" header | unpopulated; **not real hardware**; do not use | owner (`09` §2c, `17` §8) |

**Important correction (2026-12-10):** an earlier hypothesis (`06` §2) described the
panel as a *dumb UART terminal* with a `FUN_0800F6F6` packet parser. **That was
wrong** — `FUN_0800F6F6` does not exist, and there is no inbound panel-packet
parser. The panel is driven directly over GPIO/bit-bang. (Corrected in `06` §2.)

### 1.1 Offline-controller wiring trace (owner, 2026-12-10)

Source: `docs/Offline Controller Pin Tracing.txt` — the owner's continuity trace on
the **48-pin LQFP** package (supersedes the retracted 64-pin misread; ledger A13).
The panel hangs off the GD32 board on a **10-pin ribbon with an HC245 octal
transceiver on each end, locked in a single transfer direction** (the controller-side
HC245 DIR is tied to VDD). Verbatim mapping:

```
CNC controller side (GD32 board)        Offline controller side (panel)
  1  = PB0 (analog in)                   1 = analog-button resistive divider
  2  = HC245 A7                          2 = HC245 B7
  3  = HC245 B2                          3 = HC245 A4
  4  = HC245 B4                          4 = HC245 A2
  5  = +5V rail                          5 = VDD (+5V -> 3.3V regulator)
  6  = GND                               6 = VSS
  7  = HC245 B0                          7 = HC245 A5
  8  = HC245 B1                          8 = HC245 A1
  9  = HC245 B3                          9 = HC245 A3
  10 = HC245 B5                          10 = HC245 A0

  controller HC245:  direction = VDD (pulled high), OE hardwired on
    A0=PB12  A1=PB1  A2=PB13  A3=PB15  A4=PB9  A5=PA13  A6=GND/NC
    B7=PB14 (SD readback / MISO; pulled high w/ resistor)

  panel-side connections (panel HC245 B / A side):
    B0 -> speaker          B1 -> SD Dat1        B2 -> LCD A0 (register select / DC)
    B3 -> SD Dat0 / LCD SDA                     B4 -> SD Clk / LCD SCK
    B5 -> LCD CS           A7 -> SD Cmd / Data In (DI)
```

**What this establishes (resolved with owner answers, 2026-12-10):**
- **The SD card lives on the offline panel**, reached from the GD32 over the ribbon +
  dual HC245. (The wireless module's SD slot is a separate, out-of-scope device.) The
  SD is wired in **SPI mode**: SCK/MISO/MOSI land on the GD32's SPI2 AF pins
  (PB13/PB14/PB15), SD CS = **PB1** (a board GPIO — not PB12; PB12 is the LCD's CS);
  **read-back (SD MISO/DAT0) returns on HC245 bit 7 → PB14** (controller B7 → PB14;
  panel A7 ↔ SD MISO) — the "opposite bank" from the forward signals.
- **HC245 OE is hardwired always-on** (no MCU control); the controller DIR is tied to
  VDD (A→B). So the HC245s are a **transparent bus buffer** — the GD32's SPI2 peripheral
  talks to the panel SD through them with no extra GPIO management.
- **One shared bus carries LCD + SD + speaker.** LCD and SD share SCK (panel B4) and
  the data line (B3 = SD MOSI = LCD SDA); the LCD adds CS (B5) + DC/A0 (B2); the SD
  adds its own CS (B1) + MISO read-back (A7). (The trace's "Dat0/Dat1/Cmd" labels were
  4-bit-mode naming; the card is wired in **SPI mode** — see the signal map below.)
- **Keys = analog resistive divider on controller PB0** (connector pin 1, direct ADC —
  NOT on the HC245 bus).
- **LCD = hd17012c14 panel glass with a Sitronix ST7735S COG driver** (owner,
  2026-12-10; datasheet `ST7735S.pdf` in the repo root). ST7735S is a 128RGB×160
  single-chip TFT controller — so §2.3's decoded init (0xB1 FRMCTR1 / 0xB2 / 0xB3 /
  0xB4 INVCTR / 0xC0 PWCTR1 / 0x36 MADCTL / 0x3A COLMOD / 0x29 DISPON / 0x2C RAMWR)
  is **valid against this panel**. The earlier "hd17012c14 is not ST7735" note referred
  to the *glass* model; the *driver IC* is ST7735S.

**Complete signal map** (derived by walking the owner's LCD-CS trace pattern across
every pin — peripheral → panel HC245 bit *n* (B_n↔A_n) → panel ribbon pin → the same
ribbon pin on the controller (which lands on a *different* bit *m*) → controller
HC245 B_m↔A_m → MCU pin; the bit index differs per end):

| Signal | Panel HC245 | Ribbon pin | Controller HC245 | MCU pin |
|---|---|---|---|---|
| LCD CS | B5 ↔ A5 | 7 | B0 ↔ A0 | **PB12** |
| LCD DC (A0) | B2 ↔ A2 | 4 | B4 ↔ A4 | **PB9** |
| LCD SCK = SD CLK | B4 ↔ A4 | 3 | B2 ↔ A2 | **PB13** |
| LCD SDA = SD MOSI | B3 ↔ A3 | 9 | B3 ↔ A3 | **PB15** |
| SD MISO (read-back) | A7 ↔ B7 | 2 | A7 ↔ B7 | **PB14** |
| SD CS | B1 ↔ A1 | 8 | B1 ↔ A1 | **PB1** |
| Speaker | B0 ↔ A0 | 10 | B5 ↔ A5 | **PA13** |
| Keys (analog divider) | — direct — | 1 | — direct — | **PB0** |

(LCD CS row = the owner's worked example, verified pin-for-pin.)

**SD wiring = SPI mode (owner correction, 2026-12-10).** The trace's original SD net
labels ("SD Dat0 / Dat1 / Cmd-DI") used 4-bit-mode naming, but the microSD is actually
wired in **SPI mode**: **CS** (panel B1 → **PB1**), **MOSI** (B3 → **PB15**), **CLK**
(B4 → **PB13**, shared with LCD SCK), **MISO** (A7 → **PB14**, the read-back line).
That orients the directions correctly and lands SCK/MISO/MOSI exactly on the GD32's
SPI2 hardware AF pins (PB13/PB14/PB15). **LCD + SD share one SPI bus** (SCK=PB13,
MOSI/SDA=PB15), each with its own CS (LCD=PB12, SD=PB1); LCD DC=PB9; SD MISO=PB14
(the LCD is write-only). `board_config.h` is fixed: `BOARD_SD_CS_PIN` 12→**1**, and
`spi_gd32.c` now reads its pins from `board_config.h` (no more hardcode drift).

**Resolved (were open in the first trace pass):**
1. ~~HC245 OE GPIO~~ → **OE hardwired on** (no GPIO to manage).
2. ~~SD read-back path~~ → **SD DAT0 returns on HC245 bit 7 → PB14 (MISO)**; forward
   signals use bits 0–5. Matches `board_config.h` `BOARD_SD_MISO_PIN = PB14`.
3. ~~hd17012c14 controller~~ → **Sitronix ST7735S COG**; datasheet confirms the §2.3 init.
4. ~~A7/B7 cross-check~~ → **corrected**: controller A3=PB15, A4=PB9 (PB14 is now solely
   B7 = the read-back line).

**Resolved (second pass — owner SPI-mode correction, 2026-12-10):**
- ~~SD chip-select wiring~~ → **SD CS = panel B1 → PB1** (the trace mislabeled B1 as
  "SD Dat1"). `board_config.h` `BOARD_SD_CS_PIN` corrected 12→1; `spi_gd32.c` refactored
  to read its pins from `board_config.h`.
- ~~Full signal ↔ HC245-bit map~~ → **complete** (table above): LCD CS=PB12, DC=PB9,
  SCK=PB13, SDA=PB15; SD CS=PB1, MOSI=PB15, CLK=PB13, MISO=PB14; speaker=PA13;
  keys=PB0. All confirmed by the owner's trace pattern.
- ~~1-bit vs 4-bit SD mode~~ → **SPI (1-bit) mode**; the "Dat1" net is really CS, so
  there is no 4-bit Dat1 line. `sd_gd32`'s 1-bit SPI (CMD17 / DAT0) is correct as-is.

**One caveat (not a blocker):** the speaker maps to **PA13 = JTMS/SWDIO**. The board is
programmed over the SD bootloader (not SWD), so PA13 is free for the speaker. **Owner
clarification (2026-12-11):** the speaker/buzzer is gated through a transistor/MOSFET, so
it is a high-impedance "silent observer" on the PA13 line — SWD debugging remains available
if ever needed (the earlier "SWD unavailable while the speaker is wired there" reading was
too strong). Audio is post-v1; PA13 is unused by the v1 firmware.
**One caveat (not a blocker):** the speaker maps to **PA13 = JTMS/SWDIO**. The board is
programmed over the SD bootloader (not SWD), so PA13 is free for the speaker — but SWD
debugging is unavailable while the speaker is wired there. Audio is post-v1 anyway.

## 2. LCD display driver

### 2.1 Pin/driver abstraction

The driver sits on a GPIO descriptor object referenced by `DAT_08014A50` (bus/pin
table) and `DAT_08014A54` (per-signal pin offsets). Low-level GPIO primitives:

| Fn | Addr | Role |
|---|---|---|
| `FUN_0800790E` | `0x0800790E` | `return (*(uint*)(pin+8) & mask) != 0` — test a latched GPIO bit |
| `FUN_08007920` | `0x08007920` | `return *(uint*)(pin+8) & 0xFFFF` — read 16-bit GPIO |
| `FUN_08007946` | `0x08007946` | `*(uint*)(pin+0x14) = value` — set a pin-config field |
| `FUN_08007942` | `0x08007942` | GPIO set/clear helper (paired with `7946` as latch/unlatch) |
| `FUN_080077E8` | `0x080077E8` | configure a pin from a descriptor block |
| `FUN_08007D62` | `0x08007D62` | enable a GPIO port clock (`0x08007D62(0x18,1)`, `(9,1)`, `(0x208,1)`) |

The bus IC is initialized by `FUN_0801467A` (`0x0801467A`): enables ports, builds a
descriptor (`local_8=0xA000, local_6=1, local_5=0x18` then `0x4000/0x48`), and
latches via `FUN_08007942(DAT_08014A50, 0xA000)` / `FUN_08007D7C(0x4000)`. This is
the HC245 OE/data-line setup.

### 2.2 Byte-level display writes

| Fn | Addr | Behavior |
|---|---|---|
| `FUN_08014768` | `0x08014768` | unlatch (`7946(...,0x1000)`), latch-low (`7942(...,0x200)`), send 1 byte `FUN_08014648(p)`, relatch-high (`7942(...,0x1000)`) |
| `FUN_08014792` | `0x08014792` | same framing, 1 byte (identical to `768` body) |
| `FUN_080147BC` | `0x080147BC` | same framing, **2 bytes** (`p>>8`, `p&0xFF`) |
| `FUN_080147EC` | `0x080147EC` | `768(addr)` then `792(data)` — command+data pair |
| `FUN_0801487E` | `0x0801487E` | 3× (select pin from `DAT_08014A54+{10,0xC,8}` → `7BC(value)`) — multi-word write |
| `FUN_0801483E` | `0x0801483E` | 2× (`DAT_08014A54+10`, `+0xC`) → `7BC` |

`FUN_08014648` (`0x08014648`) = the actual bit/SPI byte shifter (waits on the
peripheral SR: RXNE bit1 / TXE bit2). The `7946/7942` pair around each byte is the
**command/data (DC) + chip-select latch** — i.e. a bit-banged 9-bit SPI write
(DC, then 8 data bits), classic ST7735-over-GPIO.
### 2.3 Init / power-on sequence

`FUN_08014A1E` (`0x08014A1E`) is the display init, called from **`main`
(`FUN_0800BAE4`) at `0x0800BB26` and `0x0800BEA4`** (and re-invoked in the main
loop). Sequence (abridged):

```
FUN_0801473C()            // bus IC init (config word 0x10031200) via FUN_080077E8
FUN_0801482C()            // FUN_08014768(1); delay(0x32)   — reset pulse
delay(0x78)
FUN_08014768(0xB1)        // ST7735-class commands:
FUN_08014792(5); (0x3C); (0x3C)      //   0xB1 Frame Rate (5 / 0x3C / 0x3C)
FUN_08014768(0xB2)        // 0xB2 Porch Control
FUN_08014792(5); (0x3C); (0x3C); (5); (0x3C); (0x3C)
FUN_08014768(0xB3)        // 0xB3 Inversion Control
FUN_08014792(5); (0x3C); (0x3C); (5); (0x3C); (0x3C)
FUN_08014768(0xB4)        // 0xB4 Display Function Control
FUN_08014792(3)
FUN_08014768(0xC0)        // 0xC0 Power Control (later in seq: 0xC0/0xC1/0xC2...)
...
```

**Command addresses `0xB1/0xB2/0xB3/0xB4/0xC0…` are the signature of an
ST7735/ST7735R (or compatible) 128×160 TFT controller** — this corroborates the
owner's "ST7735 or similar 128×160" belief at the firmware level. The full command
table (0xB5–0xB6, 0xB7, 0x36 MADCTL, 0x3A COLMOD, 0x29/0x2C display-on/RAM) is in
the rest of `FUN_08014A1E` (`decompiled_all.txt`, function body) if exact register
values are wanted for byte-parity; **not required** for a functional rebuild.

> **Owner clarification (2026-12-10, §1.1):** the panel is an **hd17012c14 glass with
> a Sitronix ST7735S COG driver** bonded to it (datasheet `ST7735S.pdf`, repo root).
> The ST7735S is a 128RGB×160 single-chip TFT controller whose command set (FRMCTR1
> `B1h` … DISPON `29h`, RAMWR `2Ch`) **matches the init decoded above** — so this
> ST7735 register map *is* the panel's map and the init sequence is valid as-is.
> ("hd17012c14" is the glass model; ST7735S is the driver IC.)

### 2.4 Text & graphics rendering

| Fn | Addr | Role |
|---|---|---|
| `FUN_08015022` | `0x08015022` | **string renderer**: `FUN_08015022(x, y, width, charsize, color, bg, str)` — loops chars, `FUN_08014E96` per glyph, advances x by 6 (1×) or 8 (2×); clears remainder via `FUN_08014C8E`. Renders only printable ASCII (`0x1F < c < 0x7F`). |
| `FUN_08014E96` | `0x08014E96` | single glyph draw (font lookup + pixel blit) |
| `FUN_08014C8E` | `0x08014C8E` | filled-rect / clear region |
| `FUN_08014CF6` | `0x08014CF6` | rect / border draw |
| `FUN_080149E0` | `0x080149E0` | screen fill / color set (e.g. `FUN_080149E0(0xFFFF)` = white fill, `(0x1F)` = blue) |
| `FUN_08014C28` | `0x08014C28` | window / address-window set (ST7735 CASET/RASET equivalent) |

Colors observed: `0xFFFF` white, `0x1F` blue, `0xF800` red (RGB565). Font: a fixed
6×8 (1×) / 8×16 (2×) bitmap pack — **rebuild: pick any compatible font pack**
(e.g. the Adafruit/GFX font or TFT_eSPI built-in); exact vendor font not required.

### 2.5 Where screens are drawn

Each UI mode handler calls `FUN_08015022` / `FUN_080149E0` / `FUN_08014CF6` to lay
out its screen. Examples (from `FUN_0800D9CC`, mode 1):
- `FUN_080149E0(0xFFFF)` → white background; `FUN_08014C28(0,0,0x84,0x14,0xFFE0)` →
  header window (yellow `0xFFE0`).
- `FUN_08015022(10,6,0x78,0xB,2,0,&"Prepare")`, `…(0x3A,0x55,0x43,0xB,2,0x1F,"Settings")`,
  `…(5,0x84,0x78,0xC,1,0,"Jog Step:")`, `…(0x46,0x84,0x78,0xC,1,0x1F,"X: mm")` etc.
  ⇒ coordinates are **pixels**, charsize `1` = 6×8, `2` = 8×16.

## 3. Keystroke interpretation

### 3.1 The key byte & edge detection

The UI reads a **key byte** from a global (alias `*DAT_0800E03C`; RAM `0x2000E03C`)
and a **previous-key** byte (`*DAT_0800E040`). Handlers compare current vs previous
to detect a fresh press, and **block until the key is released** (`while (*key != 0)
delay(10)`). The UI-mode word is `*DAT_0800E04C`; a menu-selection index is
`*DAT_0800E044`.

### 3.2 Key codes (decoded)

The panel keys emit **ASCII control codes**:

| Code | Mnemonic | Observed action |
|---|---|---|
| `0x08` | `\b` BS / **Back / Prev** | mode 1: toggle Prepare↔Settings selection; mode 2: **decrement menu selection** (`sel = (sel+1)%7`, wrap) |
| `0x09` | `\t` HT / **Enter / Select** | mode 1: set mode word (`0`→2, `1`→5); mode 2: **confirm selection** → set mode word `1` and run the chosen action |
| `0x0A` | `\n` LF / **Next / Down** | mode 2: set mode word `1` (enter sub-action) |

Mode-2 menu (`FUN_0800DDF0`) items, in order (from the `local_48[]`/`local_38/34/30`
string table): **Spindle, Probe, Zero>XY, Zero>XYZ, Start project, Reset** (the
`%7` wrap implies a 7th entry — likely a separator/blank or "Back"; confirm on
bench). Each selection, on `\t`, formats a G-code line via `FUN_08019704` and pushes
it with `FUN_08009584` (e.g. `"S f M3…"`, `"G21 G91 G38.2 Z-50 F…?"`, `"G92 Z…"`).

### 3.3 Physical scan — **RESOLVED** (bench-confirmed 2026-12-11)

**Resolution.** The panel's key input is the **analog resistive-divider ladder on PB0 (ADC0 ch8)** —
the owner trace (§1.1) already showed a direct ADC line (not the HC245 bus), and on 2026-12-11 the
owner bench-measured all nine keys on the running `paneltest` firmware. The readings sit on a
~410-count, 10-tap ladder (keys occupy taps 2..10):

| Key | ADC | Key | ADC | Key | ADC |
|---|---|---|---|---|---|
| BACK/ENTER | ~809 | SELECT | ~1206 | STEP | ~1652 |
| Z− | ~2049 | Z+ | ~2447 | X+ | ~2814 |
| X− | ~3259 | Y− | ~3660 | Y+ | ~4095 |

Encoded as a pure, host-tested decode — `features/keypad.c` (nearest-tap within ±150 counts, else
KEY_NONE) driven by the board ladder table `hal/board/3018_prover_v2/board_panel.h` (16/16 host
checks). The vendor's internal menu-key scan routine is **no longer needed**: per the rebuild
guidance below, the rebuild implements a clean logical-key layer, and this resolves the mapping.

*Original two-candidate analysis (vendor record, retained):*

Two candidate scan paths were present; the exact one for the menu keys was **not yet
pinned**:

- **`FUN_080121D6` (`0x080121D6`)** — the **jog/axis encoder scanner** (called from
  the main-loop input processor `FUN_0800AFEA` @`0x0800B338`). Reads latched GPIO via
  `FUN_0800790E`: axis select masks `0x2000/0x4000/0x8000` → `'X'/'Y'/'Z'`; feed
  buttons `0x10/0x1000/0x20`; computes feed rate (`FUN_0801923A`/`FUN_08018EAE`) and
  synthesizes **`$J=G91 …`** (string `s__J_G91_c__3fF__f`) pushed via `FUN_080121BA`.
  Also fires vendor realtime byte `FUN_08012092(0x85)` on state change. This is the
  **jog wheel / axis-key** path, distinct from the menu keys.
- **Menu keys (`0x08/0x09/0x0A`)** — written to the key byte by a scan routine not
  yet isolated (likely the same HC245 bus read back as a key matrix, or a small
  encoder/IO-expander IC). *Superseded 2026-12-11:* the rebuild does not need the vendor's
  menu-key scan — the keys are the PB0 analog ladder (resolution above), and the physical-key
  mapping is the measured table in `board_panel.h`.

> **Rebuild guidance:** you do **not** need the vendor's exact scan. Implement a
> clean key layer: a small set of logical keys (Up/Down/Enter/Back/Start/Stop…) fed
## 4. UI state machine (modes 0–7)

The main-loop UI dispatcher is **`FUN_0800FB9C` (`0x0800FB9C`)**. Each iteration it
runs the status/state refresh (`FUN_0800FB7A` → `FUN_0800F49A` banner + `FUN_0800F946`
state applier; `FUN_0800FB8C` → feed-hold realtime `FUN_080141B6(2)`), then dispatches
on the mode word:

| Mode | Handler | Screen / behavior |
|---|---|---|
| 0 | (boot/jog) | jog — keys/MPG synthesize `$J=G91 …`; serial G-code also processed |
| 1 | `FUN_0800D9CC` | **main menu** — "Prepare" / "Settings" toggle (`\b`), Enter (`\t`) → mode 2 or 5; shows Jog Step (X: mm / .1 / .01 / 0.01mm), Status, **Check Estop!** overlay |
| 2 | `FUN_0800DDF0` | **action menu** — Spindle / Probe / Zero>XY / Zero>XYZ / Start project / Reset; `\b` prev, `\t`/`\n` select → run G-code |
| 3 | (in `FUN_0800FB9C`) | **file browser** — SD mount (`FUN_080157DC`), `f_opendir`/`f_readdir` (`FUN_080179CE`/`FUN_08017A40`), 80 entries, "File"/"No File" screens |
| 4 | (SD run) | **SD run** — per-iteration `f_gets` line → ring/dispatch; realtime-only RX |
| 5 | `FUN_0800E390` | **jog / motion control** — formats `$J` via `FUN_08019704` |
| 6 | — | **file detail** — "Ready" / "Enter:Start" / size |
| 7 | — | **completion** — "Engraving completed" + time + Repeat |

Mode transitions are written by the handlers into the mode word (`*…E04C`); e.g.
mode 1 `\t` with selection 0 → mode 2, selection 1 → mode 5.

**Persistent overlays** (drawn by `FUN_0800F49A` / status strings): `Check Estop!`,
`CHECK LIM!`, `Check Door`, `Sleeping`, `'$H'|'$X' to unlock`, `Caution: Unlocked`,
`ALARM:`, and the `[MSG:*]` family (`Reset to continue`, `Check Limits`, `Pgm End`,
`Restoring defaults`, …). E-stop latch = `0x2000005D` (TIM4); when set, RX accepts
only `?`.

## 5. Function-address index (quick reference)

| Addr | Fn | Role |
|---|---|---|
| `0x0800BAE4` | `FUN_0800BAE4` | `main` — calls display init `FUN_08014A1E` @`0xBB26`/`0xBEA4` |
| `0x0800FB9C` | `FUN_0800FB9C` | main-loop UI dispatcher (modes) |
| `0x0800FB7A` | `FUN_0800FB7A` | UI refresh = banner (`F49A`) + state applier (`F946`) |
| `0x0800F49A` | `FUN_0800F49A` | machine-status → `[MSG:*]`/banner printer |
| `0x0800F946` | `FUN_0800F946` | state applier (overrides/positions → display) |
| `0x0800D9CC` | `FUN_0800D9CC` | mode-1 main menu |
| `0x0800DDF0` | `FUN_0800DDF0` | mode-2 action menu |
| `0x0800E390` | `FUN_0800E390` | mode-5 jog/motion |
| `0x080121D6` | `FUN_080121D6` | jog/axis encoder scanner → `$J=G91 …` |
| `0x08014A1E` | `FUN_08014A1E` | **display init** (ST7735-class, cmds `0xB1…`) |
| `0x0801467A` | `FUN_0801467A` | bus IC (HC245) init |
| `0x08014768/792/7BC` | — | bit-banged display byte writes (1/1/2 bytes) |
| `0x08015022` | `FUN_08015022` | string renderer |
| `0x08014E96/4C8E/4CF6/49E0/4C28` | — | glyph / rect / fill / window primitives |
| `0x08019704` | `FUN_08019704` | G-code line formatter (`$J=`, `S f M3`, …) |
| `0x080121BA` | `FUN_080121BA` | push bytes into RX ring/dispatch |
| `0x0800790E/7920/7946/7942` | — | GPIO read / config primitives |

## 6. Out of scope / do-not-implement

- **USART3 / "wifi module" auth** (`FUN_0801852A`/`187E6`/`18946`/`18A28`, the
  `CHECK`/`OK` handshake, LCG keystream, cipher tags): the header is **not populated
  hardware**, the board boots standalone, and the protocol depends on disassembled
  secrets. **Implement none of it.** See `09` §2c and `17` §8 for the full
  retraction and the dump-vs-owner caveat.
- **Vendor byte-level display driver parity:** not needed. But **no TFT_eSPI /
  Adafruit_GFX** (owner bare-metal constraint) — hand-roll a minimal ST7735S
  driver (§1.1, §0).
- **Vendor font pack:** not needed. Use a compatible font.

## 7. Open items (bench / partial)

1. **Menu-key electrical scan** — isolate the writer of the key byte (`*…E03C`);
   map physical keys ↔ `0x08/0x09/0x0A` (and any additional keys, e.g. Start/Stop,
   mode-3/4/6/7 navigation). (§3.3)
2. **Mode-2 7th menu entry** — the `%7` wrap implies a 7th item beyond the 6 strings
   found; confirm on bench (likely "Back" or a blank).
3. ~~LCD controller~~ → **RESOLVED: Sitronix ST7735S COG** (§1.1; datasheet
   `ST7735S.pdf`). The init decoded in `FUN_08014A1E` is verified valid against the
   ST7735S command set — no further action.
4. **HC245 bus — trace delivered + RESOLVED** (§1.1). OE hardwired always-on; LCD =
   ST7735S COG; A3/A4 corrected (PB15/PB9). **SD = SPI mode** (owner correction
   2026-12-10): CS=panel B1→**PB1**, MOSI=B3→PB15, CLK=B4→PB13, MISO=A7→PB14; LCD
   CS=PB12, DC=PB9. Full signal map complete; 1-bit SPI confirmed (the "Dat1" net is
   really CS). `board_config.h` SD CS fixed 12→1; `spi_gd32.c` now reads board_config.
   No open pin-map items remain for the SD/LCD drivers.
5. **Jog feed-rate tables** — `FUN_08018EAE`/`DAT_0801241C..50` per-axis feed values;
   needed only for jog-parity.
> into the mode state machine (§4). If physical parity with the vendor panel is
> wanted later, bench-map the matrix then.