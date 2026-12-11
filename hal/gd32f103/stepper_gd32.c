/*
  stepper_gd32.c — GD32F103 native stepper engine (open-genmitsu M2(b)).

  Faithful port of grbl 1.1h stepper.c motion logic for the GD32F103 (Cortex-M3).
  grbl's stepper.c is EXCLUDED from the build (D-2: grbl/ is an unmodified
  submodule); this file supplies the 10 public functions of stepper.h so the rest
  of grbl (planner, protocol, motion_control, system, limits, jog) stays verbatim.

  PORTED VERBATIM (motion parity — diff against grbl/grbl/stepper.c to review):
    - segment ring buffer + Bresenham line algorithm + AMASS
    - the 7 velocity profiles in st_prep_buffer() (accel/cruise/decel, trapezoid,
      triangle, override + feed-hold forced-deceleration variants)
    - feed-hold / system-motion / parking / homing-lockout handling
    - $2/$3 step/dir invert-mask logic and the realtime rate report

  REPLACED — hardware layer only (rationale in stepper_gd32.h):
    - Timer1 (CTC, OCR1A)        -> TIM2 step-rate generator (PSC=0, ARR=period-1,
                                    update IRQ at the step rate). Matches the
                                    vendor-decoded design (spec 05: TIM2 IRQ28).
    - Timer0 (pulse reset, the
      8-bit TCNT0 two's-complement trick)
                                 -> TIM3 one-shot (OPM, ARR = st_gd32_pulse_ticks
                                    ($0)-1). Clean 16-bit pulse width (spec 05:
                                    TIM3 IRQ29, CCR2 = $0 x 72 = 720 @ 10us).
    - STEP/DIRECTION/STEPPERS_DISABLE ODR read-modify-write
                                 -> atomic GD32 BOP/BC writes (cpu_map_gd32.h).
                                    On Cortex-M3 a preempted ODR-RMW of GPIOA can
                                    drop a step pulse or clobber the PA11 air-assist
                                    relay; BOP/BC is one atomic write per group.
    - ISR(TIMER1_COMPA_vect)/ISR(TIMER0_OVF_vect) + sei()
                                 -> NVIC handlers TIM2_IRQHandler / TIM3_IRQHandler.
                                    Cortex-M3 hardware priority (TIM3 > TIM2) replaces
                                    the AVR sei() re-enable trick, so the pulse reset
                                    always preempts the step ISR and ends the pulse on
                                    time even mid-Bresenham.

  F_CPU / TICKS_PER_MICROSECOND come from the 72 MHz clock (avr_compat
  util/delay.h defines F_CPU=72000000). That is what makes grbl's AMASS cutoffs
  (F_CPU/8000, /4000, /2000) and the cycles-per-step computation land as correct
  72 MHz timer ticks — the F_CPU fix (e76c1ba) is load-bearing here.

  DEPENDENCY: board_init_io() (hal/board) must run before stepper_init() — it owns
  the step/dir/enable pin DIRECTION (PA2-7, PA15 as outputs). This file only
  configures timers + NVIC and drives pin LEVELS atomically.

  Part of open-genmitsu. GPLv3.
*/

#include "grbl.h"         /* config.h (force-includes cpu_map_gd32.h), system.h,
                             planner.h, spindle_control.h, nuts_bolts.h, math.h */
#include "stepper_gd32.h" /* TIM2/TIM3 timing core: st_gd32_pulse_ticks() */
#include "rate_trace_gd32.h" /* DBG_RATE_TRACE: on-wire step-rate snapshot (diagnostic only) */

#ifdef DBG_RATE_TRACE
volatile rate_trace_dbg_t rate_trace_dbg; // Deep-dive segment inputs (written by st_prep_buffer).
#endif


// Some useful constants. (Verbatim from grbl stepper.c.)
#define DT_SEGMENT (1.0/(ACCELERATION_TICKS_PER_SECOND*60.0)) // min/segment
#define REQ_MM_INCREMENT_SCALAR 1.25
#define RAMP_ACCEL 0
#define RAMP_CRUISE 1
#define RAMP_DECEL 2
#define RAMP_DECEL_OVERRIDE 3

#define PREP_FLAG_RECALCULATE bit(0)
#define PREP_FLAG_HOLD_PARTIAL_BLOCK bit(1)
#define PREP_FLAG_PARKING bit(2)
#define PREP_FLAG_DECEL_OVERRIDE bit(3)

// Adaptive Multi-Axis Step-Smoothing (AMASS) levels and cutoff frequencies.
// (Verbatim from grbl stepper.c; F_CPU=72MHz makes these timer-tick cutoffs.)
// AMASS over-drives the ISR (x2/x4/x8) at lower step frequencies to smooth
// multi-axis Bresenham aliasing. See grbl stepper.c for the full explanation.
#ifdef ADAPTIVE_MULTI_AXIS_STEP_SMOOTHING
  #define MAX_AMASS_LEVEL 3
  #define AMASS_LEVEL1 (F_CPU/8000) // Over-drives ISR (x2). F_CPU/(cutoff Hz)
  #define AMASS_LEVEL2 (F_CPU/4000) // Over-drives ISR (x4)
  #define AMASS_LEVEL3 (F_CPU/2000) // Over-drives ISR (x8)

  #if MAX_AMASS_LEVEL <= 0
    #error "AMASS must have 1 or more levels to operate correctly."
  #endif
// Stores the planner block Bresenham algorithm execution data for the segments in
// the segment buffer. (Verbatim from grbl stepper.c.)
typedef struct {
  uint32_t steps[N_AXIS];
  uint32_t step_event_count;
  uint8_t direction_bits;
  #ifdef ENABLE_DUAL_AXIS
    uint8_t direction_bits_dual;
  #endif
  #ifdef VARIABLE_SPINDLE
    uint8_t is_pwm_rate_adjusted; // Tracks motions that require constant laser power/rate
  #endif
} st_block_t;
static st_block_t st_block_buffer[SEGMENT_BUFFER_SIZE-1];

// Primary stepper segment ring buffer. (Verbatim from grbl stepper.c.)
typedef struct {
  uint16_t n_step;           // Number of step events to be executed for this segment
  uint16_t cycles_per_tick;  // Step distance traveled per ISR tick, aka step rate.
  uint8_t  st_block_index;   // Stepper block data index.
  #ifdef ADAPTIVE_MULTI_AXIS_STEP_SMOOTHING
    uint8_t amass_level;    // Indicates AMASS level for the ISR to execute this segment
  #else
    uint8_t prescaler;      // Without AMASS, a prescaler is required to adjust for slow timing.
  #endif
  #ifdef VARIABLE_SPINDLE
    uint8_t spindle_pwm;
  #endif
} segment_t;
static segment_t segment_buffer[SEGMENT_BUFFER_SIZE];

// Stepper ISR data struct. (Verbatim from grbl stepper.c.)
typedef struct {
  // Used by the bresenham line algorithm
  uint32_t counter_x,        // Counter variables for the bresenham line tracer
           counter_y,
           counter_z;
  #ifdef STEP_PULSE_DELAY
    uint8_t step_bits;  // Stores out_bits output to complete the step pulse delay
  #endif

  uint8_t execute_step;     // Flags step execution for each interrupt.
  uint8_t step_pulse_time;  // Step pulse reset time after step rise
  uint8_t step_outbits;         // The next stepping-bits to be output
  uint8_t dir_outbits;
  #ifdef ENABLE_DUAL_AXIS
    uint8_t step_outbits_dual;
    uint8_t dir_outbits_dual;
  #endif
  #ifdef ADAPTIVE_MULTI_AXIS_STEP_SMOOTHING
    uint32_t steps[N_AXIS];
  #endif

  uint16_t step_count;       // Steps remaining in line segment motion
  uint8_t exec_block_index; // Tracks the current st_block index. Change indicates new block.
  st_block_t *exec_block;   // Pointer to the block data for the segment being executed
  segment_t *exec_segment;  // Pointer to the segment being executed
} stepper_t;
static stepper_t st;

// Step segment ring buffer indices
static volatile uint8_t segment_buffer_tail;
static uint8_t segment_buffer_head;
static uint8_t segment_next_head;

// Step and direction port invert masks.
static uint8_t step_port_invert_mask;
static uint8_t dir_port_invert_mask;
#ifdef ENABLE_DUAL_AXIS
  static uint8_t step_port_invert_mask_dual;
  static uint8_t dir_port_invert_mask_dual;
#endif

// Used to avoid ISR nesting of the "Stepper Driver Interrupt". Should never occur though.
static volatile uint8_t busy;
// Pointers for the step segment being prepped from the planner buffer. Accessed only by the
// main program. (Verbatim from grbl stepper.c.)
static plan_block_t *pl_block;     // Pointer to the planner block being prepped
static st_block_t *st_prep_block;  // Pointer to the stepper block data being prepped

// Segment preparation data struct. (Verbatim from grbl stepper.c.)
typedef struct {
  uint8_t st_block_index;  // Index of stepper common data block being prepped
  uint8_t recalculate_flag;

  float dt_remainder;
  float steps_remaining;
  float step_per_mm;
  float req_mm_increment;

  #ifdef PARKING_ENABLE
    uint8_t last_st_block_index;
    float last_steps_remaining;
    float last_step_per_mm;
    float last_dt_remainder;
  #endif

  uint8_t ramp_type;      // Current segment ramp state
  float mm_complete;      // End of velocity profile from end of current planner block in (mm).
  float current_speed;    // Current speed at the end of the segment buffer (mm/min)
  float maximum_speed;    // Maximum speed of executing block. Not always nominal speed. (mm/min)
  float exit_speed;       // Exit speed of executing block (mm/min)
  float accelerate_until; // Acceleration ramp end measured from end of block (mm)
  float decelerate_after; // Deceleration ramp start measured from end of block (mm)

  #ifdef VARIABLE_SPINDLE
    float inv_rate;    // Used by PWM laser mode to speed up segment calculations.
    uint8_t current_spindle_pwm;
  #endif
} st_prep_t;
static st_prep_t prep;


/* ------------------------------------------------------------------------------------
   GD32 hardware layer — atomic pin writes + TIM2/TIM3 one-shot control.

   The motion code below is grbl's; only these primitives and the two ISR bodies
   differ. Step/dir/enable are driven through GD32 BOP/BC (write-1-to-set/clear),
   which is atomic: a single register write per group, no read-modify-write. That
   is what makes the step path safe against preemption and against the PA11
   air-assist relay sharing GPIOA. ---- */

// Drive the step port to `bits` (within STEP_MASK) with two atomic writes: set the
// bits that go high, clear the bits that go low. Never touches other GPIOA pins.
static inline void step_port_write(uint8_t bits)
{
  STEP_BOP = (uint32_t)(bits & STEP_MASK);
  STEP_BC  = (uint32_t)(STEP_MASK & ~bits);
}

// Drive the direction port to `bits` (within DIRECTION_MASK), atomically.
static inline void direction_port_write(uint8_t bits)
{
  DIRECTION_BOP = (uint32_t)(bits & DIRECTION_MASK);
  DIRECTION_BC  = (uint32_t)(DIRECTION_MASK & ~bits);
}

// Drive the stepper-enable (opto rail) pin high (true) or low (false), atomically.
static inline void steppers_disable_write(bool high)
{
  if (high) { STEPPERS_DISABLE_BOP = STEPPERS_DISABLE_MASK; }
  else      { STEPPERS_DISABLE_BC  = STEPPERS_DISABLE_MASK; }
}

// TIM3 step-pulse one-shot: ARR holds (pulse_ticks-1); OPM auto-stops at the update.
// Latched by st_wake_up() from settings.pulse_microseconds ($0) so a $0 change takes
// effect on the next wake (mirrors grbl recomputing step_pulse_time in st_wake_up).
static uint16_t step_pulse_arr; // TIM3 ARR = st_gd32_pulse_ticks($0) - 1

// NVIC preemption priorities (GD32F103 = 4 priority bits -> value = prio << 4).
// TIM3 (pulse reset) MUST outrank TIM2 (step) so the pulse always ends on time.
#define STEPPER_PRIO_STEP      (2u << 4)
#define STEPPER_PRIO_RESET     (1u << 4)
// Initialize and start the stepper motor subsystem. (Port of grbl stepper_init.)
// Pin DIRECTION is owned by board_init_io() (PA2-7 step/dir, PA15 enable as
// outputs); grbl's STEP_DDR/DIRECTION_DDR/STEPPERS_DISABLE_DDR writes are absorbed
// by the inert cpu_map shadow and never touch CRL/CRH (ledger A18). Here we only
// configure the TIM2 step-rate generator, the TIM3 pulse-width one-shot, and NVIC.
void stepper_init()
{
  // Enable TIM2/TIM3 clocks (APB1). Idempotent if board_init already enabled them.
  RCC_APB1ENR |= RCC_APB1ENR_TIM2EN | RCC_APB1ENR_TIM3EN;

  // ---- TIM2: step-rate generator (grbl Timer1 / CTC OCR1A) ----
  // Up-counting, PSC=0 (72 MHz tick), ARR rewritten per segment = period-1. The
  // update (overflow) interrupt fires at the step rate. ARPE is left OFF so the
  // per-segment ARR write in the ISR takes effect immediately for the NEXT interval
  // (matching grbl's immediate OCR1A write); a preloaded ARR would lag one tick.
  // The IRQ is gated by UIE in st_wake_up/st_go_idle; the NVIC line is enabled here.
  TIM2_CR1  = 0;               // no preload, CEN/UDIS/URS/OPM clear
  TIM2_PSC  = 0;
  TIM2_ARR  = 0xFFFF;          // default; the first loaded segment overwrites it
  TIM2_CNT  = 0;
  TIM2_SR   = 0;               // clear any pending update flag
  TIM2_DIER = 0;               // step IRQ gated off until st_wake_up()

  // ---- TIM3: step-pulse-width one-shot (grbl Timer0 / TCNT0 pulse reset) ----
  // One-pulse mode (OPM): the step ISR arms it (ARR = pulse_ticks-1, CNT=0, CEN=1);
  // it counts once, fires a single update event (TIM3_IRQHandler clears the step
  // pins), and hardware auto-clears CEN. UIE is armed here — TIM3 only ever runs
  // when the step ISR starts it. ARR is a placeholder until st_wake_up latches $0.
  // ARPE OFF: TIM3 is stopped between pulses, so a preloaded ARR would never flush;
  // the step ISR's ARR write must be live the instant it arms the one-shot.
  TIM3_CR1  = TIM_CR1_OPM;
  TIM3_PSC  = 0;
  TIM3_ARR  = step_pulse_arr;  // latched from $0 in st_wake_up; 0 until then
  TIM3_CNT  = 0;
  TIM3_SR   = 0;
  TIM3_DIER = TIM_DIER_UIE;    // pulse-reset interrupt always armed

  // ---- NVIC: priorities + enable the two stepper IRQ lines ----
  // TIM3 (pulse reset) outranks TIM2 (step) so a pulse always terminates on time,
  // even while the step ISR is mid-Bresenham (replaces grbl's sei() trick).
  NVIC_IPR(TIM3_IRQn) = STEPPER_PRIO_RESET;
  NVIC_IPR(TIM2_IRQn) = STEPPER_PRIO_STEP;
  NVIC_ICPR0 = (1UL << TIM2_IRQn) | (1UL << TIM3_IRQn); // clear any pending
  NVIC_ISER0  = (1UL << TIM2_IRQn) | (1UL << TIM3_IRQn);
}


// Stepper state initialization. (Port of grbl st_wake_up.) Cycle should only start
// if the st.cycle_start flag is enabled. Startup init and limits call this function
// but shouldn't start the cycle.
void st_wake_up()
{
  // Enable stepper drivers. ($4 / BITFLAG_INVERT_ST_ENABLE; PA15 opto rail, atomic.)
  if (bit_istrue(settings.flags,BITFLAG_INVERT_ST_ENABLE)) { steppers_disable_write(true); }
  else { steppers_disable_write(false); }

  // Initialize stepper output bits to ensure first ISR call does not step.
  st.step_outbits = step_port_invert_mask;

  // Latch the step-pulse width from settings ($0). GD32: TIM3 one-shot ARR =
  // (pulse_ticks - 1). grbl's AVR step_pulse_time two's-complement trick (and the
  // STEP_PULSE_DELAY variant) are not used. 0 = invalid/0us -> slowest placeholder.
  uint32_t pticks = st_gd32_pulse_ticks(settings.pulse_microseconds);
  step_pulse_arr = (pticks > 0) ? (uint16_t)(pticks - 1) : 0xFFFF;
  TIM3_ARR = step_pulse_arr;

  // Enable Stepper Driver Interrupt: clear any stale update flag (no spurious first
  // tick), gate the TIM2 update IRQ on, and start the step-rate counter.
  TIM2_CNT  = 0;               // deterministic first period
  TIM2_SR   = 0;
  TIM2_DIER |= TIM_DIER_UIE;
  TIM2_CR1  |= TIM_CR1_CEN;
}


// Stepper shutdown. (Port of grbl st_go_idle.)
void st_go_idle()
{
  // Disable Stepper Driver Interrupt. Stop the step-rate counter; allow any
  // in-flight TIM3 pulse-reset to finish (it clears the step pins on completion),
  // mirroring grbl's "Allow Stepper Port Reset Interrupt to finish, if active."
  TIM2_DIER &= ~TIM_DIER_UIE;  // gate the step IRQ
  TIM2_CR1  &= ~TIM_CR1_CEN;   // stop the step-rate counter
  TIM2_SR    = 0;              // clear any pending update
  busy = false;

  // Set stepper driver idle state, disabled or enabled, depending on settings and
  // circumstances. (Verbatim grbl logic; PA15 written atomically.)
  bool pin_state = false; // Keep enabled.
  if (((settings.stepper_idle_lock_time != 0xff) || sys_rt_exec_alarm || sys.state == STATE_SLEEP) && sys.state != STATE_HOMING) {
    // Force stepper dwell to lock axes for a defined amount of time to ensure the axes come to a complete
    // stop and not drift from residual inertial forces at the end of the last movement.
    delay_ms(settings.stepper_idle_lock_time);
    pin_state = true; // Override. Disable steppers.
  }
  if (bit_istrue(settings.flags,BITFLAG_INVERT_ST_ENABLE)) { pin_state = !pin_state; } // Apply pin invert.
  steppers_disable_write(pin_state);
}
/* "The Stepper Driver Interrupt" — TIM2 update IRQ (grbl Timer1 COMPA). The
   workhorse: pops pre-computed segments from the segment buffer and executes them
   via the Bresenham algorithm, pulsing the step pins. Simple and dumb by design —
   all acceleration math happens in st_prep_buffer(). Hardware-layer swaps vs
   grbl: atomic BOP/BC pin writes, TIM3 one-shot for the pulse width, and NO sei()
   (Cortex-M3 priority preemption lets the higher-priority TIM3 reset the pulse on
   time). Motion logic below is grbl 1.1h verbatim. */
void TIM2_IRQHandler(void)
{
#if defined(__arm__) && defined(__thumb__)
  // Cortex-M3 does NOT auto-save/restore PRIMASK on exception entry/exit, and
  // this ISR runs grbl critical sections (system_set_exec_state_flag on segment
  // drain, st_go_idle). The avr_compat cli()/sei() shim now makes `SREG = sreg`
  // a true PRIMASK restore, so those sections self-heal; this ISR-level
  // save/restore is defense-in-depth AND covers the early `return` paths (the
  // busy guard and the segment-drain exit at the end of homing) that a
  // tail-only restore would skip. Restoring the entry PRIMASK guarantees the
  // vector leaves the interrupt state exactly as it found it.
  uint32_t primask;
  __asm volatile ("mrs %0, PRIMASK" : "=r" (primask) :: "memory");
#endif
  // Acknowledge the update interrupt (TIM2_SR is rc_w0: write 0 to clear UIF).
  TIM2_SR = ~TIM_SR_UIF;

  if (busy) {
#if defined(__arm__) && defined(__thumb__)
    __asm volatile ("msr PRIMASK, %0" :: "r" (primask) : "memory");
#endif
    return;
  } // The busy-flag is used to avoid reentering this interrupt

  // Set the direction pins a couple of nanoseconds before we step the steppers
  // (atomic BOP/BC — replaces grbl's DIRECTION_PORT ODR read-modify-write).
  direction_port_write(st.dir_outbits & DIRECTION_MASK);
  #ifdef ENABLE_DUAL_AXIS
    DIRECTION_PORT_DUAL = (DIRECTION_PORT_DUAL & ~DIRECTION_MASK_DUAL) | (st.dir_outbits_dual & DIRECTION_MASK_DUAL);
  #endif

  // Then pulse the stepping pins (atomic BOP/BC — replaces grbl's STEP_PORT ODR RMW).
  step_port_write(st.step_outbits);
  #ifdef ENABLE_DUAL_AXIS
    STEP_PORT_DUAL = (STEP_PORT_DUAL & ~STEP_MASK_DUAL) | st.step_outbits_dual;
  #endif

  // Arm the TIM3 pulse-width one-shot so The Stepper Port Reset Interrupt resets the
  // step pins after exactly settings.pulse_microseconds, independent of the step rate.
  // (Replaces grbl's TCNT0 = step_pulse_time; TCCR0B = (1<<CS01).) OPM auto-stops it.
  TIM3_ARR = step_pulse_arr;
  TIM3_CNT = 0;
  TIM3_SR  = 0;               // clear any stale pulse-reset flag (no spurious fire)
  TIM3_CR1 |= TIM_CR1_CEN;    // start the one-shot

  busy = true;
  // NOTE: grbl calls sei() here so the pulse-reset ISR can fire on-time mid-Bresenham.
  // On Cortex-M3, TIM3 has a higher NVIC priority and preempts automatically — no sei().

  // If there is no step segment, attempt to pop one from the stepper buffer
  if (st.exec_segment == NULL) {
    // Anything in the buffer? If so, load and initialize next step segment.
    if (segment_buffer_head != segment_buffer_tail) {
      // Initialize new step segment and load number of steps to execute
      st.exec_segment = &segment_buffer[segment_buffer_tail];

      #ifndef ADAPTIVE_MULTI_AXIS_STEP_SMOOTHING
        // With AMASS disabled, grbl sets the Timer1 prescaler for slow segments
        // (< 250Hz). On GD32 the equivalent is a TIM2 PSC rewrite (st_gd32_step_rate_config);
        // not used while AMASS is enabled (config.h), so this branch stays inert.
      #endif

      // Initialize step segment timing per step and load number of steps to execute.
      // GD32: TIM2 ARR = period-1 (grbl: OCR1A = cycles_per_tick, CTC top = OCR1A).
      TIM2_ARR = st.exec_segment->cycles_per_tick - 1;
      st.step_count = st.exec_segment->n_step; // NOTE: Can sometimes be zero when moving slow.
      #ifdef DBG_RATE_TRACE
        // Diagnostic (docs/spec/16): latch this segment's on-wire timing so the host
        // can read the actual step rate (send '`'). A few stores per segment load
        // (segments are per-block, not per-step) — negligible; compiled out in release.
        rate_trace_snap.cpt   = st.exec_segment->cycles_per_tick;
        rate_trace_snap.arr   = st.exec_segment->cycles_per_tick - 1; // = TIM2_ARR as written
        rate_trace_snap.psc   = (uint8_t)TIM2_PSC;                    // confirm 0 on the wire
        rate_trace_snap.amass = st.exec_segment->amass_level;
        rate_trace_snap.n_step = st.exec_segment->n_step; // executed segment's step count
        rate_trace_has = 1;
      #endif
      // If the new segment starts a new planner block, initialize stepper variables and counters.
      // NOTE: When the segment data index changes, this indicates a new planner block.
      if ( st.exec_block_index != st.exec_segment->st_block_index ) {
        st.exec_block_index = st.exec_segment->st_block_index;
        st.exec_block = &st_block_buffer[st.exec_block_index];

        // Initialize Bresenham line and distance counters
        st.counter_x = st.counter_y = st.counter_z = (st.exec_block->step_event_count >> 1);
      }
      st.dir_outbits = st.exec_block->direction_bits ^ dir_port_invert_mask;
      #ifdef ENABLE_DUAL_AXIS
        st.dir_outbits_dual = st.exec_block->direction_bits_dual ^ dir_port_invert_mask_dual;
      #endif

      #ifdef ADAPTIVE_MULTI_AXIS_STEP_SMOOTHING
        // With AMASS enabled, adjust Bresenham axis increment counters according to AMASS level.
        st.steps[X_AXIS] = st.exec_block->steps[X_AXIS] >> st.exec_segment->amass_level;
        st.steps[Y_AXIS] = st.exec_block->steps[Y_AXIS] >> st.exec_segment->amass_level;
        st.steps[Z_AXIS] = st.exec_block->steps[Z_AXIS] >> st.exec_segment->amass_level;
      #endif

      #ifdef VARIABLE_SPINDLE
        // Set real-time spindle output as segment is loaded, just prior to the first step.
        spindle_set_speed(st.exec_segment->spindle_pwm);
      #endif

    } else {
      // Segment buffer empty. Shutdown.
      st_go_idle();
      #ifdef VARIABLE_SPINDLE
        // Ensure pwm is set properly upon completion of rate-controlled motion.
        if (st.exec_block->is_pwm_rate_adjusted) { spindle_set_speed(SPINDLE_PWM_OFF_VALUE); }
      #endif
      system_set_exec_state_flag(EXEC_CYCLE_STOP); // Flag main program for cycle end
#if defined(__arm__) && defined(__thumb__)
      __asm volatile ("msr PRIMASK, %0" :: "r" (primask) : "memory");
#endif
      return; // Nothing to do but exit.
    }
  }
  // Check probing state.
  if (sys_probe_state == PROBE_ACTIVE) { probe_state_monitor(); }

  // Reset step out bits.
  st.step_outbits = 0;
  #ifdef ENABLE_DUAL_AXIS
    st.step_outbits_dual = 0;
  #endif

  // Execute step displacement profile by Bresenham line algorithm
  #ifdef ADAPTIVE_MULTI_AXIS_STEP_SMOOTHING
    st.counter_x += st.steps[X_AXIS];
  #else
    st.counter_x += st.exec_block->steps[X_AXIS];
  #endif
  if (st.counter_x > st.exec_block->step_event_count) {
    st.step_outbits |= (1<<X_STEP_BIT);
    #if defined(ENABLE_DUAL_AXIS) && (DUAL_AXIS_SELECT == X_AXIS)
      st.step_outbits_dual = (1<<DUAL_STEP_BIT);
    #endif
    st.counter_x -= st.exec_block->step_event_count;
    if (st.exec_block->direction_bits & (1<<X_DIRECTION_BIT)) { sys_position[X_AXIS]--; }
    else { sys_position[X_AXIS]++; }
  }
  #ifdef ADAPTIVE_MULTI_AXIS_STEP_SMOOTHING
    st.counter_y += st.steps[Y_AXIS];
  #else
    st.counter_y += st.exec_block->steps[Y_AXIS];
  #endif
  if (st.counter_y > st.exec_block->step_event_count) {
    st.step_outbits |= (1<<Y_STEP_BIT);
    #if defined(ENABLE_DUAL_AXIS) && (DUAL_AXIS_SELECT == Y_AXIS)
      st.step_outbits_dual = (1<<DUAL_STEP_BIT);
    #endif
    st.counter_y -= st.exec_block->step_event_count;
    if (st.exec_block->direction_bits & (1<<Y_DIRECTION_BIT)) { sys_position[Y_AXIS]--; }
    else { sys_position[Y_AXIS]++; }
  }
  #ifdef ADAPTIVE_MULTI_AXIS_STEP_SMOOTHING
    st.counter_z += st.steps[Z_AXIS];
  #else
    st.counter_z += st.exec_block->steps[Z_AXIS];
  #endif
  if (st.counter_z > st.exec_block->step_event_count) {
    st.step_outbits |= (1<<Z_STEP_BIT);
    st.counter_z -= st.exec_block->step_event_count;
    if (st.exec_block->direction_bits & (1<<Z_DIRECTION_BIT)) { sys_position[Z_AXIS]--; }
    else { sys_position[Z_AXIS]++; }
  }

  // During a homing cycle, lock out and prevent desired axes from moving.
  if (sys.state == STATE_HOMING) {
    st.step_outbits &= sys.homing_axis_lock;
    #ifdef ENABLE_DUAL_AXIS
      st.step_outbits_dual &= sys.homing_axis_lock_dual;
    #endif
  }

  st.step_count--; // Decrement step events count
  if (st.step_count == 0) {
    // Segment is complete. Discard current segment and advance segment indexing.
    st.exec_segment = NULL;
    if ( ++segment_buffer_tail == SEGMENT_BUFFER_SIZE) { segment_buffer_tail = 0; }
  }

  st.step_outbits ^= step_port_invert_mask;  // Apply step port invert mask
  #ifdef ENABLE_DUAL_AXIS
    st.step_outbits_dual ^= step_port_invert_mask_dual;
  #endif
  busy = false;
#if defined(__arm__) && defined(__thumb__)
  __asm volatile ("msr PRIMASK, %0" :: "r" (primask) : "memory");
#endif
}


/* The Stepper Port Reset Interrupt: TIM3 update IRQ handles the FALLING edge of the
   step pulse. (Port of grbl's ISR(TIMER0_OVF_vect).) NVIC priority is HIGHER than the
   step ISR, so the pulse always ends on time even while the step ISR is mid-Bresenham.
   TIM3 runs in one-pulse mode: hardware already cleared CEN at this update event, so
   this ISR only resets the step pins and acknowledges the flag. */
void TIM3_IRQHandler(void)
{
  // Acknowledge the update interrupt (TIM3_SR is rc_w0: write 0 to clear UIF).
  TIM3_SR = ~TIM_SR_UIF;

  // Reset stepping pins to their idle (invert-mask) level; leave the direction pins.
  // (Atomic BOP/BC — replaces grbl's STEP_PORT ODR read-modify-write.)
  step_port_write(step_port_invert_mask & STEP_MASK);
  #ifdef ENABLE_DUAL_AXIS
    STEP_PORT_DUAL = (STEP_PORT_DUAL & ~STEP_MASK_DUAL) | (step_port_invert_mask_dual & STEP_MASK_DUAL);
  #endif

  // TIM3 (OPM) auto-stopped at this update — no timer disable needed (grbl: TCCR0B = 0).
}
// Generates the step and direction port invert masks used in the Stepper Interrupt
// Driver. (Verbatim from grbl stepper.c; get_*_pin_mask() come from settings.c and
// resolve to the cpu_map_gd32 step/dir bit positions.)
void st_generate_step_dir_invert_masks()
{
  uint8_t idx;
  // Board-wiring invert baseline (board_config.h, ledger A14) OR'd into grbl's
  // $2/$3 runtime masks: an always-on hardware compensation, so a physically
  // inverted axis is correct out of the box and $2/$3 stay free for runtime
  // tweaks. Axis-indexed (bit 0/1/2 = X/Y/Z = X_AXIS/Y_AXIS/Z_AXIS).
  _Static_assert((X_AXIS == 0) && (Y_AXIS == 1) && (Z_AXIS == 2),
                 "board invert masks assume X/Y/Z_AXIS = 0/1/2 (nuts_bolts.h)");
  uint8_t step_invert = settings.step_invert_mask | BOARD_STEP_INVERT_AXIS_MASK;
  uint8_t dir_invert  = settings.dir_invert_mask  | BOARD_DIR_INVERT_AXIS_MASK;
  step_port_invert_mask = 0;
  dir_port_invert_mask = 0;
  for (idx=0; idx<N_AXIS; idx++) {
    if (bit_istrue(step_invert,bit(idx))) { step_port_invert_mask |= get_step_pin_mask(idx); }
    if (bit_istrue(dir_invert,bit(idx))) { dir_port_invert_mask |= get_direction_pin_mask(idx); }
  }
  #ifdef ENABLE_DUAL_AXIS
    step_port_invert_mask_dual = 0;
    dir_port_invert_mask_dual = 0;
    // NOTE: Dual axis invert uses the N_AXIS bit to set step and direction invert pins.
    if (bit_istrue(settings.step_invert_mask,bit(N_AXIS))) { step_port_invert_mask_dual = (1<<DUAL_STEP_BIT); }
    if (bit_istrue(settings.dir_invert_mask,bit(N_AXIS))) { dir_port_invert_mask_dual = (1<<DUAL_DIRECTION_BIT); }
  #endif
}


// Reset and clear stepper subsystem variables. (Port of grbl st_reset.)
void st_reset()
{
  // Initialize stepper driver idle state.
  st_go_idle();

  // Initialize stepper algorithm variables.
  memset(&prep, 0, sizeof(st_prep_t));
  memset(&st, 0, sizeof(stepper_t));
  st.exec_segment = NULL;
  pl_block = NULL;  // Planner block pointer used by segment buffer
  segment_buffer_tail = 0;
  segment_buffer_head = 0; // empty = tail
  segment_next_head = 1;
  busy = false;

  st_generate_step_dir_invert_masks();
  st.dir_outbits = dir_port_invert_mask; // Initialize direction bits to default.

  // Initialize step and direction port pins to their idle (invert-mask) levels.
  // (Atomic BOP/BC — replaces grbl's STEP_PORT/DIRECTION_PORT ODR read-modify-write.)
  step_port_write(step_port_invert_mask);
  direction_port_write(dir_port_invert_mask);

  #ifdef ENABLE_DUAL_AXIS
    st.dir_outbits_dual = dir_port_invert_mask_dual;
    STEP_PORT_DUAL = (STEP_PORT_DUAL & ~STEP_MASK_DUAL) | step_port_invert_mask_dual;
    DIRECTION_PORT_DUAL = (DIRECTION_PORT_DUAL & ~DIRECTION_MASK_DUAL) | dir_port_invert_mask_dual;
  #endif
}


// Called by planner_recalculate() when the executing block is updated by the new plan.
// (Verbatim from grbl stepper.c.)
void st_update_plan_block_parameters()
{
  if (pl_block != NULL) { // Ignore if at start of a new block.
    prep.recalculate_flag |= PREP_FLAG_RECALCULATE;
    pl_block->entry_speed_sqr = prep.current_speed*prep.current_speed; // Update entry speed.
    pl_block = NULL; // Flag st_prep_segment() to load and check active velocity profile.
  }
}


// Increments the step segment buffer block data ring buffer.
// (Verbatim from grbl stepper.c.)
static uint8_t st_next_block_index(uint8_t block_index)
{
  block_index++;
  if ( block_index == (SEGMENT_BUFFER_SIZE-1) ) { return(0); }
  return(block_index);
}


#ifdef PARKING_ENABLE
  // Changes the run state of the step segment buffer to execute the special parking
  // motion. (Verbatim from grbl stepper.c; PARKING_ENABLE is off in config.h.)
  void st_parking_setup_buffer()
  {
    // Store step execution data of partially completed block, if necessary.
    if (prep.recalculate_flag & PREP_FLAG_HOLD_PARTIAL_BLOCK) {
      prep.last_st_block_index = prep.st_block_index;
      prep.last_steps_remaining = prep.steps_remaining;
      prep.last_dt_remainder = prep.dt_remainder;
      prep.last_step_per_mm = prep.step_per_mm;
    }
    // Set flags to execute a parking motion
    prep.recalculate_flag |= PREP_FLAG_PARKING;
    prep.recalculate_flag &= ~(PREP_FLAG_RECALCULATE);
    pl_block = NULL; // Always reset parking motion to reload new block.
  }


  // Restores the step segment buffer to the normal run state after a parking motion.
  // (Verbatim from grbl stepper.c.)
  void st_parking_restore_buffer()
  {
    // Restore step execution data and flags of partially completed block, if necessary.
    if (prep.recalculate_flag & PREP_FLAG_HOLD_PARTIAL_BLOCK) {
      st_prep_block = &st_block_buffer[prep.last_st_block_index];
      prep.st_block_index = prep.last_st_block_index;
      prep.steps_remaining = prep.last_steps_remaining;
      prep.dt_remainder = prep.last_dt_remainder;
      prep.step_per_mm = prep.last_step_per_mm;
      prep.recalculate_flag = (PREP_FLAG_HOLD_PARTIAL_BLOCK | PREP_FLAG_RECALCULATE);
      prep.req_mm_increment = REQ_MM_INCREMENT_SCALAR/prep.step_per_mm; // Recompute this value.
    } else {
      prep.recalculate_flag = false;
    }
    pl_block = NULL; // Set to reload next block.
  }
#endif
/* Prepares step segment buffer. Continuously called from main program. (Port of
   grbl st_prep_buffer — the velocity-profile + segment-generation heavy lifting.
   This is grbl 1.1h essentially verbatim; the only GD32-specific lines are the
   TIM2 ARR / cycles computation near the end, which reuse F_CPU=72 MHz so grbl's
   AMASS cutoffs and cycles-per-step math land as correct timer ticks.)

   The segment buffer is an intermediary buffer between step execution and the
   planner. The stepper ISR only executes steps within it and is filled by the main
   program when steps are "checked-out" of the first planner block. Computation
   units are steps, millimeters, and minutes. */
void st_prep_buffer()
{
  // Block step prep buffer, while in a suspend state and there is no suspend motion to execute.
  if (bit_istrue(sys.step_control,STEP_CONTROL_END_MOTION)) { return; }

  while (segment_buffer_tail != segment_next_head) { // Check if we need to fill the buffer.

    // Determine if we need to load a new planner block or if the block needs to be recomputed.
    if (pl_block == NULL) {

      // Query planner for a queued block
      if (sys.step_control & STEP_CONTROL_EXECUTE_SYS_MOTION) { pl_block = plan_get_system_motion_block(); }
      else { pl_block = plan_get_current_block(); }
      if (pl_block == NULL) { return; } // No planner blocks. Exit.

      // Check if we need to only recompute the velocity profile or load a new block.
      if (prep.recalculate_flag & PREP_FLAG_RECALCULATE) {

        #ifdef PARKING_ENABLE
          if (prep.recalculate_flag & PREP_FLAG_PARKING) { prep.recalculate_flag &= ~(PREP_FLAG_RECALCULATE); }
          else { prep.recalculate_flag = false; }
        #else
          prep.recalculate_flag = false;
        #endif

      } else {

        // Load the Bresenham stepping data for the block.
        prep.st_block_index = st_next_block_index(prep.st_block_index);

        // Prepare and copy Bresenham algorithm segment data from the new planner block, so that
        // when the segment buffer completes the planner block, it may be discarded.
        st_prep_block = &st_block_buffer[prep.st_block_index];
        st_prep_block->direction_bits = pl_block->direction_bits;
        #ifdef ENABLE_DUAL_AXIS
          #if (DUAL_AXIS_SELECT == X_AXIS)
            if (st_prep_block->direction_bits & (1<<X_DIRECTION_BIT)) {
          #elif (DUAL_AXIS_SELECT == Y_AXIS)
            if (st_prep_block->direction_bits & (1<<Y_DIRECTION_BIT)) {
          #endif
            st_prep_block->direction_bits_dual = (1<<DUAL_DIRECTION_BIT);
          }  else { st_prep_block->direction_bits_dual = 0; }
        #endif
        uint8_t idx;
        #ifndef ADAPTIVE_MULTI_AXIS_STEP_SMOOTHING
          for (idx=0; idx<N_AXIS; idx++) { st_prep_block->steps[idx] = (pl_block->steps[idx] << 1); }
          st_prep_block->step_event_count = (pl_block->step_event_count << 1);
        #else
          // With AMASS enabled, bit-shift multiply all Bresenham data by the max AMASS level,
          // such that we never divide beyond the original data anywhere (no roundoff step loss).
          for (idx=0; idx<N_AXIS; idx++) { st_prep_block->steps[idx] = pl_block->steps[idx] << MAX_AMASS_LEVEL; }
          st_prep_block->step_event_count = pl_block->step_event_count << MAX_AMASS_LEVEL;
        #endif

        // Initialize segment buffer data for generating the segments.
        prep.steps_remaining = (float)pl_block->step_event_count;
        prep.step_per_mm = prep.steps_remaining/pl_block->millimeters;
        prep.req_mm_increment = REQ_MM_INCREMENT_SCALAR/prep.step_per_mm;
        prep.dt_remainder = 0.0; // Reset for new segment block

        if ((sys.step_control & STEP_CONTROL_EXECUTE_HOLD) || (prep.recalculate_flag & PREP_FLAG_DECEL_OVERRIDE)) {
          // New block loaded mid-hold. Override planner block entry speed to enforce deceleration.
          prep.current_speed = prep.exit_speed;
          pl_block->entry_speed_sqr = prep.exit_speed*prep.exit_speed;
          prep.recalculate_flag &= ~(PREP_FLAG_DECEL_OVERRIDE);
        } else {
          prep.current_speed = sqrt(pl_block->entry_speed_sqr);
        }

        #ifdef VARIABLE_SPINDLE
          // Setup laser mode variables. PWM rate adjusted motions will always complete with the
          // spindle off.
          st_prep_block->is_pwm_rate_adjusted = false;
          if (settings.flags & BITFLAG_LASER_MODE) {
            if (pl_block->condition & PL_COND_FLAG_SPINDLE_CCW) {
              // Pre-compute inverse programmed rate to speed up PWM updating per step segment.
              prep.inv_rate = 1.0/pl_block->programmed_rate;
              st_prep_block->is_pwm_rate_adjusted = true;
            }
          }
        #endif
      }
      /* ---------------------------------------------------------------------------------
         Compute the velocity profile of a new planner block based on its entry and exit
         speeds, or recompute the profile of a partially-completed planner block if the
         planner has updated it. For a commanded forced-deceleration, such as from a feed
         hold, override the planner velocities and decelerate to the target exit speed.
      */
      prep.mm_complete = 0.0; // Default velocity profile complete at 0.0mm from end of block.
      float inv_2_accel = 0.5/pl_block->acceleration;
      if (sys.step_control & STEP_CONTROL_EXECUTE_HOLD) { // [Forced Deceleration to Zero Velocity]
        // Compute velocity profile parameters for a feed hold in-progress. This profile overrides
        // the planner block profile, enforcing a deceleration to zero speed.
        prep.ramp_type = RAMP_DECEL;
        // Compute decelerate distance relative to end of block.
        float decel_dist = pl_block->millimeters - inv_2_accel*pl_block->entry_speed_sqr;
        if (decel_dist < 0.0) {
          // Deceleration through entire planner block. End of feed hold is not in this block.
          prep.exit_speed = sqrt(pl_block->entry_speed_sqr-2*pl_block->acceleration*pl_block->millimeters);
        } else {
          prep.mm_complete = decel_dist; // End of feed hold.
          prep.exit_speed = 0.0;
        }
      } else { // [Normal Operation]
        // Compute or recompute velocity profile parameters of the prepped planner block.
        prep.ramp_type = RAMP_ACCEL; // Initialize as acceleration ramp.
        prep.accelerate_until = pl_block->millimeters;

        float exit_speed_sqr;
        float nominal_speed;
        if (sys.step_control & STEP_CONTROL_EXECUTE_SYS_MOTION) {
          prep.exit_speed = exit_speed_sqr = 0.0; // Enforce stop at end of system motion.
        } else {
          exit_speed_sqr = plan_get_exec_block_exit_speed_sqr();
          prep.exit_speed = sqrt(exit_speed_sqr);
        }

        nominal_speed = plan_compute_profile_nominal_speed(pl_block);
        float nominal_speed_sqr = nominal_speed*nominal_speed;
        float intersect_distance =
            0.5*(pl_block->millimeters+inv_2_accel*(pl_block->entry_speed_sqr-exit_speed_sqr));

        if (pl_block->entry_speed_sqr > nominal_speed_sqr) { // Only occurs during override reductions.
          prep.accelerate_until = pl_block->millimeters - inv_2_accel*(pl_block->entry_speed_sqr-nominal_speed_sqr);
          if (prep.accelerate_until <= 0.0) { // Deceleration-only.
            prep.ramp_type = RAMP_DECEL;
            // Compute override block exit speed since it doesn't match the planner exit speed.
            prep.exit_speed = sqrt(pl_block->entry_speed_sqr - 2*pl_block->acceleration*pl_block->millimeters);
            prep.recalculate_flag |= PREP_FLAG_DECEL_OVERRIDE; // Flag to load next block as deceleration override.
          } else {
            // Decelerate to cruise or cruise-decelerate types. Guaranteed to intersect updated plan.
            prep.decelerate_after = inv_2_accel*(nominal_speed_sqr-exit_speed_sqr); // Should always be >= 0.0
            prep.maximum_speed = nominal_speed;
            prep.ramp_type = RAMP_DECEL_OVERRIDE;
          }
        } else if (intersect_distance > 0.0) {
          if (intersect_distance < pl_block->millimeters) { // Either trapezoid or triangle types
            // NOTE: For acceleration-cruise and cruise-only types, following calculation will be 0.0.
            prep.decelerate_after = inv_2_accel*(nominal_speed_sqr-exit_speed_sqr);
            if (prep.decelerate_after < intersect_distance) { // Trapezoid type
              prep.maximum_speed = nominal_speed;
              if (pl_block->entry_speed_sqr == nominal_speed_sqr) {
                // Cruise-deceleration or cruise-only type.
                prep.ramp_type = RAMP_CRUISE;
              } else {
                // Full-trapezoid or acceleration-cruise types
                prep.accelerate_until -= inv_2_accel*(nominal_speed_sqr-pl_block->entry_speed_sqr);
              }
            } else { // Triangle type
              prep.accelerate_until = intersect_distance;
              prep.decelerate_after = intersect_distance;
              prep.maximum_speed = sqrt(2.0*pl_block->acceleration*intersect_distance+exit_speed_sqr);
            }
          } else { // Deceleration-only type
            prep.ramp_type = RAMP_DECEL;
          }
        } else { // Acceleration-only type
          prep.accelerate_until = 0.0;
          prep.maximum_speed = prep.exit_speed;
        }
      }

      #ifdef VARIABLE_SPINDLE
        bit_true(sys.step_control, STEP_CONTROL_UPDATE_SPINDLE_PWM); // Force update whenever updating block.
      #endif
    }
    // Initialize new segment
    segment_t *prep_segment = &segment_buffer[segment_buffer_head];

    // Set new segment to point to the current segment data block.
    prep_segment->st_block_index = prep.st_block_index;

    /*------------------------------------------------------------------------------------
        Compute the average velocity of this new segment by determining the total distance
      traveled over the segment time DT_SEGMENT. The code first attempts to create a full
      segment based on the current ramp conditions. If the segment time is incomplete when
      terminating at a ramp state change, it continues to loop through the progressing ramp
      states to fill the remaining segment execution time. However, if an incomplete segment
      terminates at the end of the velocity profile, the segment is considered completed
      despite having a truncated execution time less than DT_SEGMENT.
        The velocity profile always progresses through: acceleration ramp, cruising state,
      and deceleration ramp. Each ramp's travel distance may range from zero to the length
      of the block. Velocity profiles can end either at the end of the planner block (typical)
      or mid-block at the end of a forced deceleration, such as from a feed hold.
    */
    float dt_max = DT_SEGMENT; // Maximum segment time
    float dt = 0.0; // Initialize segment time
    float time_var = dt_max; // Time worker variable
    float mm_var; // mm-Distance worker variable
    float speed_var; // Speed worker variable
    float mm_remaining = pl_block->millimeters; // New segment distance from end of block.
    float minimum_mm = mm_remaining-prep.req_mm_increment; // Guarantee at least one step.
    if (minimum_mm < 0.0) { minimum_mm = 0.0; }

    do {
      switch (prep.ramp_type) {
        case RAMP_DECEL_OVERRIDE:
          speed_var = pl_block->acceleration*time_var;
          if (prep.current_speed-prep.maximum_speed <= speed_var) {
            // Cruise or cruise-deceleration types only for deceleration override.
            mm_remaining = prep.accelerate_until;
            time_var = 2.0*(pl_block->millimeters-mm_remaining)/(prep.current_speed+prep.maximum_speed);
            prep.ramp_type = RAMP_CRUISE;
            prep.current_speed = prep.maximum_speed;
          } else { // Mid-deceleration override ramp.
            mm_remaining -= time_var*(prep.current_speed - 0.5*speed_var);
            prep.current_speed -= speed_var;
          }
          break;
        case RAMP_ACCEL:
          // NOTE: Acceleration ramp only computes during first do-while loop.
          speed_var = pl_block->acceleration*time_var;
          mm_remaining -= time_var*(prep.current_speed + 0.5*speed_var);
          if (mm_remaining < prep.accelerate_until) { // End of acceleration ramp.
            // Acceleration-cruise, acceleration-deceleration ramp junction, or end of block.
            mm_remaining = prep.accelerate_until; // NOTE: 0.0 at EOB
            time_var = 2.0*(pl_block->millimeters-mm_remaining)/(prep.current_speed+prep.maximum_speed);
            if (mm_remaining == prep.decelerate_after) { prep.ramp_type = RAMP_DECEL; }
            else { prep.ramp_type = RAMP_CRUISE; }
            prep.current_speed = prep.maximum_speed;
          } else { // Acceleration only.
            prep.current_speed += speed_var;
          }
          break;
        case RAMP_CRUISE:
          // NOTE: If maximum_speed*time_var value is too low, round-off can cause mm_var to not
          //   change. To prevent this, simply enforce a minimum speed threshold in the planner.
          mm_var = mm_remaining - prep.maximum_speed*time_var;
          if (mm_var < prep.decelerate_after) { // End of cruise.
            // Cruise-deceleration junction or end of block.
            time_var = (mm_remaining - prep.decelerate_after)/prep.maximum_speed;
            mm_remaining = prep.decelerate_after; // NOTE: 0.0 at EOB
            prep.ramp_type = RAMP_DECEL;
          } else { // Cruising only.
            mm_remaining = mm_var;
          }
          break;
        default: // case RAMP_DECEL:
          // NOTE: mm_var used as a misc worker variable to prevent errors when near zero speed.
          speed_var = pl_block->acceleration*time_var; // Used as delta speed (mm/min)
          if (prep.current_speed > speed_var) { // Check if at or below zero speed.
            // Compute distance from end of segment to end of block.
            mm_var = mm_remaining - time_var*(prep.current_speed - 0.5*speed_var); // (mm)
            if (mm_var > prep.mm_complete) { // Typical case. In deceleration ramp.
              mm_remaining = mm_var;
              prep.current_speed -= speed_var;
              break; // Segment complete. Exit switch-case statement. Continue do-while loop.
            }
          }
          // Otherwise, at end of block or end of forced-deceleration.
          time_var = 2.0*(mm_remaining-prep.mm_complete)/(prep.current_speed+prep.exit_speed);
          mm_remaining = prep.mm_complete;
          prep.current_speed = prep.exit_speed;
      }
      dt += time_var; // Add computed ramp time to total segment time.
      if (dt < dt_max) { time_var = dt_max - dt; } // **Incomplete** At ramp junction.
      else {
        if (mm_remaining > minimum_mm) { // Check for very slow segments with zero steps.
          // Increase segment time to ensure at least one step in segment. Override and loop
          // through distance calculations until minimum_mm or mm_complete.
          dt_max += DT_SEGMENT;
          time_var = dt_max - dt;
        } else {
          break; // **Complete** Exit loop. Segment execution time maxed.
        }
      }
    } while (mm_remaining > prep.mm_complete); // **Complete** Exit loop. Profile complete.
    #ifdef VARIABLE_SPINDLE
      /* -----------------------------------------------------------------------------------
        Compute spindle speed PWM output for step segment
      */
      if (st_prep_block->is_pwm_rate_adjusted || (sys.step_control & STEP_CONTROL_UPDATE_SPINDLE_PWM)) {
        if (pl_block->condition & (PL_COND_FLAG_SPINDLE_CW | PL_COND_FLAG_SPINDLE_CCW)) {
          float rpm = pl_block->spindle_speed;
          // NOTE: Feed and rapid overrides are independent of PWM value and do not alter laser power/rate.
          if (st_prep_block->is_pwm_rate_adjusted) { rpm *= (prep.current_speed * prep.inv_rate); }
          prep.current_spindle_pwm = spindle_compute_pwm_value(rpm);
        } else {
          sys.spindle_speed = 0.0;
          prep.current_spindle_pwm = SPINDLE_PWM_OFF_VALUE;
        }
        bit_false(sys.step_control,STEP_CONTROL_UPDATE_SPINDLE_PWM);
      }
      prep_segment->spindle_pwm = prep.current_spindle_pwm; // Reload segment PWM value
    #endif

    /* -----------------------------------------------------------------------------------
       Compute segment step rate, steps to execute, and apply necessary rate corrections.
       NOTE: Steps are computed by direct scalar conversion of the millimeter distance
       remaining in the block, rather than incrementally tallying the steps executed per
       segment. This helps in removing floating point round-off issues of several additions.
    */
    float step_dist_remaining = prep.step_per_mm*mm_remaining; // Convert mm_remaining to steps
    float n_steps_remaining = ceil(step_dist_remaining); // Round-up current steps remaining
    float last_n_steps_remaining = ceil(prep.steps_remaining); // Round-up last steps remaining
    prep_segment->n_step = last_n_steps_remaining-n_steps_remaining; // Compute number of steps to execute.

    // Bail if we are at the end of a feed hold and don't have a step to execute.
    if (prep_segment->n_step == 0) {
      if (sys.step_control & STEP_CONTROL_EXECUTE_HOLD) {
        // Less than one step to decelerate to zero speed, but already very close. AMASS
        // requires full steps to execute. So, just bail.
        bit_true(sys.step_control,STEP_CONTROL_END_MOTION);
        #ifdef PARKING_ENABLE
          if (!(prep.recalculate_flag & PREP_FLAG_PARKING)) { prep.recalculate_flag |= PREP_FLAG_HOLD_PARTIAL_BLOCK; }
        #endif
        return; // Segment not generated, but current step data still retained.
      }
    }

    // Compute segment step rate. Since steps are integers and mm distances traveled are not,
    // the end of every segment can have a partial step of varying magnitudes that are not
    // executed, because the stepper ISR requires whole steps due to the AMASS algorithm. To
    // compensate, we track the time to execute the previous segment's partial step and simply
    // apply it with the partial step distance to the current segment, so that it minutely
    // adjusts the whole segment rate to keep step output exact.
    dt += prep.dt_remainder; // Apply previous segment partial step execute time
    float inv_rate = dt/(last_n_steps_remaining - step_dist_remaining); // Compute adjusted step rate inverse

    // Compute CPU cycles per step for the prepped segment. (F_CPU=72MHz -> 72 MHz timer ticks.)
    // PORT FIX (~172x step-rate bug, the buzz/clunk): grbl evaluates this constant in 32-bit int
    // math, i.e. F_CPU*60 = 4.32e9 at 72MHz, which overflows uint32 and wraps to 25,032,704. AVR's
    // 16MHz gives 9.6e8 (fits), so stock grbl never trips it. A double literal keeps it exact.
    uint32_t cycles = ceil( (TICKS_PER_MICROSECOND*1000000.0*60.0)*inv_rate ); // (cycles/step)

    #ifdef DBG_RATE_TRACE
    // Deep-dive: snapshot the segment inputs to localize the ~170x rate error.
    rate_trace_dbg.step_per_mm_x1000  = (uint32_t)(prep.step_per_mm*1000.0f);
    rate_trace_dbg.max_speed_x1000    = (uint32_t)(prep.maximum_speed*1000.0f);
    rate_trace_dbg.prog_rate_x1000    = (uint32_t)(pl_block->programmed_rate*1000.0f);
    rate_trace_dbg.rapid_rate_x1000   = (uint32_t)(pl_block->rapid_rate*1000.0f);
    rate_trace_dbg.n_step             = (uint32_t)prep_segment->n_step;
    rate_trace_dbg.dt_us              = (uint32_t)(dt*60000000.0f);
    rate_trace_dbg.steps_remaining    = (uint32_t)prep.steps_remaining;
    rate_trace_dbg.mm_remaining_x1000 = (uint32_t)(mm_remaining*1000.0f);
    rate_trace_dbg.cycles             = cycles; // what the prep actually computed
    rate_trace_dbg.denom_x1000        = (uint32_t)((last_n_steps_remaining - step_dist_remaining)*1000.0f);
    rate_trace_dbg.head               = segment_buffer_head; // buffer write slot
    rate_trace_dbg.tail               = segment_buffer_tail; // ISR read slot
    #endif

    #ifdef ADAPTIVE_MULTI_AXIS_STEP_SMOOTHING
      // Compute step timing and multi-axis smoothing level.
      // NOTE: AMASS overdrives the timer with each level, so only one prescalar is required.
      if (cycles < AMASS_LEVEL1) { prep_segment->amass_level = 0; }
      else {
        if (cycles < AMASS_LEVEL2) { prep_segment->amass_level = 1; }
        else if (cycles < AMASS_LEVEL3) { prep_segment->amass_level = 2; }
        else { prep_segment->amass_level = 3; }
        cycles >>= prep_segment->amass_level;
        prep_segment->n_step <<= prep_segment->amass_level;
      }
      if (cycles < (1UL << 16)) { prep_segment->cycles_per_tick = cycles; } // < 65536
      else { prep_segment->cycles_per_tick = 0xffff; } // Just set the slowest speed possible.
    #else
      // Compute step timing and timer prescalar for normal step generation. (Inert: AMASS on.)
      if (cycles < (1UL << 16)) { // < 65536
        prep_segment->prescaler = 1; // prescaler: 0
        prep_segment->cycles_per_tick = cycles;
      } else if (cycles < (1UL << 19)) { // < 524288
        prep_segment->prescaler = 2; // prescaler: 8
        prep_segment->cycles_per_tick = cycles >> 3;
      } else {
        prep_segment->prescaler = 3; // prescaler: 64
        if (cycles < (1UL << 22)) { // < 4194304
          prep_segment->cycles_per_tick =  cycles >> 6;
        } else { // Just set the slowest speed possible. (Around 4 step/sec.)
          prep_segment->cycles_per_tick = 0xffff;
        }
      }
    #endif
    // Segment complete! Increment segment buffer indices, so stepper ISR can immediately execute it.
    segment_buffer_head = segment_next_head;
    if ( ++segment_next_head == SEGMENT_BUFFER_SIZE ) { segment_next_head = 0; }

    // Update the appropriate planner and segment data.
    pl_block->millimeters = mm_remaining;
    prep.steps_remaining = n_steps_remaining;
    prep.dt_remainder = (n_steps_remaining - step_dist_remaining)*inv_rate;

    // Check for exit conditions and flag to load next planner block.
    if (mm_remaining == prep.mm_complete) {
      // End of planner block or forced-termination. No more distance to be executed.
      if (mm_remaining > 0.0) { // At end of forced-termination.
        // Reset prep parameters for resuming and then bail. Allow the stepper ISR to complete
        // the segment queue, where realtime protocol will set new state upon receiving the
        // cycle stop flag from the ISR. Prep_segment is blocked until then.
        bit_true(sys.step_control,STEP_CONTROL_END_MOTION);
        #ifdef PARKING_ENABLE
          if (!(prep.recalculate_flag & PREP_FLAG_PARKING)) { prep.recalculate_flag |= PREP_FLAG_HOLD_PARTIAL_BLOCK; }
        #endif
        return; // Bail!
      } else { // End of planner block
        // The planner block is complete. All steps are set to be executed in the segment buffer.
        if (sys.step_control & STEP_CONTROL_EXECUTE_SYS_MOTION) {
          bit_true(sys.step_control,STEP_CONTROL_END_MOTION);
          return;
        }
        pl_block = NULL; // Set pointer to indicate check and load next planner block.
        plan_discard_current_block();
      }
    }

  }
}


// Called by realtime status reporting to fetch the current speed being executed. (Verbatim
// from grbl stepper.c.) This is not exactly the current speed, but the speed computed in the
// last step segment in the segment buffer. It will always be behind by up to the number of
// segment blocks (-1) divided by the ACCELERATION TICKS PER SECOND in seconds.
float st_get_realtime_rate()
{
  if (sys.state & (STATE_CYCLE | STATE_HOMING | STATE_HOLD | STATE_JOG | STATE_SAFETY_DOOR)){
    return prep.current_speed;
  }
  return 0.0f;
}
#endif