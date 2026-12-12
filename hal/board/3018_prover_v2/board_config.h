/*
  board_config.h — board profile: GD32F103CBT6 "3018-ProVer-V2"-class controller.

  Hardware-agnostic base policy (docs/spec/10 §4b/§4c): all machine/MCU
  specificity lives here; feature/driver code reads *capabilities*, never pin
  literals or peripheral bases. A new machine = a new hal/board/<board>/
  profile with zero feature edits.

  Pin assignments cite docs/spec/04_PINOUT_GPIO_MAP.md. The step/dir split is
  RESOLVED (T1, owner 48-pin trace — see the Step/dir section below); the
  per-axis STEP_PIN/DIR_PIN + polarity + SWAP_STEP_DIR knobs keep a wrong
  split a one-line config flip, never a wiring guess (spec 10 §4b safety net).

  Pure #defines (no register types) so this header compiles on the host for
  unit tests as well as on the target.

  Part of open-genmitsu. GPLv3.
*/
#ifndef BOARD_CONFIG_H
#define BOARD_CONFIG_H

/* ---- MCU identity / resources (ledger A15: GD32F103CBT6 confirmed) ---- */
#define BOARD_NAME        "3018-ProVer-V2 (GD32F103CBT6)"
#define BOARD_MCU         "GD32F103CBT6"
#define BOARD_FLASH_BYTES 131072   /* 128 KB */
#define BOARD_SRAM_BYTES  20480    /* 20 KB */
#define BOARD_AXIS_COUNT  3

/* App slot behind the vendor bootloader (docs/spec/00 §3, 01 §6): */
#define BOARD_APP_FLASH_ORIGIN 0x08006800UL
#define BOARD_APP_SLOT_BYTES   96256UL   /* 0x17800: 0x08006800..0x0801DFFF */

/* ---- Feature capabilities (grblHAL-style capability flags) ---- */
#define BOARD_HAS_LIMITS       1
#define BOARD_HAS_PROBE        1
#define BOARD_HAS_ESTOP        1
#define BOARD_HAS_SPINDLE_PWM  1
#define BOARD_HAS_AIR_ASSIST   1
#define BOARD_HAS_SD           1   /* SD-read enablement: offline controller is on the
                                      bench (owner 2026-12-10); SPI2 PB12..15 read-only
                                      (spec 17 §2 / 10 §4-item-9 — no app-side SD write) */
#define BOARD_HAS_PANEL        1   /* offline panel being enabled (M5): LCD + keys (spec 18) */
#define BOARD_HAS_HOSTLINK     0   /* v2 */
#define BOARD_HAS_ATC          0   /* M6/T-codes deferred to post-parity (owner 2026-12-07); rich ATC = v3 */

/* ---- Safety / IO pins ----
   Limits per spec 04 §3 (PB6/7/8 — verified working on the bench).
   E-stop + probe CORRECTED per owner's LQFP48 physical trace + datasheet
   Table 2-8 (2026-12-07): spec 04 §3 had them wrong for this 48-pin board. */
/* Limit switches X/Y/Z — pull-up inputs, inverted ($5=1, NC switches). */
#define BOARD_LIMIT_X_PORT 'B'
#define BOARD_LIMIT_X_PIN  6
#define BOARD_LIMIT_Y_PORT 'B'
#define BOARD_LIMIT_Y_PIN  7
#define BOARD_LIMIT_Z_PORT 'B'
#define BOARD_LIMIT_Z_PIN  8
/* E-stop — PB2 (LQFP48 pin 20). Owner physically traced the E-stop opto here
   and confirmed against the GD32F103xx datasheet Table 2-8 (2026-12-07).
   Spec 04 §3 had PB4 — wrong for this board (PB4 = NJTRST, a JTAG pin, which
   is why it read "held HIGH" and never responded). PB2 is a plain GPIO (it also
   serves as BOOT1, irrelevant when BOOT0=0), so NO JTAG release is needed.
   Polarity owner-bench-verified 2026-12-10 (actuation test): ACTIVE-LOW — a
   press pulls PB2 LOW (falling edge); rest is HIGH (pull-up). estop_gd32.c arms
   EXTI2 falling-edge + treats pin-LOW as engaged. */
#define BOARD_ESTOP_PORT   'B'
#define BOARD_ESTOP_PIN    2
/* Probe — PB3 (LQFP48 pin 39). Owner-traced + datasheet-confirmed (2026-12-07).
   Spec 04 §3 had PC0 — a PHANTOM pin on LQFP48 (Port C = PC13-15 only), which
   is why it read floating. CRITICAL: PB3's default function is JTDO — a JTAG
   pin — so reading it REQUIRES the SWJ release (gpio_release_debug_pins,
   SWJ_CFG=010 frees PA15/PB3/PB4; [diag] confirms 010 took). Bench-verify
   pending: PR should toggle on actuation. */
#define BOARD_PROBE_PORT   'B'
#define BOARD_PROBE_PIN    3
/* Spindle / laser PWM — PA8 (TIM1_CH1). Owner-confirmed 2026-12-08 (board trace): PA8 is SHARED by the
   spindle motor (via the XL1509 buck) and the laser; $32 laser mode changes duty
   semantics, not routing (no second PWM pin exists — dirty-agent Q14). Laser 12 V
   rail is shared with the air-assist pump. */
#define BOARD_SPINDLE_PWM_PORT 'A'
#define BOARD_SPINDLE_PWM_PIN  8
/* PWM output polarity (spec 05: vendor fw uses "PWM mode 2"). The driver's net
   behaviour is high-duty-proportional-to-CCR with duty 0 = load OFF for EITHER
   setting — this knob only selects which pin level is the load-OFF level:
     0 = active-high (CC1P=0): duty 0 drives the pin LOW  (DEFAULT; matches the
         driver's native PWM-mode-1 config + the usual active-high spindle/laser
         enable).
     1 = active-low  (CC1P=1): duty 0 drives the pin HIGH — for a board whose
         spindle/laser enable is inverted.
   BENCH-VERIFIED 2026-12-08 (spindletest on the real machine: higher duty = more
   speed, `o` = off — the active-high signature; INVERT=0 is CORRECT, no flip
   needed — see docs/bench_evidence.md). The flip-to-1 escape hatch stays for any
   future board that shows INVERTED power (S-min fast / S-max slow, or runs on an
   OFF command) — a one-line config change, no code edit (spec 10 §4b "config,
   not guesses"). */
#define BOARD_SPINDLE_PWM_INVERT 0
/* Air-assist / direction-reverse relay — PA11. */
#define BOARD_AIR_ASSIST_PORT 'A'
#define BOARD_AIR_ASSIST_PIN  11

/* ---- MPG pendant — PA0/PA1 quadrature, interrupt-driven (dirty-agent Q23,
   closes ledger A20's input side; owner photo: DB9 "MPG" connector, left edge).
   Stock: EXTI1 on PA1 both-edges (IRQ7) -> FUN_0800B91C quadrature state machine
   -> signed counter @0x20000030 -> consumed as a $J=G91 incremental jog delta
   (FUN_080121D6). PA0 = channel A, PA1 = channel B (EXTI source). DB9 pinout +
   pendant model pending (owner's pendant arrives ~2026-12-10). */
#define BOARD_HAS_MPG 1
#define BOARD_MPG_A_PORT 'A'
#define BOARD_MPG_A_PIN  0
#define BOARD_MPG_B_PORT 'A'
#define BOARD_MPG_B_PIN  1

/* ---- Communications ---- */
/* USART1 (CH340 USB-serial, host) — PA9 TX / PA10 RX @ 115200. */
#define BOARD_HOST_UART_PORT   'A'
#define BOARD_HOST_UART_TX     9
#define BOARD_HOST_UART_RX     10
#define BOARD_HOST_UART_BAUD   115200
/* USART3 (offline-controller / wifi header) — PB10 TX / PB11 RX @ 9600 (v2). */
#define BOARD_PANEL_UART_PORT  'B'
#define BOARD_PANEL_UART_TX    10
#define BOARD_PANEL_UART_RX    11
#define BOARD_PANEL_UART_BAUD  9600
/* microSD card — SPI mode on the shared HC245 offline-panel bus (spec 18 §1.1,
   owner 48-pin trace 2026-12-10). The SD shares SCK+MOSI with the LCD and has its
   own chip-select:
     CS   = PB1  (GPIO — NOT PB12; PB12 is the LCD's chip-select on this bus)
     SCK  = PB13 (SPI2 AF)   MISO = PB14 (SPI2 AF, the SD read-back line)
     MOSI = PB15 (SPI2 AF)
   SCK/MISO/MOSI must equal SPI2's MCU-fixed AF pins. The LCD (ST7735S) is
   write-only: CS=PB12, DC=PB9, shares SCK/SDA(=MOSI). Speaker=PA13, keys=analog
   on PB0 (spec 18 §1.1). */
#define BOARD_SD_SPI_PORT  'B'
#define BOARD_SD_CS_PIN    1
#define BOARD_SD_SCK_PIN   13
#define BOARD_SD_MISO_PIN  14
#define BOARD_SD_MOSI_PIN  15

/* ---- Offline panel: LCD (ST7735S) + keys (analog divider) — spec 18 §1.1 ----
   Owner 48-pin trace (2026-12-10). The panel hangs off the GD32 over a 10-pin
   ribbon + dual HC245 (OE hardwired on = transparent bus). LCD and SD SHARE the
   SPI2 bus (SCK=PB13, MOSI/SDA=PB15 = the BOARD_SD_* pins above); each has its
   own CS. Keys are an analog resistive divider on PB0 — a DIRECT ADC line
   (connector pin 1), NOT on the HC245 bus. Speaker = PA13 (transistor-gated,
   SWD-safe per owner 2026-12-11; audio is post-v1, so PA13 is unused here).
   ST7735S geometry/orientation (madctl/colmod/offsets) are display tuning, not
   board wiring — they live in the paneltest config (drivers/st7735). */
#define BOARD_HAS_LCD          1
#define BOARD_LCD_PORT         'B'
#define BOARD_LCD_CS_PIN       12   /* LCD CS (PB12) — the SD CS is PB1 */
#define BOARD_LCD_DC_PIN       9    /* LCD DC/A0 (PB9) */
#define BOARD_HAS_KEYS         1
#define BOARD_KEY_ADC_PORT     'B'
#define BOARD_KEY_ADC_PIN      0    /* PB0 = ADC01_IN8 (datasheet) */
#define BOARD_KEY_ADC_CHANNEL  8    /* ADC0 channel 8 */

/* ---- Step / dir — RESOLVED (T1, owner 48-pin stepper-side trace, 2026-12-07) ----
   X step=PA2/dir=PA5, Y step=PA3/dir=PA6, Z step=PA4/dir=PA7 (clean pattern:
   steps PA2/3/4, dirs PA5/6/7). Supersedes the provisional spec 04 §4b trace
   (which had PA6/PA7 as HC245 panel bus, PA3 board-NC, PA4/PA5 as Y/Z signals);
   owner's fresh trace is authoritative + anchored by PA2=X-step (the one
   high-confidence spec observation — 6N137 high-speed opto = pulse line).
   Spec 04 §4b/§4c + ledger A2/A13 reconciliation pending; real HC245 panel-bus
   pins -> re-identify in v2. Polarity/swap knobs below still provisional
   (T2 / motion-verify). */
#define BOARD_STEP_DIR_PROVISIONAL 0

#define BOARD_X_STEP_PORT 'A'
#define BOARD_X_STEP_PIN  2
#define BOARD_X_DIR_PORT  'A'
#define BOARD_X_DIR_PIN   5

#define BOARD_Y_STEP_PORT 'A'
#define BOARD_Y_STEP_PIN  3
#define BOARD_Y_DIR_PORT  'A'
#define BOARD_Y_DIR_PIN   6

#define BOARD_Z_STEP_PORT 'A'
#define BOARD_Z_STEP_PIN  4
#define BOARD_Z_DIR_PORT  'A'
#define BOARD_Z_DIR_PIN   7

/* ---- Stepper driver chain (owner hardware trace + public datasheets,
   2026-12-08): MCU step PA2/3/4 -> opto-isolator -> NE555 one-shot (one per
   axis, on this board) -> Toshiba TB67S109A bipolar stepper driver
   (owner-confirmed 2026-12-08 from the manufacturer's product page + datasheet;
   under a heatsink - do NOT remove to read the marking). The TB67S109A is a
   CLOCK-in driver, not STEP/DIR: CLK rising-edge = one step, CW/CCW pin =
   direction, DMODE0/1/2 = microstep resolution, ENABLE gates the output stage
   (datasheet 6.1-6.3). So board step PA2/3/4 -> (opto+555) -> CLK and dir
   PA5/6/7 -> CW/CCW; grbl's one-pulse-per-step-event maps 1:1 onto a CLK rising
   edge. Its CLK-input min pulse is only ~300 ns, so the stock $0=10 us is far
   above any floor (Q12 effectively closed; the 555 reshapes the pulse anyway).
   -> NEMA 17 stepper (1.3 A). Per dirty-agent Q12 the 555 monostable reshapes
   the step pulse, so the MCU pulse mainly needs to reliably TRIGGER it; the
   firmware matches the stock $0-us pulse width (default 10 us - proven safe on
   this hardware; dirty-agent Q10/Q12). PA15 enables the opto-isolator rail
   (below): no motion without it. Bench note: drivers are heatsunk / thermally
   limited - avoid max-feed or stall bench runs (owner 2026-12-08). ---- */

/* ---- Stepper driver enable — PA15 (dirty-agent Q11, 2026-12-07) ----
   Motion-start FUN_08012F68 drives PA15 (level = $4). PA15 = grbl's native
   STEPPERS_DISABLE pin: grbl 1.1h $4 = "step-enable invert" (settings.c case 4
   -> BITFLAG_INVERT_ST_ENABLE, consumed in st_wake_up()/stepper.c:227), so the
   cpu_map layer just defines STEPPERS_DISABLE_* for PA15 — NO remap (the earlier
   "vendor renamed $4" idea was a misread; $4/$5/$6 match grbl 1.1h natively).
   PA15 = JTDI on LQFP48 -> requires the SWJ release (same as PB3/probe).
   Board routing owner-confirmed 2026-12-08: PA15 = the stepper-opto enable
   rail — no stepper moves without it (the superseded bench trace's "second Y"
   was a misread). grbl de-energises it on alarm/e-stop (st_go_idle). */
#define BOARD_HAS_STEP_ENABLE 1
#define BOARD_STEP_ENABLE_PORT 'A'
#define BOARD_STEP_ENABLE_PIN  15

/* Polarity / swap knobs (spec 10 §4b): a wrong split = one-line flip. */
#define BOARD_STEP_ACTIVE_HIGH 1
#define BOARD_DIR_ACTIVE_HIGH  1
#define BOARD_X_SWAP_STEP_DIR  0
#define BOARD_Y_SWAP_STEP_DIR  0
#define BOARD_Z_SWAP_STEP_DIR  0
/* Per-axis step/dir inversion (ledger A14 + spec 10 §4b "config, not guesses").
   Board-wiring compensation applied by the stepper engine as an ALWAYS-ON
   baseline: st_generate_step_dir_invert_masks() ORs these masks into grbl's
   $2/$3 runtime invert masks, so a physically inverted axis is correct out of
   the box and $2/$3 stay free for runtime tweaks (they combine on top). Bit
   position = grbl axis index (X_AXIS=0, Y_AXIS=1, Z_AXIS=2; asserted in
    stepper_gd32.c). A14 (owner machine): BOARD_Z_DIR_INVERTED was set to 1 on
    the "Z physically inverted" (TB67S109A CW/CCW) assumption, but the owner's
    2026-12-10 motion test observed Z inverted with that value, so it is flipped
    to 0 (no firmware compensation). Re-bench-verify Z direction; if it still
    reads inverted the cause is external (sender Z-invert or wiring), not this
    knob. Keep the sender's Z-invert OFF. */
#define BOARD_X_STEP_INVERTED  0
#define BOARD_Y_STEP_INVERTED  0
#define BOARD_Z_STEP_INVERTED  0
#define BOARD_X_DIR_INVERTED   0
#define BOARD_Y_DIR_INVERTED   0
#define BOARD_Z_DIR_INVERTED   0   /* A14: owner bench 2026-12-10 (was 1) */

/* Axis-indexed invert masks (bit 0/1/2 = X/Y/Z), OR'd into settings $2/$3 by
   the stepper engine. Pure #defines -> host-testable (test_cpu_map). */
#define BOARD_STEP_INVERT_AXIS_MASK \
  ((BOARD_X_STEP_INVERTED << 0) | (BOARD_Y_STEP_INVERTED << 1) | (BOARD_Z_STEP_INVERTED << 2))
#define BOARD_DIR_INVERT_AXIS_MASK \
  ((BOARD_X_DIR_INVERTED << 0) | (BOARD_Y_DIR_INVERTED << 1) | (BOARD_Z_DIR_INVERTED << 2))

/* ---- Air-assist default mode for this board ----
   Id maps to air_assist_mode_t; kept as a plain int so hal/board/ does not
   depend on features/. 2 = AIR_ASSIST_RELAY_FWD_REV — this board re-uses the
   air-assist output as a direction-reverse relay (M4 drives it). Wired in the
   feature-init layer (v1 port surface). */
#define BOARD_AIR_ASSIST_DEFAULT_MODE_ID 2

#endif /* BOARD_CONFIG_H */