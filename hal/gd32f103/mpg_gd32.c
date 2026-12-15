/*
  mpg_gd32.c — see mpg_gd32.h.

  The EXTI1 ISR mirrors estop_gd32.c's EXTI2 (acknowledge pending, PRIMASK
  save/restore, Cortex-M-gated so host builds get a stub). The ISR stays
  minimal: ack + read A/B + one pure-integer decode step + counter bump —
  no floats, no uart, no blocking calls (the stepper/serial ISRs must not
  wait on it).

  Decode-mode knob: MPG_DECODE_1X = stock parity (spec 00 audit: EXTI1 on
  PA1/B both edges -> count on the B falling edge, sign from A). A true 4X
  would ALSO need EXTI0 (PA0 = A) armed — both lines, both edges, shared
  state machine (mpg_quad_update is idempotent per sample, so duplicate
  invocations cannot double-count). Keep 1X until the bench confirms stock
  parity and the owner picks the resolution (dirty-agent Q25).

  Part of open-genmitsu. GPLv3.
*/
#include "gd32f103.h"      /* EXTI/AFIO/NVIC registers (+ host-test relocation) */
#include "mpg_gd32.h"
#include "gpio_gd32f103.h" /* gpio_port_t / gpio_read / gpio_configure / clocks */
#include "board_config.h"  /* BOARD_MPG_* pin map (bench-resolved 2026-12-12) */

/* GD32F10x UM Table 6-2: EXTI line 1 = IRQ 7 (vector index 23). Cross-check:
   spec 00 records the stock MPG on EXTI1 = IRQ7; gd32f103.h pins EXTI2 = IRQ8
   (the E-stop's earlier IRQ9 mistake is documented there). */
#define MPG_EXTI1_IRQn 7

#define MPG_DECODE_MODE MPG_DECODE_1X   /* stock parity — see header note */

static const gpio_port_t mpg_a_port = (gpio_port_t)BOARD_MPG_A_PORT;
static const uint32_t    mpg_a_pin  = (uint32_t)BOARD_MPG_A_PIN;
static const gpio_port_t mpg_b_port = (gpio_port_t)BOARD_MPG_B_PORT;
static const uint32_t    mpg_b_pin  = (uint32_t)BOARD_MPG_B_PIN;

static mpg_quad_t s_quad;
static volatile uint32_t s_raw;      /* cumulative wheel count (wrap-safe) */
static uint32_t s_last_read;         /* last value reported by take_delta */

void mpg_gd32_init(void)
{
  /* Pin clocks (board_init_io already enabled A/B/C — idempotent OR so this
     TU does not depend on call order) + AFIO (gpio_release_debug_pins also
     enables it; same reason). */
  gpio_clock_enable(GPIO_PORT_A);
  gpio_clock_enable(GPIO_PORT_B);
  gpio_clock_enable(GPIO_PORT_C);
  RCC_APB2ENR |= RCC_APB2ENR_AFIOEN;

  /* Encoder A/B: pull-up inputs (the pendant drives them; PU = clean idle). */
  gpio_configure(mpg_a_port, mpg_a_pin, GPIO_MODE_INPUT_PU);
  gpio_configure(mpg_b_port, mpg_b_pin, GPIO_MODE_INPUT_PU);

  /* Selection lines: pull-up inputs — ACTIVE-LOW, bench-verified 2026-12-12
     (a selected line is pulled LOW by the dial contact; at rest the pull-up
     holds HIGH). PB4 = NJTRST: board_init_io()'s gpio_release_debug_pins()
     frees it before this runs. PA12 may also wire to the USB D+ pads (same
     pin, harmless: input mode wins here). */
  gpio_configure((gpio_port_t)BOARD_MPG_AXIS_X_PORT,  BOARD_MPG_AXIS_X_PIN,
                 GPIO_MODE_INPUT_PU);
  gpio_configure((gpio_port_t)BOARD_MPG_AXIS_Y_PORT,  BOARD_MPG_AXIS_Y_PIN,
                 GPIO_MODE_INPUT_PU);
  gpio_configure((gpio_port_t)BOARD_MPG_AXIS_Z_PORT,  BOARD_MPG_AXIS_Z_PIN,
                 GPIO_MODE_INPUT_PU);
  gpio_configure((gpio_port_t)BOARD_MPG_STEP_X1_PORT,   BOARD_MPG_STEP_X1_PIN,
                 GPIO_MODE_INPUT_PU);
  gpio_configure((gpio_port_t)BOARD_MPG_STEP_X10_PORT,  BOARD_MPG_STEP_X10_PIN,
                 GPIO_MODE_INPUT_PU);
  gpio_configure((gpio_port_t)BOARD_MPG_STEP_X100_PORT, BOARD_MPG_STEP_X100_PIN,
                 GPIO_MODE_INPUT_PU);

  /* AFIO: EXTI line 1 source = the B channel's port (EXTI1 = pin 1 of the
     selected port; stock parity: PA1 = B). DERIVED from BOARD_MPG_B_PORT —
     never a hardcoded port (spec 10 §4c HAL strategy, owner 2026-12-12: a
     different board may wire B elsewhere; same pattern as estop_gd32.c's
     line-2 select). Preserve the other lines' selections (0xFFFFFFF0 masks
     bits [3:0] only). */
  uint32_t b_sel;
  switch (BOARD_MPG_B_PORT) {
    case 'A': b_sel = 0x0UL; break;   /* EXTI1_SS = PA1 */
    case 'B': b_sel = 0x1UL; break;   /* EXTI1_SS = PB1 */
    case 'C': b_sel = 0x2UL; break;   /* EXTI1_SS = PC1 */
    default:  return;                 /* unsupported port: fail safe, no arm
                                         (selection lines above are already
                                         configured; sampling still works) */
  }
  AFIO_EXTISS0 = (AFIO_EXTISS0 & 0xFFFFFFF0UL) | b_sel;

  /* Both edges (stock parity), clear any stale pending BEFORE arming (no
     spurious count at boot), unmask the line. */
  EXTI_RTEN  |= (1UL << 1);
  EXTI_FTEN  |= (1UL << 1);
  EXTI_PD     = (1UL << 1);
  EXTI_INTEN |= (1UL << 1);

  /* EXTI1 = IRQ 7 (< 32) -> NVIC bank 0: clear pending, then enable. */
  NVIC_ICPR0 = (1UL << MPG_EXTI1_IRQn);
  NVIC_ISER0 = (1UL << MPG_EXTI1_IRQn);

  mpg_quad_reset(&s_quad);
  s_raw = 0;
  s_last_read = 0;
}

#if defined(__arm__) && defined(__thumb__)
void EXTI1_IRQHandler(void)
{
  uint32_t primask;
  __asm volatile ("mrs %0, PRIMASK" : "=r" (primask) :: "memory");

  EXTI_PD = (1UL << 1);             /* acknowledge (write-1-to-clear) line 1 */

  /* Read both channels now (A sets the direction of the B-falling count).
     One pure-integer decode step; re-feeding the same levels adds 0
     (idempotent), so an edge landing during this ISR cannot corrupt the
     count — the next invocation sees the new levels. */
  const int a = gpio_read(mpg_a_port, mpg_a_pin) ? 1 : 0;
  const int b = gpio_read(mpg_b_port, mpg_b_pin) ? 1 : 0;
  int d = mpg_quad_update(&s_quad, a, b, MPG_DECODE_MODE);
  /* Board knob (HAL strategy — direction is a board fact): bench-verified
     2026-12-12, the core convention (A high on B falling = +1) counts CW
     negative on this board's wiring; BOARD_MPG_DIR_INVERT=1 makes +1 =
     clockwise (owner's convention). Mode-independent: applies to 1X and 4X
     alike, and raw_count/take_delta both see the corrected sign. */
#if BOARD_MPG_DIR_INVERT
  d = -d;
#endif
  if (d != 0) { s_raw += (uint32_t)d; }

  __asm volatile ("msr PRIMASK, %0" :: "r" (primask) : "memory");
}
#else
/* Host build: the ISR body is Cortex-M-gated (same pattern as estop_gd32.c);
   the host test drives the decode logic via features/mpg directly. */
void EXTI1_IRQHandler(void) { }
#endif

int32_t mpg_gd32_take_delta(void)
{
  const uint32_t now = s_raw;                        /* one volatile read */
  const int32_t  d   = (int32_t)(now - s_last_read); /* unsigned: wrap-safe */
  s_last_read = now;
  return d;
}

uint32_t mpg_gd32_raw_count(void)
{
  return s_raw;
}

/* Selection-line level normalized to the decoder's ACTIVE-LOW contract
   (selected = 0, rest = 1). Boards whose dials wire to VCC instead
   (BOARD_MPG_ACTIVE_LOW = 0) invert here — config, not code (spec 10 §4b,
   owner HAL-strategy reminder 2026-12-12). The A/B channels are NOT touched
   by the knob: the encoder drives real levels into the quadrature state
   machine. */
static int mpg_line_level(gpio_port_t port, uint32_t pin)
{
  const int lvl = gpio_read(port, pin) ? 1 : 0;
#if BOARD_MPG_ACTIVE_LOW
  return lvl;      /* active-low: selected reads 0 — pass through */
#else
  return !lvl;     /* active-high: selected reads 1 — invert to contract */
#endif
}

void mpg_gd32_sample_selection(int *axis, int *mult)
{
  const int ax = mpg_axis_decode(
      mpg_line_level((gpio_port_t)BOARD_MPG_AXIS_X_PORT,  BOARD_MPG_AXIS_X_PIN),
      mpg_line_level((gpio_port_t)BOARD_MPG_AXIS_Y_PORT,  BOARD_MPG_AXIS_Y_PIN),
      mpg_line_level((gpio_port_t)BOARD_MPG_AXIS_Z_PORT,  BOARD_MPG_AXIS_Z_PIN));
  const int mu = mpg_mult_decode(
      mpg_line_level((gpio_port_t)BOARD_MPG_STEP_X1_PORT,   BOARD_MPG_STEP_X1_PIN),
      mpg_line_level((gpio_port_t)BOARD_MPG_STEP_X10_PORT,  BOARD_MPG_STEP_X10_PIN),
      mpg_line_level((gpio_port_t)BOARD_MPG_STEP_X100_PORT, BOARD_MPG_STEP_X100_PIN));
  if (axis) { *axis = ax; }
  if (mult) { *mult = mu; }
}