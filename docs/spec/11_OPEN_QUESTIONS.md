# 11 — Open Questions & Resolution Plan

| # | Question | Why it matters | Resolution path | Status |
|---|---|---|---|---|
| Q1 | Where are `$` settings persisted? (app reportedly never writes flash) | rebuild storage layer; "settings survive update" claim | **RESOLVED 2025-12-05:** app's own FMC driver writes 1 KB page @ `0x0801E000` (magic 0x0B, running-sum checksum, RAM mirror `DAT_08009554`); see `08` | **resolved** |
| Q2 | Complete GPIO pin map (steps/dir/limits/probe/spindle-enable/panel keys/LCD) | rebuild pin-config table; offline UI spec | **MOSTLY RESOLVED 2025-12-06:** safety inputs closed (PB4 E-stop NC, PB6/7/8 limits, PC0 probe); axis letters confirmed live (X=gantry, Y=table, Z=router, Z−=down); Z limit at top of travel vs `$23` Z-home-down mismatch found (vendor homing broken); step/dir MCU pins + PA8 PWM remain | partial |
| Q3 | How does the mainboard talk to the Offline Controller (LCD/keypad/SD)? Second UART? SPI? Bit-bang? Prior analysis claimed USART2/3 sites are inert | offline UI rebuild; TX/RX-sharing claim | **PARTIAL:** USART3 is live in app (`FUN_0801852A`, GPIOB pins, NVIC IRQ 39); USART2 inert. Pin decode + panel protocol still open | partial |
| Q4 | Exact semantics of realtime chars 0x84–0xA2 | protocol spec 07 | **PARTIAL 2025-12-06:** full dispatch table extracted from ISR `FUN_080124FA` (see `07` §2); semantic names pending read of `FUN_080141B6/145FA/1460A` | partial |
| Q5 | GD32F103 system-memory (ROM bootloader) address | `$B` jump-to-ROM hook | **RESOLVED operationally 2025-12-06:** `stm32flash -b 57600 -S 0x08000000` over USART1 writes via the ROM bootloader (BOOT0-wire entry) — `Programming in bootloader.md`. Rebuild `$B` will jump to **our own** bootloader (GD32 sys-mem address optional, datasheet) | **resolved** |
| Q6 | CH340 auto-reset network (DTR#/RTS#→BOOT0/NRST) present? | zero-solder bootloader entry | **RESOLVED 2025-12-06 (board inspection):** DTR/RTS unpopulated/unconnected ⇒ no auto-reset; entry = BOOT0 wire or SD update | **resolved** |
| Q7 | ESP32 wireless controller protocol: how does it bridge WiFi↔USART1, and does it collide with the control-header UART? | PLAN.md claim check; host-messaging feature design | **MOSTLY RESOLVED 2025-12-05:** ESP32 = JSON-RPC (TCP 10086) ↔ GRBL UART client @115200; docks on control header ⇒ shares USART3 with panel (not USART1); see `09`. Residual: continuity test | partial |
| Q8 | Free-flash budget for rebuild features (ATC, host messaging) | rebuild layout | **RESOLVED 2025-12-05:** app ends 0x0801AA02; ~13.6 KB free in slot + ~3.6 KB tail; settings page 0x1E000; flag word 0x1F108; see `10` §5 | **resolved** |
| Q9 | Spindle PWM hardware details (TIM2 channels, freq, enable pin) | spindle driver rebuild | **MOSTLY RESOLVED 2025-12-06:** spindle PWM = **TIM1 CH1 on PA8** (CCR1 0x40012C34 written by app; no TIM1 IRQ); TIM2 = stepper; TIM4 = tick; duty cfg struct @0x08012F38/3C computes PSC/ARR — exact freq pending | partial |
| Q10 | What exactly does the offline panel coolant toggle wire to (PA11?) and menu key matrix | UI rebuild | `FUN_0800FB1E` region + keypad scan code | open |
| Q11 | M7 genuinely absent or just error-0x14 path mis-decoded? | protocol spec | parser re-check | open |
| Q12 | Does the stock updater's `FUN_08002234` (4-byte flag write) matter? | bootloader spec | callgraph | open |

**Method note:** every "answer" added to the specs must cite an artifact (address + output
file, or measurement). No speculation enters the specs; speculation lives here.

## Assumptions & ambiguity ledger ("what we don't know")

Deliberate assumptions, each with a closure path. Nothing below may silently enter the
rebuild code; each must be resolved or consciously accepted at build time.

| # | Assumption / ambiguity | Where it bites | Closure path |
|---|---|---|---|
| A1 | `planner.c`/`motion_control.c` math is stock upstream | accel/junction behavior parity | diff decompiled math vs upstream, or bench parity tests |
| A2 | Step/dir MCU pins per axis: PA2=X step (trace), PA4+PA15=Y pair, PA5=Z signal, PA6/PA7=panel HC245 bus, PA3=software-active but board-NC (variant-shared firmware?), PA15=transistor+opto to Y. Missing X/Z second signals (PB1/PB9/PA0/PA1?) unresolved; `FUN_08013634` copies masks `<<8` from planner block-queue | stepport driver | opto-LED test per `04` §4b (flash=step, flip-on-direction=dir); probe PB1/PB9/PA0/PA1 |
| A14 | **Z direction inverted on this machine** (operator inverts Z in Candle for stock fw). Stock `$3=2` inverts X+Y only ⇒ Z dir wiring/mapping differs from config; open-fw board profile must fix Z dir (settings or board_config) | spindle/step dir correctness | bench-test Z direction on open firmware; set `$3`/board profile accordingly |
| A3 | Spindle PWM = TIM1_CH1/PA8; **frequency is dynamic** (ARR=999 fixed, PSC computed at runtime from rpm struct @0x08012F38/3C; `FUN_080082E0` writes PSC=cfg[0], ARR=cfg[2]) | spindle driver | rebuild must replicate dynamic PWM or consciously pick a fixed carrier |
| A4 | Realtime flag-bit semantics: consumers located (`FUN_0800BAE4` main consumes+clears words A/B/C; `FUN_0800F49A` panel processor consumes B/C); bit names still inferred, not proven | protocol docs only | char→bit table is authoritative for interop; naming optional, low priority |
| A5 | USART3 handshake payload / `0xB0` / panel byte protocol unknown | vendor-panel interop only | sniffer capture or Xtensa-side ESP32 analysis; out of scope v1 |
| A6 | ~~ESP32 docks on control header~~ corrected: sold unit plugs into **USB** (shares USART1 with host); unpopulated "wifi module" header (GND/3.3V/TX/RX) ≈ USART3 footprint | G1 claim check | optional 2-min continuity check wifi-header↔PB10/11 |
| A7 | Settings page field offsets (which byte = which `$`) | storage interop (out of scope v1) | dump live page after `$$` changes |
| A8 | Update flag word @0x1F108 semantics | bootloader spec | trace bootloader table consumers |
| A9 | ~~Two struct copies~~ **RESOLVED via Ubuntu-era disasm (`ghidra_analysis_output11.txt`)**: single modal struct @0x2000054C via two literal aliases (0x08009948 / 0x08009D30) | parser commit path | closed — see `03` §1b |
| A10 | GD32F103 registers treated as STM32F103-compatible | HAL port | per-bit datasheet check (GD32 UM) |
| A11 | Bootloader-region behavior from prior session (not re-verified this pass) | `01` | re-run extraction callgraph on bootloader region |
| A12 | ~~Status chunking benign~~ **RESOLVED 2025-12-06:** Candle (stock-package host) works against the board with chunked reports | host apps | closed |
| A13 | Panel bus (HC245) data-line map + step/dir pairing (PA4 vs PA15; X/Z second signals on PB1/PB9?) incomplete | stepport + panel drivers | probe round: PB1/PB9/PA0/PA1 during jog; Y direction-flip observation; HC245 lines |
| A15 | ~~GD32F103 part marking unknown~~ **RESOLVED 2026-12-06: chip = GD32F103CBT6** (markings: GD32F103 / CBT6 / GD18E92 / DJ2507 / Gigadevice / ARM) = **128 KB flash / 20 KB SRAM**, LQFP48. No 256K part ⇒ spike **option C is off the table**; the 96,256 B app slot is a hard ceiling | flash map, D-3 base decision | closed — **D-3 = option A (lean firmware, grblHAL as reference)**; 20 KB SRAM is also tight for grblHAL (88–89% with SD), reinforcing lean |
| A16 | **grblHAL size verdict** — master cannot fit the 96,256 B app slot on 128K (169,192 B core / 193,428 B with SD at -Os+LTO+trim = 1.76×/2.01× budget; file-level trimming saves 0 B — gc-sections already strips those; upstream 2023 full build left "500 bytes" on the whole 131,072 B chip; master has no C8/128K Eclipse config and no C8 ld) | D-3 base platform | `docs/spike_grblhal_size.md` (harness: `spike/Makefile` + `spike/open3018_spike.ld`); user picks option A–D; gated by A15 |
| A17 | **Stock `firmware.bin` (97,280 B) covers 0x6800–0x1E400 — includes the settings sector @0x1E000**; whether the vendor updater preserves or clobbers settings across an SD update is unverified | update contract (`01` §6) | our image = exactly 0x6800–0x1DFFF (96,256 B), settings region untouched; bench-verify with `$$` diff across an SD update on the stock bootloader |