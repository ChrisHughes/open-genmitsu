# 05 — Spindle, Coolant & Timer Usage

## 1. Spindle control

- **PWM stop path:** writing to the TIM2 register block (`0x40000000`+ region; stop
  handler at `0x08013038` per earlier notes) halts PWM output. **[VENDOR]**
- **Duty computation is software:** the "PWM duty / start" functions compute duty as pure
  state (no direct timer write in the duty fn) — actual hardware output is switched via
  GPIOA BSRR writes. Interpretation: the spindle driver on this board receives a
  **GPIO-level on/off + the PWM is generated elsewhere (driver board)**, or TIM2 runs
  free-running and the GPIO gates it. **[TBD Q9]**
- M3 = spindle CW, M4 = CCW, M5 = stop (stock GRBL semantics), **but** on this vendor
  build M3/M4 additionally energize the **air-assist relay on PA11** (known stock quirk;
  see `03_GCODE_MCODE_SPEC.md` and `10_REBUILD_ARCHITECTURE.md` §4.1).

## 2. Timers in use — **resolved from app VT#2 (2025-12-05)**

App vector table @0x08006800, IRQ slot = 16+n:

| IRQ | Peripheral | Handler | Role (evidence) |
|---|---|---|---|
| 28 | TIM2 | `FUN_0801305C` (VT[44]=0x0801305D) | **stepper pulse generator**: clears UIF (`_DAT_40000010 &= 0xfffe`), walks axis descriptor tables `DAT_08013384` (8 B/axis) + `DAT_08013388` (0x14 B/axis pin entries), dir XOR via `*DAT_0801338C`, CCR writes; calls spindle fn `FUN_08012DD6` and `FUN_080141B6(4)` |
| 29 | TIM3 | 0x08013315 (VT[45]) → `FUN_08013314` | **[GAP]** not in function inventory (tiny/merged); CCR2 @0x4000042C written by init `FUN_080133A0`/`FUN_080133F0` region |
| — | TIM1 | (no IRQ — PWM only) | **spindle PWM**: base 0x40012C00, **CCR1 0x40012C34** written by app (literals @0x08008538/0x08008984/0x08012F24); duty pin **PA8 = TIM1_CH1** (`04` §2) |

**PWM frequency is dynamic [VENDOR]:** `FUN_080082E0` (timer cfg writer) stores
PSC = cfg[0], ARR = cfg[2]; the spindle init passes **ARR = 999** (1000 ticks per
period) and **PSC = (rpm_struct_num / rpm_struct_den) − 1** computed at runtime
(@0x08012F38/3C). ⇒ period length scales with spindle speed rather than a fixed
carrier. Rebuild choice: replicate dynamic PWM, or fix a carrier (e.g. 20 kHz) and
vary duty only — document as a deliberate delta.
| 30 | TIM4 | `FUN_0800AFEA` (VT[46]=0x0800AFEB) | periodic service tick: RX-flag poll `FUN_08008F2A`, tick read `FUN_08006E30`, position-band logic on `DAT_0800B14C/150/154` (thresholds 700/601/1001/1401/1800) |
| 37 | USART1 | `FUN_080124FA` (VT[53]) | grbl serial RX/TX ISR |
| 39 | USART3 | `FUN_080184F0` (VT[55]) | panel UART ISR → 32-byte ring (`FUN_080184CC`, ring @`DAT_080188C8`, tail @`DAT_080188CC`) |

No SPI1/SPI2/EXTI IRQs are used in the app → SD card is **polled**, not interrupt-driven.

> Remaining for Q9: resolve `DAT_08013384/88` table contents (RAM `.data` init values →
> rodata pin tables) to finish the step/dir/enable pin map in `04`.

## 3. Coolant / pump

- Flood bit (M8/M9 or coolant control) drives the PA11 opto chain.
- **M7 (mist) is unsupported** (error code 0x14 "unsupported command") — vendor removed
  the mist channel entirely. **[VENDOR]** (see `03`).

## 4. Rebuild implications

- Keep TIM assignments as discovered (needed for identical pin behavior).
- Make the M3/M4→pump coupling a **config flag** (default: off, matching patched v2 intent
  if we reproduce the patched behavior; default upstream would couple coolant to M8).