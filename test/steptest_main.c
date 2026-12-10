/*
  steptest_main.c — GD32F103 stepper STEP-PATH bench test firmware (open-genmitsu).

  PURPOSE: isolate the stepper STEP SIGNAL CHAIN + TB67S109A driver from grbl's
  motion logic. Emits a direct, known-rate step pulse train (TIM2 step-rate +
  TIM3 pulse-width one-shot — the same two-timer mechanism the real engine and
  the vendor firmware use) on the board step/dir pins, with serial control of
  axis / rate / direction / driver-enable. No grbl, no planner, no settings.

  WHY: the "inverse-feed / ~30 Hz jitter, steppers barely move" symptom under the
  full firmware could be (a) a grbl-path rate/config bug or (b) a hardware /
  signal-chain fault (opto+NE555 edge, driver, enable, dir). This image settles
  it: if the motor tracks a known slow rate here, the hardware + signal chain are
  good and the bug is in the grbl path; if it jitters/doesn't move here too, it
  is hardware. It also reports the ACTUAL timer config (ARR/PSC/Hz), so the
  emitted rate is verifiable, not assumed. Per-axis dir + enable help resolve the
  open $3/dir-invert question (spec 16 review D1).

  SAFETY: steppers MAY be connected and WILL move when enabled + run. Boots SAFE:
  drivers DISABLED (PA15 high), step/dir idle LOW, nothing stepping. Intended
  sequence: 'e' (enable) -> a slow rate preset ('1'=50 Hz) -> observe -> 'o' stop.
  Keep the E-stop handy. Rate capped at 5000 Hz (drivers heatsunk / thermally
  limited — do not push higher). Change axis/rate while stopped.

  Built by `make steptest` -> build/steptest/firmware.bin (drop on the SD card as
  firmware.bin). Part of open-genmitsu. GPLv3.
*/
#include <stdint.h>
#include <stdbool.h>

#include "gd32f103.h"        /* TIM2/TIM3, NVIC, RCC, GPIOA_BOP/BC, AIRCR */
#include "board_init.h"      /* board_init_io: safe pin states + SWJ release */
#include "board_config.h"    /* step/dir/enable pin numbers (machine-specific) */
#include "stepper_gd32.h"    /* st_gd32_step_rate_config / st_gd32_pulse_ticks */

/* Provided by uart_gd32f103.c / system_gd32f103.c (as for banner/iotest/spindletest). */
void uart1_init(uint32_t baud);
void uart1_send_string(const char *s);
int  uart1_available(void);
int  uart1_getc(void);
void delay_ms(uint32_t ms);

/* ---- Board pin masks (all GPIOA; numbers from board_config.h) ---- */
#define X_STEP  (1UL << BOARD_X_STEP_PIN)      /* PA2 */
#define Y_STEP  (1UL << BOARD_Y_STEP_PIN)      /* PA3 */
#define Z_STEP  (1UL << BOARD_Z_STEP_PIN)      /* PA4 */
#define X_DIR   (1UL << BOARD_X_DIR_PIN)       /* PA5 */
#define Y_DIR   (1UL << BOARD_Y_DIR_PIN)       /* PA6 */
#define Z_DIR   (1UL << BOARD_Z_DIR_PIN)       /* PA7 */
#define EN_MASK (1UL << BOARD_STEP_ENABLE_PIN) /* PA15 */

#define RATE_MIN_HZ 20UL
#define RATE_MAX_HZ 5000UL

/* ---- Runtime state ---- */
static volatile uint32_t g_axis_mask;  /* step pins pulsed together (ISR-read) */
static volatile bool     g_running;    /* step train active (ISR-read) */
static int               g_sel = -1;   /* selected axis: 0=X 1=Y 2=Z, -1=all */
static uint32_t          g_dir_level;  /* bit i = dir-pin level for axis i */
static uint32_t          g_rate_hz;    /* target step rate */
static uint32_t          g_psc, g_arr; /* actual TIM2 prescaler / ARR */
static bool              g_enabled;    /* driver-enable (PA15) state */

static void send_u32(uint32_t v)
{
  char buf[11]; int i = 10; buf[10] = '\0';
  do { buf[--i] = (char)('0' + (v % 10)); v /= 10; } while (v);
  uart1_send_string(&buf[i]);
}

static uint32_t actual_rate_hz(void)
{
  uint32_t period = (g_arr + 1UL) * (g_psc + 1UL);
  return period ? (STEPPER_TIM_CLK_HZ / period) : 0;
}

/* Drive the three dir pins to g_dir_level (atomic BOP/BC). */
static void apply_dir(void)
{
  uint32_t set = 0, clr = 0;
  if (g_dir_level & 1UL) { set |= X_DIR; } else { clr |= X_DIR; }
  if (g_dir_level & 2UL) { set |= Y_DIR; } else { clr |= Y_DIR; }
  if (g_dir_level & 4UL) { set |= Z_DIR; } else { clr |= Z_DIR; }
  GPIOA_BOP = set;
  GPIOA_BC  = clr;
}

/* PA15: LOW = drivers enabled, HIGH = disabled (matches $4=0 / dirty-agent Q11). */
static void set_enable(bool en)
{
  if (en) { GPIOA_BC  = EN_MASK; }   /* PA15 low  */
  else    { GPIOA_BOP = EN_MASK; }   /* PA15 high */
  g_enabled = en;
  uart1_send_string(en ? "[en] drivers ENABLED (PA15 low)\r\n"
                       : "[en] drivers disabled (PA15 high)\r\n");
}

static void stop(void)
{
  g_running = false;
  TIM2_CR1 &= ~TIM_CR1_CEN;   /* halt the step-rate counter */
  TIM2_SR   = 0;
  GPIOA_BC  = g_axis_mask;    /* make sure no step pin is left high */
}

static void run(void)
{
  if (!g_enabled) {
    uart1_send_string("[warn] drivers DISABLED — press 'e'; motors will not move\r\n");
  }
  TIM2_CNT = 0;
  TIM2_SR  = 0;
  TIM2_CR1 |= TIM_CR1_CEN;
  g_running = true;
}

/* Configure TIM2 for `hz` steps/s via the shared timing core, then (re)start. */
static void set_rate(uint32_t hz)
{
  if (hz < RATE_MIN_HZ) { hz = RATE_MIN_HZ; }
  if (hz > RATE_MAX_HZ) { hz = RATE_MAX_HZ; }
  uint32_t psc, arr;
  if (st_gd32_step_rate_config(STEPPER_TIM_CLK_HZ / hz, &psc, &arr) != 0) {
    uart1_send_string("[rate] invalid\r\n"); return;
  }
  g_rate_hz = hz; g_psc = psc; g_arr = arr;
  TIM2_PSC = psc;
  TIM2_ARR = arr;
  uart1_send_string("[rate] target="); send_u32(hz);
  uart1_send_string(" Hz  actual="); send_u32(actual_rate_hz());
  uart1_send_string(" Hz  ARR="); send_u32(arr);
  uart1_send_string(" PSC="); send_u32(psc); uart1_send_string("\r\n");
  if (g_running) { TIM2_CNT = 0; TIM2_SR = 0; }  /* apply cleanly mid-run */
}

static void select_axis(int sel)
{
  stop();                 /* never change the pulse mask mid-pulse */
  g_sel = sel;
  g_axis_mask = (sel < 0) ? (X_STEP | Y_STEP | Z_STEP)
                : (sel == 0) ? X_STEP : (sel == 1) ? Y_STEP : Z_STEP;
  uart1_send_string("[axis] ");
  uart1_send_string(sel < 0 ? "X+Y+Z" : (sel == 0 ? "X" : (sel == 1 ? "Y" : "Z")));
  uart1_send_string("\r\n");
}

static void flip_dir(void)
{
  if (g_sel >= 0) { g_dir_level ^= (1UL << g_sel); }
  else            { g_dir_level ^= 0x7UL; }
  apply_dir();
  uart1_send_string("[dir] X="); send_u32(g_dir_level & 1);
  uart1_send_string(" Y="); send_u32((g_dir_level >> 1) & 1);
  uart1_send_string(" Z="); send_u32((g_dir_level >> 2) & 1); uart1_send_string("\r\n");
}

/* One manual pulse (busy-wait width; only while stopped). */
static void single_step(void)
{
  if (g_running) { uart1_send_string("[step] 'o' (stop) first\r\n"); return; }
  GPIOA_BOP = g_axis_mask;
  for (volatile uint32_t i = 0; i < 4000; i++) { }  /* ~tens of us (approx) */
  GPIOA_BC  = g_axis_mask;
  uart1_send_string("[step] one pulse\r\n");
}

static const char *axis_name(void)
{
  return (g_sel == 0) ? "X" : (g_sel == 1) ? "Y" : (g_sel == 2) ? "Z" : "XYZ";
}

static void report(void)
{
  uart1_send_string("[report] axis="); uart1_send_string(axis_name());
  uart1_send_string("  rate="); send_u32(g_rate_hz);
  uart1_send_string(" Hz (actual "); send_u32(actual_rate_hz());
  uart1_send_string(")  ARR="); send_u32(g_arr);
  uart1_send_string(" PSC="); send_u32(g_psc);
  uart1_send_string("  dir X="); send_u32(g_dir_level & 1);
  uart1_send_string(" Y="); send_u32((g_dir_level >> 1) & 1);
  uart1_send_string(" Z="); send_u32((g_dir_level >> 2) & 1);
  uart1_send_string("  en="); uart1_send_string(g_enabled ? "ON" : "OFF");
  uart1_send_string("  "); uart1_send_string(g_running ? "RUNNING" : "stopped");
  uart1_send_string("\r\n");
}

static void help(void)
{
  uart1_send_string("[help] 'e'n/'d'isable  '1'..'5'=50/100/250/500/1000Hz (runs)  "
                    "'+'/-' rate +/-50  'x','y','z','a'll=axis  'f'=flip dir  "
                    "'s'tep=one pulse  'r'eport  'o'=stop  'Q'=soft reset  'h'elp\r\n");
}

/* ---- Stepper ISRs (override the startup weak defaults) ---- */
void TIM2_IRQHandler(void)   /* IRQ28: step-rate */
{
  TIM2_SR = ~TIM_SR_UIF;
  if (!g_running) { return; }
  GPIOA_BOP = g_axis_mask;          /* step pin(s) HIGH */
  TIM3_CNT  = 0;
  TIM3_SR   = 0;
  TIM3_CR1 |= TIM_CR1_CEN;          /* arm the pulse-width one-shot */
}

void TIM3_IRQHandler(void)   /* IRQ29: pulse-width reset (higher NVIC prio) */
{
  TIM3_SR = ~TIM_SR_UIF;
  GPIOA_BC = g_axis_mask;           /* step pin(s) LOW after the pulse width */
}

static void tim_init(void)
{
  RCC_APB1ENR |= RCC_APB1ENR_TIM2EN | RCC_APB1ENR_TIM3EN;

  /* TIM2: step-rate generator (up-count; PSC/ARR set by set_rate). Armed but
     NOT started (CEN=0) until run(). */
  TIM2_CR1  = 0;
  TIM2_PSC  = 0;
  TIM2_ARR  = 0xFFFF;
  TIM2_CNT  = 0;
  TIM2_SR   = 0;
  TIM2_DIER = TIM_DIER_UIE;

  /* TIM3: pulse-width one-shot (OPM). ARR = 10 us @ 72 MHz = 720 ticks, the
     stock $0 baseline (far inside the TB67S109A ~300 ns CLK minimum). */
  TIM3_CR1  = TIM_CR1_OPM;
  TIM3_PSC  = 0;
  TIM3_ARR  = st_gd32_pulse_ticks(10) - 1;
  TIM3_CNT  = 0;
  TIM3_SR   = 0;
  TIM3_DIER = TIM_DIER_UIE;

  /* NVIC: TIM3 (pulse reset) outranks TIM2 (step) so a pulse always ends on time. */
  NVIC_IPR(TIM3_IRQn) = 1u << 4;
  NVIC_IPR(TIM2_IRQn) = 2u << 4;
  NVIC_ICPR0 = (1UL << TIM2_IRQn) | (1UL << TIM3_IRQn);
  NVIC_ISER0  = (1UL << TIM2_IRQn) | (1UL << TIM3_IRQn);
}

static void poll_rx(void)
{
  while (uart1_available()) {
    int c = uart1_getc();
    if      (c == 'e') { set_enable(true); }
    else if (c == 'd') { set_enable(false); }
    else if (c == '1') { set_rate(50);   run(); }
    else if (c == '2') { set_rate(100);  run(); }
    else if (c == '3') { set_rate(250);  run(); }
    else if (c == '4') { set_rate(500);  run(); }
    else if (c == '5') { set_rate(1000); run(); }
    else if (c == '+') { set_rate(g_rate_hz + 50); }
    else if (c == '-') { set_rate((g_rate_hz >= RATE_MIN_HZ + 50) ? g_rate_hz - 50 : RATE_MIN_HZ); }
    else if (c == 'x') { select_axis(0); }
    else if (c == 'y') { select_axis(1); }
    else if (c == 'z') { select_axis(2); }
    else if (c == 'a') { select_axis(-1); }
    else if (c == 'f') { flip_dir(); }
    else if (c == 's') { single_step(); }
    else if (c == 'r') { report(); }
    else if (c == 'o') { stop(); uart1_send_string("[stop]\r\n"); }
    else if (c == 'h') { help(); }
    else if (c == 'Q') {
      uart1_send_string("[cmd] software reset\r\n");
      delay_ms(5);
      AIRCR = AIRCR_VECTKEY | AIRCR_SYSRESETREQ;
      for (;;) { /* not reached */ }
    }
  }
}

int main(void)
{
  uart1_init(115200);
  board_init_io();     /* safe pins: step/dir LOW, PA15 enable HIGH (disabled) */
  set_enable(false);   /* explicit: drivers disabled at boot */
  g_axis_mask = X_STEP | Y_STEP | Z_STEP;
  tim_init();          /* clocks + timer config + NVIC */
  set_rate(100);       /* prime the config (armed, not started) */
  g_running = false;

  uart1_send_string("\r\n=== open-genmitsu STEPPER step-path test ===\r\n");
  uart1_send_string("GD32F103 @ 72 MHz | TIM2 rate + TIM3 pulse | step PA2/3/4 dir PA5/6/7 en PA15\r\n");
  uart1_send_string("SAFETY: steppers MAY move. Boots DISABLED + stopped. Sequence: 'e' -> '1'(50Hz) -> observe -> 'o'.\r\n");
  uart1_send_string("E-stop handy. Rate capped 5000 Hz. 'h'=help\r\n");
  report();

  uint32_t hb = 0;
  for (;;) {
    for (uint32_t slice = 0; slice < 20; slice++) { delay_ms(50); poll_rx(); }
    if ((++hb % 4UL) == 0UL) {   /* ~4 s heartbeat */
      uart1_send_string("alive "); uart1_send_string(g_running ? "RUNNING" : "idle");
      uart1_send_string(" rate="); send_u32(actual_rate_hz()); uart1_send_string("\r\n");
    }
  }
  return 0; /* not reached */
}