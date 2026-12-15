/*
  main_gd32.c — open-genmitsu port main for GD32F103 (M2(c), task_0006).

  Structure mirrors grbl's unmodified main.c (globals, init order, reset loop,
  protocol_main_loop) so grbl 1.1h behavior is preserved. Port additions, all
  on the port surface (grbl/ stays NO-EDIT):

    1. board_init_io()   — 3018-ProVer-V2 pin bring-up FIRST (safe idle levels
                           before any engine touches a pin).
    2. eeprom_gd32_init() — load the flash settings page @0x0801E000 into the
                           RAM mirror BEFORE settings_init() reads it. An
                           erased/corrupt page self-heals: read_global_settings()
                           restores defaults (and writes them back via the
                           block-write auto-commit).
    3. eeprom_commit() at the top of each reset-loop iteration — catch-all
                           flush for settings_restore()'s raw put_char writes
                           (all other write paths auto-commit inside
                           memcpy_to_eeprom_with_checksum). No-op when clean.

  Copyright (c) 2011-2016 Sungeun K. Jeon for Gnea Research LLC (grbl main.c
  structure). Port (c) open-genmitsu contributors. GPLv3.
*/
#include "grbl.h"

#include "board_init.h"    /* board_init_io() — 3018-ProVer-V2 pin bring-up */
#include "board_defaults.h" /* board_seed_defaults_if_generic() — spec 08 §6 */
#include "eeprom_gd32.h"   /* eeprom_gd32_init / eeprom_commit */
#include "estop_gd32.h"    /* estop_init() — E-stop (PB2) EXTI2 emergency stop */
#include "mpg_gd32.h"      /* mpg_gd32_init() — MPG pendant inputs (EXTI1 + selection) */
#include "ui_machine_gd32.h" /* panel UI <-> grbl machine glue (panel milestone) */

/* ---- Reset-path diagnostic trace (ONLY with -DDBG_RESET_TRACE; `make firmware_dbg`) ----
   The Candle2 soft-reset (0x18) dead-end: the board goes silent after mc_reset().
   Every piece of the reset path looks safe in isolation, so we need runtime
   evidence. This emits a one-byte marker at each stage of the reset re-init loop
   via a POLLED write straight to USART1_DR — bypassing the TX ring buffer + TXE
   ISR — so markers survive even if that path is the hang. It also installs a
   strong HardFault_Handler that streams 'F' (the TXE wait paces it), making a
   hard fault distinguishable from a silent busy-wait hang.

   Marker legend (boot trace = "L E G S C M P R T b" then the banner):
     L=loop top  E=eeprom_commit  G=gc_init  S=spindle_init  C=coolant_init
     M=limits_init  P=probe_init  R=plan_reset  T=st_reset  b=pre-banner  X=main-loop returned
   On 0x18: "...I? X L ..." — the LAST mark before silence is the hang site; 'F's = hard fault.

   The release build (no -D) compiles all of this out; `make firmware` stays
   byte-identical. USART1 is already up (serial_init ran at boot); the USART1_*
   macros arrive via the cpu_map_gd32.h -> gd32f103.h force-include. */
#ifdef DBG_RESET_TRACE
static void dbg_mark(char c)
{
  uint32_t to = 400000UL;   /* bounded: a dead TXE must not itself hang us */
  while ((USART1_SR & USART_SR_TXE) == 0) { if (--to == 0) { break; } }
  USART1_DR = (uint32_t)c;
}
#define DBG_MARK(c) dbg_mark(c)

/* Strong override of the startup's weak HardFault_Handler (same pattern as
   stepper_gd32.c's TIM2/3_IRQHandler): stream 'F', then park. */
void HardFault_Handler(void)
{
  for (;;) {
    uint32_t to = 400000UL;
    while ((USART1_SR & USART_SR_TXE) == 0) { if (--to == 0) { break; } }
    USART1_DR = 'F';
  }
}
#else
#define DBG_MARK(c) ((void)0)
#endif


// Declare system global variable structure (as grbl main.c)
system_t sys;
int32_t sys_position[N_AXIS];      // Real-time machine (aka home) position vector in steps.
int32_t sys_probe_position[N_AXIS]; // Last probe position in machine coordinates and steps.
volatile uint8_t sys_probe_state;   // Probing state value.  Used to coordinate the probing cycle with stepper ISR.
volatile uint8_t sys_rt_exec_state;   // Global realtime executor bitflag variable for state management. See EXEC bitmasks.
volatile uint8_t sys_rt_exec_alarm;   // Global realtime executor bitflag variable for setting various alarms.
volatile uint8_t sys_rt_exec_motion_override; // Global realtime executor bitflag variable for state management. See EXEC bitmasks.
volatile uint8_t sys_rt_exec_accessory_override; // Global realtime executor bitflag variable for state management. See EXEC bitmasks.
#ifdef DEBUG
  volatile uint8_t sys_rt_exec_debug;
#endif


int main(void)
{
  // --- Port bring-up (before grbl's own init sequence) ---
  board_init_io();     // Pins to safe idle levels; frees JTAG/SWD-owned GPIO.
  eeprom_gd32_init();  // Settings page flash -> RAM mirror (must precede settings_init).

  // Initialize system upon power-up. (Order as grbl main.c.)
  serial_init();   // Setup serial baud rate and interrupts
  settings_init(); // Load Grbl settings from EEPROM
  // PORT ADDITION: seed the board machine defaults (spec 08 §6) when the
  // loaded settings are still grbl's raw GENERIC defaults (first boot or
  // $RST=*). No-op when user-saved settings exist. Must precede the
  // HOMING_INIT_LOCK check below (reads settings.flags).
  board_seed_defaults_if_generic();
  // PORT ADDITION (owner 2026-12-13): one-time $23 homing-direction self-heal.
  // Corrects stale homing_dir_mask on boards flashed with an older seed (the
  // seed above only runs on generic-default settings). Idempotent. Must run
  // before stepper_init()/system_init() consume the settings. See board_defaults.c.
  board_heal_homing_dir();
  // PORT ADDITION (owner bench 2026-12-14, report #5 follow-up): one-time $6
  // probe-invert self-heal — same pattern as the $23 heal above. Corrects a
  // stale $6=0 on boards flashed before the probe-invert seed bit existed (the
  // seed only runs on generic-default settings; the settings page survives a
  // re-flash). This board's probe is an inverted NC opto (rest LOW) that
  // REQUIRES $6=1; with $6=0 grbl reads the resting pin as 'triggered' and
  // raises EXEC_ALARM_PROBE_FAIL_INITIAL the instant a probe cycle starts
  // (panel ALARM banner + job cancel, E-stop untouched). Idempotent.
  board_heal_probe_invert();
  stepper_init();  // Configure stepper pins and interrupt timers
  system_init();   // Configure pinout pins and pin-change interrupt

  memset(sys_position,0,sizeof(sys_position)); // Clear machine position.
  sei(); // Enable interrupts

  // PORT ADDITION: arm the E-stop (PB2) EXTI2 emergency stop NOW, after sei()
  // (so the EXTI2 NVIC line only fires once interrupts are live). estop_init()
  // clears EXTI_PD first, so a pin already held in its actuated state at boot
  // does not raise a spurious alarm; the next actual press does. See estop_gd32.c.
  estop_init();

  /* PORT ADDITION (MPG discovery, 2026-12-12): arm the MPG pendant inputs —
     EXTI1 quadrature (PA1/B, stock parity) + the six one-hot active-low
     selection lines (bench-resolved; spec 04 §4c/§4d). Observability only
     this increment: the counter is bench-logged from the UI idle hook; jog
     emission (motion) is the next increment. Same post-sei convention as
     estop_init() — EXTI_PD is cleared before arming, so no spurious count
     at boot. Board facts come from board_config.h only (HAL strategy). */
  mpg_gd32_init();

  // Initialize system state.
  #ifdef FORCE_INITIALIZATION_ALARM
    // Force Grbl into an ALARM state upon a power-cycle or hard reset.
    sys.state = STATE_ALARM;
  #else
    sys.state = STATE_IDLE;
  #endif
  
  // Check for power-up and set system alarm if homing is enabled to force homing cycle
  // by setting Grbl's alarm state. Alarm locks out all g-code commands, including the
  // startup scripts, but allows access to settings and internal commands. Only a homing
  // cycle '$H' or kill alarm locks '$X' will disable the alarm.
  // NOTE: The startup script will run after successful completion of the homing cycle, but
  // not after disabling the alarm locks. Prevents motion startup blocks from crashing into
  // things uncontrollably. Very bad.
  /* PORT GATE (owner 2026-12-12): BOARD_HOMING_LOCK_AT_BOOT (board_config.h).
     0 = boot UNLOCKED, matching the stock firmware's safety model — its alarm is
     gated purely off the physical switches, so this toaster-sized CNC drops
     grbl's power-up homing lock. $22 stays enabled (board_defaults.c), so the
     panel Home ($H) key still homes on demand and physical-switch alarms (E-stop
     EXTI2 + limits PB6/7/8) are unchanged. 1 = restore grbl's power-up lock. */
  #ifdef HOMING_INIT_LOCK
    #if BOARD_HOMING_LOCK_AT_BOOT
      if (bit_istrue(settings.flags,BITFLAG_HOMING_ENABLE)) { sys.state = STATE_ALARM; }
    #endif
  #endif

  // PORT ADDITION (panel milestone): bring up the offline panel UI against
  // this grbl core. The UI runs off the serial idle hook (serial_read()'s
  // empty path = grbl's own idle spin), so the reset loop below needs no
  // changes; UI-generated lines enter through the RX ring (host-input path,
  // grbl's alarm lockout applies). Placed here — after board_init_io() (pins),
  // serial_init() (the hook + TX logging), the settings load (the first status
  // snapshot reads settings/steps_per_mm), and the sys.state setup above (so
  // the boot snapshot reflects the real initial state, e.g. a homing-lock
  // alarm). See ui_machine_gd32.c.
  ui_machine_gd32_start();

  // Grbl initialization loop upon power-up or a system abort. For the latter, all processes
  // will return to this loop to be cleanly re-initialized.
  for(;;) {
    DBG_MARK('L');   /* trace: top of reset-loop iteration */

    // PORT ADDITION: flush any pending settings writes (catch-all for
    // settings_restore()'s raw put_char path; no-op when the mirror is clean).
    eeprom_commit();
    DBG_MARK('E');   /* trace: eeprom_commit done */

    // Reset system variables.
    uint8_t prior_state = sys.state;
    memset(&sys, 0, sizeof(system_t)); // Clear system struct variable.
    sys.state = prior_state;
    sys.f_override = DEFAULT_FEED_OVERRIDE;  // Set to 100%
    sys.r_override = DEFAULT_RAPID_OVERRIDE; // Set to 100%
    sys.spindle_speed_ovr = DEFAULT_SPINDLE_SPEED_OVERRIDE; // Set to 100%
    memset(sys_probe_position,0,sizeof(sys_probe_position)); // Clear probe position.
    sys_probe_state = 0;
    sys_rt_exec_state = 0;
    sys_rt_exec_alarm = 0;
    sys_rt_exec_motion_override = 0;
    sys_rt_exec_accessory_override = 0;

    // Reset Grbl primary systems.
    serial_reset_read_buffer(); // Clear serial read buffer
    gc_init(); // Set g-code parser to default state
    DBG_MARK('G');   /* trace: gc_init done */
    spindle_init();
    DBG_MARK('S');   /* trace: spindle_init done */
    coolant_init();
    DBG_MARK('C');   /* trace: coolant_init done */
    limits_init();
    DBG_MARK('M');   /* trace: limits_init done */
    probe_init();
    DBG_MARK('P');   /* trace: probe_init done */
    plan_reset(); // Clear block buffer and planner variables
    DBG_MARK('R');   /* trace: plan_reset done */
    st_reset(); // Clear stepper subsystem variables.
    DBG_MARK('T');   /* trace: st_reset done */

    // Sync cleared gcode and planner positions to current system position.
    plan_sync_position();
    gc_sync_position();
    DBG_MARK('b');   /* trace: about to report_init_message (banner appearing = ring TX works) */

    // Print welcome message. Indicates an initialization has occured at power-up or with a reset.
    report_init_message();

    // Start Grbl main loop. Processes program inputs and executes them.
    protocol_main_loop();
    DBG_MARK('X');   /* trace: protocol_main_loop returned (abort / soft reset) */

  }
  return 0;   /* Never reached */
}