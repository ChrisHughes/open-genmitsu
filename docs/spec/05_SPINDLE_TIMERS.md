# 05 — Spindle, Coolant & Timer Usage

## 1. Spindle control

- **PWM output = TIM1 CH1 on PA8** (AF push-pull 50 MHz, **PWM mode 2**, init
  `FUN_08012CA4`). **ARR = 999** (1000 ticks/period); **CCR1 (0x40012C34) = duty
  0–999**, written directly by `FUN_08012DD6` (also applied per-move from the move
  descriptor inside the stepper ISR).
- **Carrier is a FIXED 1 kHz — RPM-independent.** PSC = (boot_clock/1e6) − 1 = 71
  at 72 MHz → 1 MHz tick → 1 kHz. The PSC source `*0x20000000` is the
  boot-computed timer clock in Hz (72,000,000), **not** an RPM setting. (The
  earlier "period scales with spindle speed" claim is wrong — RPM affects *duty*,
  not carrier.)
- **Duty target** computed by `FUN_08012DF4`: effective_RPM = (struct[0xA] ×
  0.01f) × block_RPM (**feed override applied**; 0.01f literal `DAT_08012F44`);
  scale **num = 1000.0f / ($30 − $31)** (float sub `FUN_08018E3E`, float div
  `FUN_08018EAE`; $30=10000, $31=0 → num=0.1); soft-float chain maps RPM → duty,
  **clamped to 1000** (100%). Motion blocks carry spindle state: block+0x12 =
  mode/dir byte, block+0x30 = u32 RPM (read by `FUN_0800F946`) — a vendor
  extension over grbl 1.1.
- **Stop = ramp-down** (not immediate): state machine @0x2000058C + ramp engine
  `FUN_0800C72C` (blocking, 50 µs steps, rates 4.0f spindle / 1.0f air, abortable
  on stop-pending). Triggers: M5/mode 0, feed-hold/e-stop safety stop, realtime
  `~` sleep; special 0x80(M4)+stop path → spindle off + air off + **stepper halt**
  + `[MSG] 0xB`. Details in Q16.
- M3 = spindle CW, M4 = CCW, M5 = stop (stock GRBL semantics), **but** on this vendor
  build M3/M4 additionally energize the **air-assist relay on PA11** (known stock quirk;
  see `03_GCODE_MCODE_SPEC.md` and `10_REBUILD_ARCHITECTURE.md` §4.1; exact
  mechanism in Q15 / `00` §7).
- **Laser ($32):** no separate pin — shares PA8/TIM1. `$32` routes: mode 0x20 +
  `$32` → speed forced 0; sets realtime detail flag 0x2000002C bit 5; laser path
  defers duty updates (skips spindle ramp/air coupling). Q14.

## 2. Timers in use — **resolved from app VT#2 (2025-12-05)**

App vector table @0x08006800, IRQ slot = 16+n:

| IRQ | Peripheral | Handler | Role (evidence) |
|---|---|---|---|
| 28 | TIM2 | `FUN_0801305C` (VT[44]=0x0801305D) | **stepper pulse generator**: PSC=0 → 72 MHz tick; clears UIF, CNT=0; **rewrites ARR (0x4000002C) = move_period−1 per move**; walks move queue `DAT_08013384`→0x20001EE4 (10×8 B) + pin descriptors `DAT_08013388`→0x20001E30 (0x14 B/axis: port masks, threshold, dir bits); dir XOR via `$3` mask (0x200000AA); **step PA2/3/4 + dir PA5/6/7 via GPIOA ODR RMW** (masks 0x1C/0xE0); enables TIM3 one-shot; applies per-move spindle duty `FUN_08012DD6`; calls `FUN_080141B6(4)` |
| 29 | TIM3 | `FUN_08013314` (VT[45]) | **step pulse-width one-shot** (RESOLVED — was [GAP]): CCR2 = `$0 × (clock/1e6)` = 720 ticks @10 µs (set in motion-start `FUN_08012F68`); ISR clears step bits `ODR = (ODR & ~0x1C) \| (mask & 0x1C)` + disables TIM3 |
| — | TIM1 | (no IRQ — PWM only) | **spindle PWM**: base 0x40012C00, **CCR1 0x40012C34** written by app (literals @0x08008538/0x08008984/0x08012F24); duty pin **PA8 = TIM1_CH1** (`04` §2); fixed 1 kHz carrier (§1) |
| 30 | TIM4 | `FUN_0800AFEA` (VT[46]=0x0800AFEB) | periodic service tick: **polls e-stop PB2 (latched safety stop, countdown 0x2000005E) + limits `FUN_0800A96E` (@0x0800B2C8)**; RX-flag poll `FUN_08008F2A`, tick read `FUN_08006E30`, panel refresh, position-band logic on `DAT_0800B14C/150/154` (thresholds 700/601/1001/1401/1800) |
| 37 | USART1 | `FUN_080124FA` (VT[53]) | grbl serial RX/TX ISR + **realtime command dispatcher** (vendor bits 0x84–0x9F, `0x18` realtime e-stop — Q22) |
| 39 | USART3 | `FUN_080184F0` (VT[55]) | panel UART ISR → 32-byte ring (`FUN_080184CC`, ring @`DAT_080188C8`, tail @`DAT_080188CC`) |
| 7 | EXTI1 | `FUN_0800B91C` (VT[23]) | **MPG pendant** — PA1 both edges, quadrature state machine → counter 0x20000030 (Q23; `04` §2) |
| 8 | EXTI2 | `0x0800BA10` | e-stop PB2 — handler discards level; TIM4 tick is authoritative (Q17) |

No SPI1/SPI2 IRQs are used in the app → SD card is **polled**, not interrupt-driven.
(EXTI1/EXTI2 **are** used — MPG + e-stop; the earlier "no EXTI IRQs" claim was wrong.)

> RESOLVED (dirty-agent pass): `DAT_08013384/88` are **runtime RAM tables built by
> the motion planner** (not `.data` init) — contents can't be dumped from flash;
> layout decoded from the ISR (above + Q10). Step/dir/enable pin map now in `04` §2.

## 3. Coolant / pump

- Flood bit (M8/M9 or coolant control) drives the PA11 opto chain.
- **M7 (mist) is unsupported** (error code 0x14 "unsupported command") — vendor removed
  the mist channel entirely. **[VENDOR]** (see `03`).

## 4. Rebuild implications

- Keep TIM assignments as discovered (needed for identical pin behavior).
- Make the M3/M4→pump coupling a **config flag** (default: off, matching patched v2 intent
  if we reproduce the patched behavior; default upstream would couple coolant to M8).