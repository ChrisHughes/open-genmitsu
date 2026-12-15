/*
  cpu_map_gd32.h — grbl cpu_map.h GPIO-compat layer for GD32F103 (ledger A18).

  PURPOSE
  grbl 1.1h's GPIO-coupled core files (coolant_control, limits, probe, system;
  spindle_control is REPLACED natively per ledger A19) do direct AVR DDR/PORT/PIN
  I/O through cpu_map.h. grbl's own cpu_map.h is hard-wired to CPU_MAP_ATMEGA328P
  (config.h:38) and cannot be edited (grbl is an unmodified submodule — D-2).
  This header is FORCE-INCLUDED ahead of every grbl translation unit (Makefile
  `-include`) and pre-defines grbl's `cpu_map_h` include guard, so grbl's AVR
  cpu_map.h body is suppressed and replaced by the GD32 mapping below.

  MAPPING RULE (ledger A18, owner-approved design)
    DDRx  -> inert RAM shadow. grbl sets pin DIRECTION via `DDRx |= / &= mask`
             (1 bit per pin, AVR model). GD32 direction lives in CRL/CRH — 4 bits
             per pin, split across two registers — which cannot be mapped 1:1,
             and a naive `DDRx &= ~mask` would corrupt neighbouring pin config.
             board_init() owns the real direction/pull config, so grbl's DDR
             writes are absorbed here and never touch CRL/CRH. grbl never READS a
             DDR, so an inert sink is safe.
    PORTx -> GPIOx_ODR. Bit n of ODR = pin n on GD32 (same as AVR PORT), so
             grbl's `PORTx |= / &= mask` set/clear outputs (or select pull-up/down
             on inputs) correctly. NOTE: read-modify-write, NOT atomic — fine for
             coolant/limits/probe/system, but the timing-critical step/dir path is
             driven by our own stepper.c using atomic BOP/BC (A18). GPIOA ODR-RMW
             vs the stepper ISR is an M2(c) integration concern (air-assist/PA11).
    PINx  -> GPIOx_IDR. Bit n of IDR = pin n (same as AVR PIN); grbl reads input
             levels here.

  PIN SOURCE
  All pin numbers/masks come from hal/board/<board>/board_config.h (machine-
  specific); this MCU-layer header adds no board literals. The build selects the
  board via -I (spec 10 §4b/§4c).

  Part of open-genmitsu. GPLv3.
*/
#ifndef cpu_map_h
#define cpu_map_h

#include "board_config.h"
#include "gd32f103.h"

/* Inert sinks for grbl writes with no GD32 register equivalent. Defined in
   cpu_map_gd32.c (real-firmware link); declarations only here so the header
   stays host-includable for unit tests. */
extern volatile uint32_t og_compat_ddr_shadow;   /* absorbs all XXX_DDR writes   */
extern volatile uint32_t og_compat_pcint_shadow; /* absorbs PCICR / PCMSK writes */
extern volatile uint32_t og_compat_coolant_shadow; /* absorbs COOLANT_FLOOD_PORT (air-assist owns PA11) */

/* AVR Pin-Charge-Interrupt control register — grbl's limits.c/system.c write
   PCICR to enable the (AVR-only) pin-change interrupts. GD32 has no PCINT (limits
   + e-stop are polled; dirty-agent Q17/Q18), so this is an inert sink. */
#define PCICR og_compat_pcint_shadow

/* ---- Stepper step / direction / driver-enable (board: steps PA2/3/4, dirs
   PA5/6/7, enable PA15 — all GPIOA). Defined for completeness + M2(b) readiness;
   the four M2(a) files only consume STEP_MASK. Polarity/swap knobs are in
   board_config. ---- */
#define X_STEP_BIT      BOARD_X_STEP_PIN
#define Y_STEP_BIT      BOARD_Y_STEP_PIN
#define Z_STEP_BIT      BOARD_Z_STEP_PIN
#define STEP_MASK       ((1<<X_STEP_BIT)|(1<<Y_STEP_BIT)|(1<<Z_STEP_BIT))
#define X_DIRECTION_BIT BOARD_X_DIR_PIN
#define Y_DIRECTION_BIT BOARD_Y_DIR_PIN
#define Z_DIRECTION_BIT BOARD_Z_DIR_PIN
#define DIRECTION_MASK  ((1<<X_DIRECTION_BIT)|(1<<Y_DIRECTION_BIT)|(1<<Z_DIRECTION_BIT))

/* Stepper driver enable — grbl's native $4 / STEPPERS_DISABLE pin (stepper.c
   st_wake_up()). board: PA15. Requires the SWJ release (board_init). */
#define STEPPERS_DISABLE_BIT  BOARD_STEP_ENABLE_PIN
#define STEPPERS_DISABLE_MASK (1<<STEPPERS_DISABLE_BIT)

/* Direction (DDR) for the step groups -> inert shadow (board_init owns config). */
#define STEP_DDR             og_compat_ddr_shadow
#define DIRECTION_DDR        og_compat_ddr_shadow
#define STEPPERS_DISABLE_DDR og_compat_ddr_shadow
/* Select the step PORT register from board_config (grbl's AVR model assumes one
   port per group; this board family keeps all steps on one port).

   ATOMIC SET/CLEAR (M2(b), ledger A18): alongside each ODR view we expose the
   port's GD32 BOP (write-1-to-SET) / BC (write-1-to-CLEAR) registers. The
   native stepper engine (stepper_gd32.c) drives step/dir/enable through these —
   a single atomic write per group, NO read-modify-write — so a step pulse can
   never be lost to a preempted ODR RMW, and the stepper can never clobber the
   PA11 air-assist relay (same GPIOA) or vice-versa. (grbl's own PORTx RMW for
   coolant/limits/probe is a separate M2(c) reconciliation.) */
#if   (BOARD_X_STEP_PORT != BOARD_Y_STEP_PORT) || (BOARD_Y_STEP_PORT != BOARD_Z_STEP_PORT)
  #error "board_config: X/Y/Z step pins must share one port (grbl STEP model)"
#elif BOARD_X_STEP_PORT == 'A'
  #define STEP_PORT GPIOA_ODR
  #define STEP_BOP  GPIOA_BOP
  #define STEP_BC   GPIOA_BC
#elif BOARD_X_STEP_PORT == 'B'
  #define STEP_PORT GPIOB_ODR
  #define STEP_BOP  GPIOB_BOP
  #define STEP_BC   GPIOB_BC
#elif BOARD_X_STEP_PORT == 'C'
  #define STEP_PORT GPIOC_ODR
  #define STEP_BOP  GPIOC_BOP
  #define STEP_BC   GPIOC_BC
#else
  #error "board_config: unsupported step port (must be 'A'/'B'/'C')"
#endif

#if   (BOARD_X_DIR_PORT != BOARD_Y_DIR_PORT) || (BOARD_Y_DIR_PORT != BOARD_Z_DIR_PORT)
  #error "board_config: X/Y/Z direction pins must share one port (grbl DIR model)"
#elif BOARD_X_DIR_PORT == 'A'
  #define DIRECTION_PORT GPIOA_ODR
  #define DIRECTION_BOP  GPIOA_BOP
  #define DIRECTION_BC   GPIOA_BC
#elif BOARD_X_DIR_PORT == 'B'
  #define DIRECTION_PORT GPIOB_ODR
  #define DIRECTION_BOP  GPIOB_BOP
  #define DIRECTION_BC   GPIOB_BC
#elif BOARD_X_DIR_PORT == 'C'
  #define DIRECTION_PORT GPIOC_ODR
  #define DIRECTION_BOP  GPIOC_BOP
  #define DIRECTION_BC   GPIOC_BC
#else
  #error "board_config: unsupported direction port (must be 'A'/'B'/'C')"
#endif

#if   BOARD_STEP_ENABLE_PORT == 'A'
  #define STEPPERS_DISABLE_PORT GPIOA_ODR
  #define STEPPERS_DISABLE_BOP  GPIOA_BOP
  #define STEPPERS_DISABLE_BC   GPIOA_BC
#elif BOARD_STEP_ENABLE_PORT == 'B'
  #define STEPPERS_DISABLE_PORT GPIOB_ODR
  #define STEPPERS_DISABLE_BOP  GPIOB_BOP
  #define STEPPERS_DISABLE_BC   GPIOB_BC
#elif BOARD_STEP_ENABLE_PORT == 'C'
  #define STEPPERS_DISABLE_PORT GPIOC_ODR
  #define STEPPERS_DISABLE_BOP  GPIOC_BOP
  #define STEPPERS_DISABLE_BC   GPIOC_BC
#else
  #error "board_config: unsupported stepper-enable port"
#endif

/* ---- Variable-spindle PWM constants (VARIABLE_SPINDLE is ON; config.h). The
   AVR cpu_map.h defined these (SPINDLE_PWM_OFF_VALUE = 0); since we suppress
   that header, the compat layer provides them. The stepper engine only needs the
   OFF value (written on segment load / rate-adjusted motion end); the native
   spindle driver (ledger A19, M2(c)) owns the real TIM1 duty mapping and defines
   MAX/MIN/RANGE in spindle_gd32.h. ---- */
#define SPINDLE_PWM_OFF_VALUE     0

/* ---- Homing / hard-limit inputs (board: PB6/7/8, GPIOB). grbl requires all
   limit pins on one port. $5 (BITFLAG_INVERT_LIMIT_PINS) is applied by grbl.

   Z-LIMIT uint8 SHIFT-COMPAT (ledger A18, M2(a) finding; owner-approved
   2026-12-07, option A): grbl's limits.c stores the limit state in a uint8_t
   and get_limit_pin_mask() RETURNS uint8_t (settings.c:335) — it targets the
   Uno, where limits sit on PB1/2/3 (bits 0-2). This board's limits are PB6/7/8,
   so the raw mapping is silently broken: `1<<Z_LIMIT_BIT` = 1<<8 = 256
   OVERFLOWS uint8_t -> 0, and `uint8_t pin = (LIMIT_PIN & LIMIT_MASK)`
   (limits.c:80) truncates bit 8 — Z hard-limit + Z homing would be DEAD. Fix:
   present the three limit pins to grbl as a contiguous LOW-BYTE view by
   shifting IDR right by the lowest limit pin (LIMIT_SHIFT), so grbl sees bits
   0/1/2 (X/Y/Z). grbl only uses the RELATIVE bit positions, so limits.c + its
   homing routine stay VERBATIM (parity-safe). LIMIT_DDR/LIMIT_PORT stay inert:
   board_init owns the pull-up config, and the shifted LIMIT_MASK (0x07) must
   never index real ODR bits. ---- */
/* Contiguous-ascending requirement + config-not-guesses guard: a non-contiguous
   limit map fails loudly at compile time instead of mis-mapping silently. */
#if (BOARD_LIMIT_Y_PIN != (BOARD_LIMIT_X_PIN + 1)) || (BOARD_LIMIT_Z_PIN != (BOARD_LIMIT_X_PIN + 2))
  #error "board_config: limit pins must be contiguous ascending (X, X+1, X+2) for the grbl uint8 limit shift-compat (ledger A18)"
#endif
#define LIMIT_SHIFT BOARD_LIMIT_X_PIN                     /* lowest limit pin = shift base */
#define X_LIMIT_BIT (BOARD_LIMIT_X_PIN - LIMIT_SHIFT)     /* 0 */
#define Y_LIMIT_BIT (BOARD_LIMIT_Y_PIN - LIMIT_SHIFT)     /* 1 */
#define Z_LIMIT_BIT (BOARD_LIMIT_Z_PIN - LIMIT_SHIFT)     /* 2 */
#define LIMIT_MASK  ((1<<X_LIMIT_BIT)|(1<<Y_LIMIT_BIT)|(1<<Z_LIMIT_BIT))   /* 0x07 */
#define LIMIT_DDR   og_compat_ddr_shadow   /* board_init: pull-up inputs */
#define LIMIT_PORT  og_compat_ddr_shadow   /* inert: board_init owns pull-ups; the
                                              shifted LIMIT_MASK must not index ODR */

#if   (BOARD_LIMIT_X_PORT != BOARD_LIMIT_Y_PORT) || (BOARD_LIMIT_Y_PORT != BOARD_LIMIT_Z_PORT)
  #error "board_config: X/Y/Z limit pins must share one port (grbl LIMIT model)"
#elif BOARD_LIMIT_X_PORT == 'A'
  #define LIMIT_PIN  (GPIOA_IDR >> LIMIT_SHIFT)
#elif BOARD_LIMIT_X_PORT == 'B'
  #define LIMIT_PIN  (GPIOB_IDR >> LIMIT_SHIFT)
#elif BOARD_LIMIT_X_PORT == 'C'
  #define LIMIT_PIN  (GPIOC_IDR >> LIMIT_SHIFT)
#else
  #error "board_config: unsupported limit port"
#endif

/* Limit "pin change interrupt" — STUBBED INERT. This board has no AVR PCINT;
   stock firmware POLLS limits on a timer tick (dirty-agent Q18) and our design
   is main-loop polling (M2 decisions). grbl's PCICR/PCMSK writes are absorbed;
   hard-limit triggering is provided by the M2(c) poll path, not this ISR. */
#define LIMIT_PCMSK     og_compat_pcint_shadow
#define LIMIT_INT       0             /* AVR PCIE0 index (shift amount only)  */
#define LIMIT_INT_vect  PCINT0_vect   /* unique token for ISR() concatenation */

/* ---- Probe input (board: PB3, GPIOB; needs SWJ release — board_init). $6
   (BITFLAG_INVERT_PROBE_PIN) is applied by grbl itself. ---- */
#define PROBE_BIT   BOARD_PROBE_PIN
#define PROBE_MASK  (1<<PROBE_BIT)
#define PROBE_DDR   og_compat_ddr_shadow   /* board_init: pull-up input */
#if   BOARD_PROBE_PORT == 'A'
  #define PROBE_PORT GPIOA_ODR
  #define PROBE_PIN  GPIOA_IDR
#elif BOARD_PROBE_PORT == 'B'
  #define PROBE_PORT GPIOB_ODR
  #define PROBE_PIN  GPIOB_IDR
#elif BOARD_PROBE_PORT == 'C'
  #define PROBE_PORT GPIOC_ODR
  #define PROBE_PIN  GPIOC_IDR
#else
  #error "board_config: unsupported probe port"
#endif

/* ---- Coolant / air assist. This engraver board has no flood/mist coolant; the
   "coolant-class" output IS the air-assist relay (board: PA11). The PHYSICAL
   PA11 output is owned by air_assist_gd32 (atomic BOP/BC, AIRASSIST_MODE
   matrix: default LASER = air assist follows the spindle). grbl's
   coolant_control must NOT RMW-write GPIOA here — that raced the stepper ISR
   and fought the air-assist owner — so COOLANT_FLOOD_PORT maps to an inert RAM
   sink: coolant_control still tracks flood state there, keeping
   coolant_get_state() correct (status reports + the air-assist M8_FOLLOW input)
   without writing the physical pin behind air_assist_gd32's back. ENABLE_M7 is
   OFF (config.h) and there is no mist pin, so COOLANT_MIST_* are intentionally
   left undefined — enabling M7 without a board_config mist pin fails loudly. ---- */
#define COOLANT_FLOOD_BIT BOARD_AIR_ASSIST_PIN
#define COOLANT_FLOOD_DDR og_compat_ddr_shadow   /* board_init: output (PA11) */
#define COOLANT_FLOOD_PORT og_compat_coolant_shadow /* inert sink; air_assist_gd32 owns PA11 */

/* ---- User control pins (reset / feed hold / cycle start / safety door).
   DISABLED on this board: the physical control buttons live on the offline
   controller (v2 panel), per the M2 design decision. system.c still compiles,
   but its CONTROL writes are absorbed by inert sinks and CONTROL_PIN reads as
   "all released" (high, matching pull-up idle), so nothing is actuated and the
   (stubbed) control PCINT never fires. Re-map here if a board wires real pins. ---- */
#define CONTROL_RESET_BIT        0
#define CONTROL_FEED_HOLD_BIT    1
#define CONTROL_CYCLE_START_BIT  2
#define CONTROL_SAFETY_DOOR_BIT  1   /* shared with feed hold (grbl default) */
#define CONTROL_MASK             ((1<<CONTROL_RESET_BIT)|(1<<CONTROL_FEED_HOLD_BIT)|(1<<CONTROL_CYCLE_START_BIT)|(1<<CONTROL_SAFETY_DOOR_BIT))
#define CONTROL_DDR   og_compat_ddr_shadow
#define CONTROL_PORT  og_compat_ddr_shadow   /* inert (control disabled) */
#define CONTROL_PIN   (0xFFu)                /* reads as all-released (high) */
#define CONTROL_PCMSK og_compat_pcint_shadow
#define CONTROL_INT   1             /* AVR PCIE1 index (shift amount only) */
#define CONTROL_INT_vect PCINT1_vect

#endif /* cpu_map_h */