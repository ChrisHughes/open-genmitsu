# 00 — System Overview

## 1. Hardware

| Item | Detail | Source |
|---|---|---|
| Board | Genmitsu 3018 ProVer V2 (Sainsmart rebrand family) | board photo `IMG_2009.png` |
| MCU | **GD32F103CBT6** (Gigadevice; markings GD32F103 / CBT6 / GD18E92 / DJ2507 / ARM; Cortex-M3, STM32F103-compatible per ledger A10), **128 KB flash** @ 0x08000000, **20 KB SRAM**, LQFP48 | chip marking (user-read, 2026-12-06) + dump |
| USB | CH340 USB-serial bridge → **USART1** @ 115200. Native USB (PA11/PA12) is **repurposed**: PA11 = air-pump output, so no USB-device capability | docs, beep-out |
| Air-assist header | header → driver MOSFET → SOT-23 transistor → opto-isolator → **PA11** (GPIOA bit 11). Photo annotates +5V, switched air-assist −ve, MOSFET trigger, transistor gate | beep-out + `IMG_2009.png` |
| Spindle | brushed 775-class motor, PWM-controlled; PWM stop via TIM2 CR1 bit0 clear @ `0x08013038` | docs |
| SD card | **not on mainboard** — only via the GRBL Offline Controller (LCD + keypad + SD slot), ribbon-cabled to the board's control header | docs |
| Control header | 4-pin UART-ish header (TX/RX/5V/GND) on the mainboard (photo, bottom center) | `IMG_2009.png` |
| Bootloader entry | factory ROM bootloader over USART1 (stm32flash-compatible ISP); on this bench board entered via a **soldered wire to BOOT0** (photo, red circle) | photo + docs |

## 2. Firmware identity

- Banner: `Grbl 1.1f ['$' for help]`, `[VER:ARM32 V3.2.20250319:]`, ` GRBL Controller V2`, `Grbl for ARM32`.
- Upstream base: **gnea/grbl 1.1f-generation** (planner condition flags `PL_COND_FLAG_*`).
- Stock settings observed: `$30=10000`, `$31=0`, `$32=0` (laser mode disabled), `[OPT:VZL,35,254]`.
- M-code support (parser-verified): M3/M4/M5 spindle; M8/M9 flood; **M7 unsupported** (error 0x14); M0/M2/M30 end-of-program group.
- **Product lineage (2025-12-06):** the vendor previously shipped an **AVR-based 3018**
  running grbl 1.1f — the stock package's `grbl 1.1f.hex` (ATmega328, `[VER:1.1f.20170801:]`,
  same `[VER:]` banner convention as the ARM build) and `grbl0.9j.hex` are that generation;
  the bundled XLoader/avrdude kit flashes it via the **Arduino/stk500 bootloader over USB-serial
  and is AVR-only — it cannot flash the GD32 V2** (V2 updates via SD card / BOOT0 ROM only).
  The AVR hex is useful as a reference for vendor deltas on the older generation, not as a
  rebuild target. See `Genmitsu stock packages/`.

## 3. Flash layout (dual image)

| Region | Range | Contents |
|---|---|---|
| Bootloader | `0x08000000–0x080067FF` | VT#1 (SP=`0x20002F48`, reset=`0x08000151`), sys/clock init, SD/FAT driver, LCD text driver, **firmware updater**, FMC flash driver |
| App (Grbl) | `0x08006800–0x0801AA02` | VT#2 (SP=`0x20004B78`, reset=`0x08006905`), all CNC + menu code + rodata + .data init (max function end 0x0801AA02, 2025-12-05 inventory) |
| Free | `0x0801AA02–0x0801DFFF` | ~13.6 KB erased |
| Settings page | `0x0801E000–0x0801E3FF` | 1 KB vendor settings store, magic 0x0B + checksum (`08_STORAGE_SETTINGS.md`) |
| Free / flag | `0x0801E400–0x0801FFFF` | erased; `0x0801F108` = update flag word (referenced by bootloader tables) |

Both images set **VTOR = 0x08000000** — the app runs on the *bootloader's* vector table.

> **CORRECTED 2026-12-07 (dirty-agent pass, Q8/Q9):** the claim above is wrong at
> the app. The bootloader jump `FUN_080027DE` validates `(VT[0] & mask) ==
> 0x20000000`, sets MSP, branches to VT[1] — **no VTOR write**. App `main`
> (`FUN_0800BAE4`) **relocates VTOR to 0x08006800 (its own table) as its first
> instruction** (`FUN_08006B76(0x08006800, 0)`); no IRQs are enabled before
> `main` (both dummy handlers are `b .`). So the app genuinely runs on **its own**
> vector table, and the rebuild's VTOR=0x08006800 approach matches stock.

## 4. Boot flow

1. Reset → bootloader `FUN_08000254` (RCC/PLL init, flash latency, VTOR=0).
2. Trampoline `0x08000131`: SP=`0x20002F48` → `FUN_08005E88` runtime init → **unconditionally** updater `FUN_0800226C`.
3. Updater: search SD root for `firmware.bin`:
   - found → stream 256 B chunks into `0x08006800` (FMC erase+program), verify reset-vector top byte == 0x08 only, jump to app, then **delete** the file;
   - not found → validate app reset vector → jump, else `No System!` loop.
4. App reset `0x08006904` → `FUN_08006A08` (sys init) → `FUN_0800BAE4` main. Decoded
   init order (2025-12-06): banner (`GRBL Controller V2` / `Version:ARM32 V3.2` /
   `Initializins...` [sic]) → **firmware version/encryption gate** (below) → SPI/SD init
   (`FUN_0800AD48`) → GPIO inits → FMC unlock (`FUN_0800718E`) → **settings load**
   (`FUN_0800947C`, magic 0x0B) → stepper GPIO+TIM2/TIM3 init (`FUN_0801350A`) →
   **USART1 @115200** (`FUN_0800B780(0x1C200)`) → **USART3 @9600** (`FUN_0801852A(0x2580)`)
   → panel handshake loop (`FUN_080187E6` + `FUN_08018946` probe ×4) → main loop.

**Consequence:** SD update is the only in-field update path; the bootloader region is never
overwritten by updates (self-healing). No CRC/signature on the image. See `01_BOOTLOADER_AND_UPDATE.md`.

## 5. RAM landmarks (from prior decompilation)

| Address | Role |
|---|---|
| `0x20000508` | runtime realtime-state struct read by the state applier (`FUN_0800F946`) |
| `0x2000054C` | parser modal-state struct (spindle byte +0xA, coolant byte +0x9) |
| `0x2000058C` | spindle-stop state machine struct |
| `0x20002F48` | bootloader initial SP |
| `0x20004B78` | app initial SP |
| `0x20004C00` | (prior OTA work) free RAM above app SP |

## 6. Key GPIO/peripheral facts

| Address | Name | Note |
|---|---|---|
| `0x40010800` | GPIOA | PA11 = air pump / (patched) reversing relay; PA11/PA12 = repurposed USB pins |
| `0x40010C00` | GPIOB | limits PB6/7/8 ($5 invert), probe PB3 ($6 invert), e-stop PB2 (EXTI2), panel PB4/5 — resolved (`04_PINOUT_GPIO_MAP.md`) |
| `0x40011000` | GPIOC | panel keys PC13/14/15 (`FUN_080121D6` scan) |
| `0x40013800` | USART1 | Grbl serial (CH340); driver `FUN_080124FA` |
| `0x40004800` | USART3 | **second live UART** in app (init `FUN_0801852A`, GPIOB pins, NVIC IRQ 39) — panel/wireless transport candidate (Q3) |
| `0x40004400` | USART2 | table entry only; **not initialized** in app |
| `0x40000000` | TIM2 | **stepper pulse timer** (ISR IRQ28 `FUN_0801305C`; init `FUN_08013478` via `FUN_0801350A`). PSC=0 → 72 MHz tick; **ARR (0x2C) rewritten per move = period−1**, CNT cleared each tick; step PA2/3/4 + dir PA5/6/7 via GPIOA **ODR RMW** (`05`) |
| `0x40000400` | TIM3 | **step pulse-width one-shot** (NOT spindle): CCR2 = `$0 × (clock/1e6)` = 720 ticks @10 µs (set in `FUN_08012F68`); ISR `FUN_08013314` clears step bits + disables TIM3 |
| `0x40000800` | TIM4 | service tick (ISR IRQ30 `FUN_0800AFEA`) — **polls e-stop PB2 + limits** (latched safety stop), panel refresh |
| `0x40010400` | EXTI (standard STM32F103) | **CORRECTED 2026-12-07:** IMR/EMR/RTSR/FTSR/IPR @0x00–0x10 — a standard block, not vendor. `FUN_08007050` = EXTI config writer, `FUN_0800711C` = pending test (mask param), `FUN_0800713E` = pending clear. Only 2 lines used: **EXTI1 = MPG PA1 (both edges, IRQ7, handler `FUN_0800B91C`)**, **EXTI2 = e-stop PB2 (handler `0x0800BA10`, level discarded — TIM4 tick is authoritative)**. `0x40010414` (written by the MPG handler) is **GD32-specific** (beyond the STM32 EXTI map — GD32 UM) |
| `0x40012400` | ADC1 | boot/main-loop voltage sanity check (`FUN_08006E30`, range 600–1000 → "CHECK LIM!" path) |

GPIO access helpers (decompiled, used throughout): `FUN_08007920` IDR read, `FUN_0800793A` ODR read,
`FUN_08007942` BSRR set, `FUN_08007946` BCR clear, `FUN_0800794A` set-if/clear-if.

## 7. Known vendor quirks relevant to the rebuild

- **Spindle↔pump coupling (stock bug/feature):** realtime applier `FUN_0800F946` passes `state & 0x30`
  (spindle CW/CCW bits) to the pump driver `FUN_08012E96`, so M3/M4 energize PA11; M8 flood also
  reaches PA11 via the aux setter `FUN_080093CE`. On the stock board both are "laser/air assist".
  Prior patches v1/v2 repurposed PA11 as a motor reversing relay (M3=off, M4=on). The rebuild
  must make this wiring **configurable** (see `10_REBUILD_ARCHITECTURE.md`).
  **EXACT MECHANISM (dirty-agent pass, Q15, `FUN_08012E96`):** mode==0 → duty 0; mode==0x10 (M4)
  → PA11 **low**, then after the duty apply PA11 **high again** + `FUN_080093CE(0x40)`; other
  modes (M3) → PA11 high immediately. **Net: every spindle-on (M3 AND M4) ends with PA11/air ON**
  — M4 has no direction pin anywhere in stock (direction bits live only in the spindle state
  machine @0x2000058C and gate a full-stop path, not a pin). The patched-v2 M3=off/M4=on is a
  *modification*, not stock parity.
- **No USB/serial flash trigger** in stock firmware; only SD-card update. Rebuild should add a
  `$B`-style jump-to-ROM-bootloader hook and/or keep the SD path (decision in `10`).
- **Offline controller** is driven entirely by the mainboard firmware (menu system lives in the
  app region). See `06_OFFLINE_CONTROLLER_UI.md`.
- **Firmware version/encryption gate [VENDOR]:** main prints
  `EFirmware version error` / `Please download ... before version V2.3/V3.0` /
  `SYSTEM encryption authentication failed` on mismatch — the vendor enforces a
  version/encryption contract between app and updater images. Rebuild: replace with an
  explicit signed-image contract (documented) or drop the gate.
- **USB flashing path (2025-12-06):** `stm32flash -b 57600 -w <bin> -S 0x08000000
  /dev/cu.usbserial-*` writes the **ROM bootloader** over USART1 (entry via the BOOT0
  wire at reset). CH340 **DTR/RTS are unpopulated/unconnected** (board inspection) ⇒
  **no auto-reset**; bootloader entry is BOOT0 or SD-update only. The AVR-era XLoader
  kit in the stock packages does not apply to this board.