# 07 — Serial Protocol

> USART1 @ 115200 8N1 to the CH340 USB-serial. The line carries: stock GRBL streams
> (realtime chars, status, responses), the vendor offline-controller UI traffic, and the
> vendor's realtime extension chars.

## 1. Line discipline

- Baud 115200, 8N1 — **code-confirmed**: main calls `FUN_0800B780(0x1C200)`
  (0x1C200 = 115200). **[VENDOR]** same as stock GRBL.
- Realtime chars are processed **inside the RX ISR** (upstream `serial.c` design) — the
  vendor keeps this (needed for offline-controller responsiveness). **[TBD verify in decompile]**

### Live capture (2025-12-06, CH340 on /dev/cu.usbserial-10, `analysis/usb_probe.py`)

- Boot/hold state spam: `[MSG:Estop is activated!]\r\n` repeated continuously while the
  E-stop input is active; commands (`$X`, `$$`) are not answered until it clears.
- Status reply while alarmed: `<Alarm|MPos:0.000,0.000,0.000|FS:0,0>` — note **no
  `WPos:`/`Pn:` fields in Alarm state** (matches the fragment inventory).
- Realtime `?` is answered even in Alarm (status request works), confirming the ISR
  dispatch table above.

## 2. Realtime character set — **extracted from USART1 RX ISR `FUN_080124FA`**

RX ISR dispatch (RXNE path; only when the "serial mode" word @`DAT_080126A0` == 4):

| Char | Action | Note |
|---|---|---|
| `0x18` | `FUN_0800C59E` | feed-hold / XSTOP (upstream-compatible) |
| `?` | `FUN_080141B6(1)` | status report request (upstream-compatible) |
| `!` | `FUN_080141B6(8)` | vendor action bit 8 |
| `~` | `FUN_080141B6(2)` | vendor action bit 2 |
| `0x84` | `FUN_080141B6(0x20)` | vendor bit 0x20 |
| `0x85` | `FUN_080141B6(0x40)` (gated by flag @+0x20) | vendor bit 0x40 |
| `0x90`–`0x97` | `FUN_080145FA(1,2,4,8,0x10,0x20,0x40,0x80)` | 8-way bit setter (overrides/jog family) |
| `0x99`–`0x9B` | `FUN_0801460A(1,2,4)` | bit setter |
| `0x9C`/`0x9D`/`0x9E` | `FUN_0801460A(8,0x10,0x20)` | bit setter |
| `0xA0` | `FUN_0801460A(0x40)` | bit setter |

In a second mode (`DAT_080126A0 == 1`) only `?` is honored; all other bytes go to the
GRBL parser (`FUN_08012092`). TX side pops a 128-byte ring (`DAT_080126B4`).

⇒ The vendor **redefined** the realtime set (upstream's `0x84/0x85/0x90–0x9A` semantics
do not carry over verbatim); `0x98`, `0x9F` are absent. Semantic names for the
`FUN_080141B6/145FA/1460A` bits remain **[TBD Q4]** — read those three functions next;
the *table above is complete and authoritative* for interop.

**Flag-word mechanics (2025-12-06):** the three setters are OR-into-flag-word helpers:
`FUN_080141B6` → byte @RAM `0x20000029` (bits: 1=status, 2=`~`, 8=`!`, 0x10=0x18-hold,
0x20=0x84, 0x40=0x85); `FUN_080145FA` → `0x2000002B` (bits 1…0x80 from `0x90–0x97`);
`FUN_0801460A` → `0x2000002C` (bits from `0x99–0xA0`). `FUN_0801461A/14622` clear words
B/C. The `0x18` handler `FUN_0800C59E` additionally **kills the air-assist output**
(`FUN_0800935C` clears PA11) and stops the spindle path — feed-hold is air-safe on stock.
Consumers of the words were not resolvable by literal-scan (inlined loads); naming stays
[TBD Q4], but the char→bit table above is complete for interop.

## 3. Status report format (vendor) — resolved from strings

Report fragments in the image (0x08011F70–0x08011FEC):

- states: `Idle`, ` Hold:`, `Home`, `Alarm`, `Check`, `Door:`, `Sleep`
- fields: `" |MPos:"`, `|WPos:`, `|Bf:`, `|FS:`, `|Pn:`, `|WCO:`, `|Ov:`

So the wire format is upstream-shaped — **code-derived (dirty-agent pass, report
builder @~0x08011C8x):** `<` + state + `|WPos:` **or** `|MPos:` (3 floats — `$10`
bit 0 selects; WPos = MPos − work-offset) + [`$10` bit 1: `|Bf:` rx,tx] + `|FS:`
(3 values) + `|Pn:` (X/Y/Z/P letters — **only when limits/probe active**) +
`|Ov:` (3 override bytes = state[8/9/10]) + [`|A:` + 'S' when the spindle/air
alarm flags are set] + `|WCO:` + `>` terminator. The earlier
`<state>|MPos:x,y,z|WPos:x,y,z|...` transcription (both position fields at once)
was wrong — MPos/WPos are **exclusive** per `$10` bit 0. **`|A:` DOES exist**
(@0x08011FF4; emitted with 'S' on the alarm flag) — the "no `|A:` fragment" claim
was wrong; alarm is both a *state* and an `|A:` flag. States: `Idle`(0),
`Alarm`(1), `Check`(2), `Home`(4), `Run`(8), ` Hold:`(0x10), `Jog`(0x20),
`Door:`(0x40), `Sleep`(0x80) — bitmask state byte, cross-validated with the panel
display in the TIM4 tick. Alarm-state trimming observed: `<Alarm|MPos:0.000,
0.000,0.000|FS:0,0>` (no WPos/Pn). `[MSG:` prefix string exists at 0x080116E0;
codes 0xB = "Restoring spindle...", 0xC = "Estop is activated!".

## 3b. Multi-UART HAL [VENDOR]

- UART base table at `0x08009348–0x0800935C`: USART1 `0x40013800`, USART2
  `0x40004400`, USART3 `0x40004800`, UART4 `0x40004C00`, UART5 `0x40005000`.
- `FUN_08008F54` clock-gates the selected UART (USART1 via APB2ENR bit 0x4000;
  USART2/3/UART4/5 via APB1ENR 0x20000/0x40000/0x80000/0x100000).
- `FUN_08008FDA` computes BRR (OVER8 bit 15 in CR1); `FUN_0800910A` enables the IRQ.
- **USART1** driver: `FUN_080124FA` (the grbl serial port).
- **USART3** is initialized by the app: `FUN_0801852A` → GPIOB pin descriptors +
  UART config + **NVIC IRQ 39 (USART3)** enabled. USART2 is *not* initialized in the
  app (table entry only). ⇒ The live second UART is **USART3** (candidate offline-panel
  transport, Q3). Exact PB pins: descriptor bytes 0x18/0x48 in `FUN_0801852A` —
  **[TBD pin decode]**.

## 4. Settings ($-commands)

Full stock `$`/`$$` help present in strings (`settings.txt` evidence): `$0`–`$132` plus
vendor additions. **Live values (dirty-agent pass, flash mirror @0x1E037 + `08` §5):**
**`$10=1`** (status report mask — the `settings.txt` capture's `$10=3` is a stale/
different state; the live page and Dec-6 capture both say 1), `$11=0.010`/`$12=0.002`
(junction deviation / arc tolerance), `$21=1`/`$22=1` (hard limits + home cycle),
`$27=2.0` (homing pull-off — the old "`$27=1` limit enable" note conflated `$21`).
Full byte→$ map + `$4/$5/$6` meanings (match grbl 1.1h natively — not renames): `08_STORAGE_SETTINGS.md` §2b.

**`$10` bit meanings (from the report builder):** bit 0 = MPos-vs-WPos select
(1 → `|MPos:`, 0 → `|WPos:`); bit 1 = `|Bf:` buffer block enable. Live `$10=1` →
MPos reported, no Bf block.

## 5. Vendor serial traffic (offline controller) — jog injection found

Panel jog moves are injected into the GRBL core as **standard `$J=` commands**:
format strings `$J=G91X...F...` variants at 0x0800D664/0x0800D67C/0x0800D68C/0x0800D6A0
and 0x0801242A (`…$J=G91%c%.3fF%.f`), consumed by the event processor path
(`FUN_08019704` = line/queue writer). ⇒ The vendor UI does **not** bypass GRBL motion
control; it reuses jog mode. Rebuild can keep this pattern (clean-room: same idea,
our own framing).

The offline controller dialogues over this UART with **vendor-proprietary messages**
(`FUN_0800F49A` event processor, `FUN_0800F946` state applier, `FUN_0800F6F6` parser).
Observed ASCII in strings (menu labels) suggests the panel renders menus locally and the
MCU is a *state server*: positions, overrides, alarms, jog commands, spindle RPM,
probe cycles. Protocol framing **[TBD Q3]** — likely line-based text commands similar to
`M`-code injection plus binary state blocks.

## 6. Update stream

See `01_BOOTLOADER_AND_UPDATE.md`: the *bootloader* consumes the SD update
protocol (always probes SD root for `firmware.bin` on every boot).

**CORRECTION (dirty agent, 2026-12-10 — Section H/S5):** the earlier claim that
"the app forwards UPDATE requests to the bootloader via flash flag + reset" is
**wrong**. The app's only AIRCR writer (`FUN_08006B08`, `*0xE000ED0C =
0x05FA0000 | param`) is called 3× with 0x500/0x300/0x300 — **SYSRESETREQ/
VECTRESET are never set**; no IWDG/WWDG references; no app-side 0x1F108 writes.
The stock app cannot reset the MCU and has no update-forwarding path. The
bootloader's always-probe design fully explains the owner's copy+power-cycle
workflow (note O2). Our "upload → NVIC_SystemReset → bootloader flashes" flow is
a **new extension** — the rebuild must add the reset itself. Evidence:
`17_SD_FILE_IO_AND_UPLOAD.md` §9–10; `DIRTY_AGENT_QUESTIONS.md` §H/S5.