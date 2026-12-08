Direction convention (live, 2025-12-06): **Z− = down toward workpiece**; the Z limit
switch is at the top of travel, so a Z+ jog of 2 mm latched it. After moving the head
−6 mm the `Pn:Z` bit cleared and the machine returned to Idle. Final bench position
after the session: MPos 2, 2, −4.
# 04 — Pinout / GPIO Map

> GD32F103C8T6-equivalent pin usage. **[VENDOR]** facts from board photos + binary
> evidence; **[TBD]** rows are filled from `xrefs_periph.txt` / `decompiled_all.txt` in
> the next pass (Q2).

## 1. Confirmed pins

| Pin | Function | Evidence |
|---|---|---|
| **PA11** | Air-assist / pump relay driver (M3/M4 spindle bits energize it) | photo `IMG_2009.png` (header→MOSFET→transistor→opto→PA11) + `05_SPINDLE_TIMERS.md` |
| **PA11/PA12** | repurposed as USB D-/D+ when USB serial mode active | board photo (BOOT0 wire soldered; USB pads) **[TBD exact]** |
| USART1 TX/RX | CH340 USB-serial + control header | `SD_FLASHING_GUIDE.md`, board photo |
| BOOT0 | manual bootloader entry (soldered wire) | board photo |

## 2. Decoded provisional map (2025-12-06, from GPIO-writer call sites)

Descriptor encoding (decoded from `FUN_080077E8`): word0 = pin mask, config byte
`0x10|w1=3` = output PP 50 MHz, `0x18|w1=3` = AF push-pull 50 MHz, `0x48` = input
pull-up (side-effect ODR=1), `0x28` = input pull-down (ODR=0).

| Pin | Config | Function | Evidence (init site) | Confidence |
|---|---|---|---|---|
| PA8 | AF-PP 50 M | **spindle PWM — TIM1_CH1** | `FUN_08012F??` @decomp 14198; TIM1 (0x40012C00) + **CCR1 0x40012C34** written by app (literals @0x08012F24, 0x08008538/8984) | high |
| PA9 | AF-PP 50 M | USART1 TX (CH340) | `FUN_0800B780` mask 0x200 | high |
| PA10 | AF-PP 50 M | USART1 RX (CH340) | `FUN_0800B780` mask 0x400 | high |
| PA11 | output PP | **air assist / pump relay** (stock M3/M4+M8 coupled) | `FUN_0800936A` mask 0x800 cfg 0x10; `FUN_0800935C` clears; `FUN_080093B6` reads | high |
| PA2/PA3/PA4 | output PP | **step X/Y/Z** (stepper ISR drives via GPIOA ODR RMW, mask 0x1C) | `FUN_0801350A` mask 0x001c; ISR `FUN_0801305C` ODR writes | high |
| PA5/PA6/PA7 | output PP | **dir X/Y/Z** (stepper ISR ODR RMW, mask 0xE0; `$3` invert via XOR 0x200000AA) | `FUN_080133F0`/`FUN_080133A0`; ISR ODR writes | high |
| **PA15** | output PP | **stepper/driver ENABLE** — driven at motion start `FUN_08012F68`: level = `$4` ("stepenable invert", flag bit 2). JTDI pin → needs SWJ release. Board routing **owner-confirmed 2026-12-08**: PA15 = stepper-opto enable rail, no motion without it (superseded "second Y" trace was a misread); firmware intent = enable | `FUN_08012F68` BSRR/BCR 0x8000; rodata name @0x080114E0 | high (fw intent) |
| **PA0/PA1** | input (EXTI) | **MPG pendant quadrature** — PA1 = EXTI1 both edges IRQ7, handler `FUN_0800B91C` reads PA0+PA1 → state bytes 0x20000070/71 + signed counter 0x20000030 → consumed by `FUN_080121D6` as `$J=G91` jog delta | EXTI init + handler decode (Q23) | high |
| PB1 | output PP | aux output candidate (buzzer/relay?) | `FUN_08015544` mask 0x0002 | low |
| PB3 | input pull-up | **probe** (see §3; `$6` invert) — edge-detect `FUN_0800D204` | `FUN_0800D1D8` mask 0x0008 | high |
| PB4/PB5 | input | **panel keys** (scanned in `FUN_080121D6`, masks 0x10/0x20) | @13546/13568 | med |
| PC13/14/15 | input | **panel keys** (masks 0x2000/0x4000/0x8000) | @13475-13536 | med |
| PA12 | input | **panel key** (mask 0x1000) | @13499/13557 | med |
| PB6/7/8 | input pull-up ×3 | **limit X/Y/Z** — confirmed in §3 | `FUN_0800A934` mask 0x01C0 | high |
| PB9 | output PP | aux output (2nd CS? power?) | `FUN_0801473C` mask 0x1200 | low |
| PB10 | AF-PP 50 M | USART3 TX (panel/wireless header) | `FUN_0801852A` mask 0x400 | high |
| PB11 | input pull-up | USART3 RX | `FUN_0801852A` mask 0x800 | high |
| PB12 | output PP | **SD card CS** (toggled in `FUN_08014768`) | `FUN_0801473C`/`FUN_08014768` | high |
| PB13 | AF-PP | **SPI2 SCK** | `FUN_080146??` @15708 mask 0xA000 | high |
| PB14 | input pull-up | **SPI2 MISO** | @15713 mask 0x4000 | high |
| PB15 | AF-PP | **SPI2 MOSI** | @15708 mask 0xA000 | high |
| PB0 | input (no pull) | unknown (near SPI init `FUN_0800AD48`) | @8531 mask 0x0001 | low |

## 3. Safety inputs — **corrected 2026-12-07** (owner LQFP48 physical trace + GD32F103xx datasheet Table 2-8 + bench verification; the original 2025-12-06 binary analysis was written against a 64-pin variant)

| Pin | Function | Evidence |
|---|---|---|
| **PB2** (LQFP48 pin 20) | **E-stop** | **Corrected 2026-12-07** — owner physically traced the E-stop opto output here; datasheet Table 2-8 (pin 20 = PB2); **bench-verified** (ES toggles on actuation). Plain GPIO (also BOOT1; irrelevant when BOOT0=0) — no JTAG release needed. *Original PB4 claim (binary `FUN_0800790E(GPIOB, 4)`) was wrong for this 48-pin board — PB4 = NJTRST (a JTAG pin), which read "held HIGH" and never responded.* |
| **PB6/PB7/PB8** | **limit X/Y/Z** (pull-up inputs, invert `$5=1` — "lims pin invert") | `FUN_0800A96E` reads GPIOB IDR, XOR `0x1C0` when `$5` clear, remaps via rodata table @0x0801AA0E = {0x40,0x80,0x100} ⇒ bit0/1/2 = PB6/PB7/PB8. **Polled in the TIM4 tick** (`FUN_0800AFEA` @0x0800B2C8) → on trip: safety stop `FUN_0800C59E` + state latch 0x2000002A=1 (cleared by reset/`$X` via `FUN_080145EE`). `FUN_0800A9B0` (EXTI pending clear lines 6/7/8 + safety stop) is **vestigial — no callers, not a vector entry**; limits are NOT EXTI-driven (only EXTI1=MPG + EXTI2=e-stop are configured). **Bench-verified working 2026-12-07** (normal 0 → triggered 1, PSU on). |
| **PB3** (LQFP48 pin 39) | **probe** input | **Corrected 2026-12-07** — owner physical trace + datasheet Table 2-8 (pin 39 = PB3) + **bench-verified** (PR toggles). *Original PC0 claim was a **phantom pin** on LQFP48 (Port C = PC13-15 only; PC0 exists on 64-pin variants) — it read floating.* **Note:** PB3's default function is JTDO (a JTAG pin) → reading it **requires the SWJ release** (SWJ_CFG=010 frees PA15/PB3/PB4). |

Live notes: vendor status reports **never include `Pn:`** (fields MPos/FS/WCO/Ov only,
chunked over serial) — limits cannot be observed over USB; E-stop loop open ⇒ constant
`[MSG:Estop is activated!]` spam until the E-stop input (PB2) is satisfied; `$X` clears once satisfied.

Corroboration (Ubuntu-era disasm, `ghidra_analysis_output11.txt` @0x0800a94a): raw
descriptor `{mask 0x01C0, w1 0x03, cfg 0x48}` → GPIOB pins 6/7/8 pull-up inputs,
independent of our decode; `output6.txt` confirms the PA11 setter cluster
(FUN_080093b0/940a/9422 ±0x800 ops).

## 4b. Board traces (user probe, 2025-12-06) — SUPERSEDED

> **Superseded 2026-12-07** by the owner's 48-pin stepper-side trace → resolved map in §4c
> + `board_config.h` (X=PA2/PA5, Y=PA3/PA6, Z=PA4/PA7 step/dir). The §4b readings PA3="NC",
> PA6/PA7="HC245", PA15="second Y" were misreads (rows kept below as history). PA2/PA3/PA4
> (the step pins) are independently corroborated by the binary's stepper init mask `0x001C`
> (PA2+PA3+PA4 PP); the binary's other stepper mask bit PA15 (`0x8000`) is not a motion pin
> on this board.

| Pin | Trace | Interpretation |
|---|---|---|
| PA2 | 6N137 opto → X stepper-driver gate | **X step** (high-speed opto = pulse line) |
| PA3 | NC on outer layers (multi-layer board; user re-probing) | **software-defined as output** (init mask 0x001C = PA2+PA3+PA4 PP) ⇒ likely inner-layer via; keep probing |
| PA4 | 817 opto → Y stepper driver | Y signal (step **or** dir; 817 = low speed) |
| PA5 | 817 opto → Z stepper driver | Z signal (step or dir) |
| PA6 | HC245 octal transceiver **OE** | offline-controller bus enable |
| PA7 | HC245 **A1** | offline-controller bus data line |
| PA15 | SOT-23 "Y1" transistor → opto → Y driver | second Y signal (dir or step) |

Consequences: **Y owns two opto signals (PA4+PA15 = step+dir)**; X and Z own one each
among the seven ⇒ the remaining X/Z signals live outside this set (candidates: PB1/PB9,
or the HC245 panel-bus lines). PA6/PA7 prove the **offline panel hangs on an HC245
bus**, not solely on USART3 (see `06` §3c). Pending: probe PB1/PB9/PA0/PA1 during
jog, and observe PA4 vs PA15 behavior during a Y direction change (dir toggles on
direction flip; step pulses during moves).

PA3 clue (2025-12-06): PA3 is configured as a PP output but is **never touched by the
BSRR/BCR helpers** (`FUN_08007942/7946`) — it is only reachable through the TIM2
pin-table path, i.e. the software treats it as an axis step/dir signal while the board
shows it NC. Most plausible: this firmware is **shared across 3018 variants** and PA3
carries a function (enable/relay/extra axis) on other variants, or an inner-layer
route exists. The opto-LED test below settles it empirically.

**Opto-LED tie-breaker (no stepper knowledge needed):** during a jog of one axis, the
*step*-line opto LED **flashes** (pulses); the *dir*-line opto LED only **changes
state when the move direction flips** and is otherwise steady. Watch each opto's LED
while jogging X, then Y (compare PA4 vs PA15), then Z; repeat Y with a +then− move to
see the dir line flip.

## 4c. Function→pin elimination table (2025-12-06)

| Function | Pin(s) | Status |
|---|---|---|
| X step | PA2 | **resolved** (6N137→X driver; binary init mask `0x001C` corroborates) |
| X dir | PA5 | **resolved** (owner 48-pin trace, 2026-12-07) |
| Y step | PA3 | **resolved** (owner trace; binary mask `0x001C` = PA2+PA3+PA4 PP corroborates) |
| Y dir | PA6 | **resolved** (owner trace) |
| Z step | PA4 | **resolved** (owner trace; binary mask `0x001C` corroborates) |
| Z dir | PA7 | **resolved** (owner trace) |
| Spindle/laser PWM | PA8 (TIM1_CH1) | resolved — **owner-confirmed 2026-12-08: PA8 SHARED by spindle motor + laser** (board trace; matches dirty-agent Q14 — no second PWM pin) (output verify pending M2 motion test) |
| Air assist / relay | PA11 | **resolved + bench-verified** (`air_assist` feature owns it; mode = board option) |
| Limits X/Y/Z | PB6/PB7/PB8 | **resolved + bench-verified** (normal 0 → triggered 1) |
| E-stop | PB2 (LQFP48 pin 20) | **resolved + bench-verified** (corrected from PB4 — see §3; PB4=NJTRST was the misread) |
| Probe | PB3 (LQFP48 pin 39) | **resolved + bench-verified** (corrected from PC0 — phantom pin on LQFP48; see §3) |
| USB serial (CH340) | PA9/PA10 (USART1 115200) | resolved |
| Wifi header / UART2 peer | PB10/PB11 (USART3 9600) | resolved |
| SD (SPI2) | PB12–PB15 | resolved |
| Offline panel bus (HC245) | **re-identify in v2** — earlier "PA6/PA7 = HC245 OE/A1" was a misread (they are Y-dir/Z-dir) | open (v2 panel work) |
| **MPG pendant** | **SUPPORTED by stock firmware — owner-verified 2026-12-07.** Mechanism probably *polled* (candidate: TIM4 tick / position-band logic, `05` §2). Pin map TBD | parity scope; open input (ledger A20) |
| PA3 | **Y step** — the old "eliminated / board-NC" was a misread of the stepper-driver opto AND-gate logic; owner re-read from the correct resistor (2026-12-07) | resolved |

**Step/dir map (owner 48-pin stepper-side trace, 2026-12-07 — authoritative; `board_config.h`
mirrors it):** X = PA2 step / PA5 dir · Y = PA3 step / PA6 dir · Z = PA4 step / PA7 dir —
a clean pattern (steps PA2/3/4, dirs PA5/6/7) that avoids all JTAG pins. The step pins
PA2/PA3/PA4 align with the binary's stepper GPIO init mask `0x001C` (PA2+PA3+PA4 PP) —
independent corroboration. Polarity/swap knobs + Z-dir inversion (A14) remain pending
motion-verify (T2). The TIM2 ISR pin-table (`DAT_08013384/88`) contents stay a binary-side
open item; the physical map above is what the rebuild uses.

## 4. Confirmed by decompilation (2025-12-05)

| Pins | Function | Evidence |
|---|---|---|
| **PB10** | USART3 TX | `FUN_0801852A`: GPIOB descriptor mask `0x400` + config byte 0x18 |
| **PB11** | USART3 RX | `FUN_0801852A`: mask `0x800` + config byte 0x48; RXNEIE + NVIC IRQ 39; ISR `FUN_080184F0` → 32 B ring |

Step/dir/limit pins are driven through **descriptor tables** resolved at runtime from
`DAT_08013384` (8 B/axis) and `DAT_08013388` (0x14 B/axis: pin mask, dir-XOR mask @+0x10,
shift @+5) by the TIM2 ISR `FUN_0801305C`. The tables live in `.data`/rodata; resolving
their initializer values is the remaining step for the full pin map (Q2).

## 5. Method to complete (remaining)

Live bench (2025-12-06, `analysis/bench_seq.py`): `$J=G91{X,Y,Z}5F600` all ack `ok`
and advance MPos per axis ✔. `$H` homing → **ALARM:9 + board reset** (homing-fail on
this bench; suspect 24 V rail sag under stepper load or limit wiring) — homing not
usable for pin mapping here. Axis order (letter→motor) awaits operator observation of
the jog sequence; step/dir MCU pins remain the candidate set above.

Live bench on the **real controller** (2025-12-06, 1 mm @300 mm/min jogs, operator
observing): **X = gantry, Y = table, Z = router** — axis letters match physical axes.
`Pn:` appears in the status report **only when a limit is active** (else omitted).
**Anomaly:** Z+ jog of 2 mm triggered the Z limit (`Pn:Z`, ALARM:3) ⇒ the Z limit
switch sits at the **top** of travel, while `$23` bit2=0 makes Z home **down** —
vendor homing direction contradicts the installed switch (matches ALARM:9 homing
fails). Rebuild must make homing direction + switch placement configurable and
consistent (see `10` §4b).

1. Dump `.data` init values for `DAT_08013384/88/8C` (needs linker map; can locate by
   scanning image for self-referential pointer tables in rodata).
2. Cross-check with PCB silkscreen photos.
3. Record final table here with per-pin cite.