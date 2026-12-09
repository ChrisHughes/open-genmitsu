/*
  spindletest_main.c — M2(c) spindle/laser PWM bench test firmware (GD32F103).

  PURPOSE: validate the native spindle driver's HARDWARE layer (TIM1 CH1 PWM on
  the board spindle pin) on the bench BEFORE full grbl integration — and resolve
  the PWM polarity question (BOARD_SPINDLE_PWM_INVERT) by observation, per the
  owner's 2026-12-08 call ("test with real hardware, not an oscilloscope").

  It exercises the REAL init path: spindle_gd32_hw_init() — the same grbl-free
  hardware layer spindle_init() calls — plus the real grbl 0-255 -> TIM1 0-999
  duty scale (spindle_gd32_duty_from_pwm). No grbl, no motion: step/dir/limits
  come up safe via board_init_io() and are never pulsed.

  SAFETY: the spindle/laser load MAY be physically connected. The image boots
  OFF (duty 0). Raise duty gradually ('1' low, then '+' steps), keep the E-stop
  handy, and watch/listen for the spindle or laser. If power is INVERTED (low
  duty = fast/bright, or it runs on an OFF command), reflash with
  BOARD_SPINDLE_PWM_INVERT=1 (a one-line board_config change).

  Built by `make spindletest` -> build/spindletest/firmware.bin (drop on the SD
  card as firmware.bin). Part of open-genmitsu. GPLv3.
*/
#include <stdint.h>
#include <stdbool.h>

#include "gd32f103.h"          /* AIRCR (software reset) */
#include "board_init.h"        /* board_init_io: safe pin states */
#include "board_config.h"      /* spindle pin + polarity knob (echoed in report) */
#include "spindle_hw_gd32.h"   /* spindle_gd32_hw_init / spindle_gd32_set_duty */
#include "spindle_gd32.h"      /* spindle_gd32_duty_from_pwm + SPINDLE_TIM_ARR */

void uart1_init(uint32_t baud);
void uart1_send_string(const char *s);
int  uart1_available(void);
int  uart1_getc(void);
void delay_ms(uint32_t ms);

static uint8_t g_duty = 0;   /* grbl 8-bit PWM 0..255 (the user-facing unit) */

static void send_u32(uint32_t v)
{
  char buf[11];
  int i = 10;
  buf[10] = '\0';
  do { buf[--i] = (char)('0' + (v % 10)); v /= 10; } while (v);
  uart1_send_string(&buf[i]);
}

/* Apply a grbl 8-bit PWM duty (0..255) through the REAL scale + hardware write,
   then echo the resulting CCR + a human state label. */
static void set_duty(uint8_t pwm)
{
  uint32_t ccr = spindle_gd32_duty_from_pwm(pwm);
  g_duty = pwm;
  spindle_gd32_set_duty(ccr);

  uart1_send_string("[duty] "); send_u32(pwm); uart1_send_string("/255  CCR=");
  send_u32(ccr); uart1_send_string("/"); send_u32(SPINDLE_TIM_ARR);
  uart1_send_string(pwm == 0   ? "  OFF\r\n"
                  : pwm >= 200 ? "  FULL\r\n"
                  : pwm >= 100 ? "  MID\r\n"
                                : "  LOW\r\n");
}

static void report(void)
{
  uart1_send_string("[report] duty="); send_u32(g_duty);
  uart1_send_string("/255  CCR="); send_u32(spindle_gd32_duty_from_pwm(g_duty));
  uart1_send_string("/"); send_u32(SPINDLE_TIM_ARR);
  uart1_send_string("  polarity INVERT="); send_u32(BOARD_SPINDLE_PWM_INVERT);
  uart1_send_string("\r\n");
}

static void help(void)
{
  uart1_send_string("[help] 'o'ff '1'ow(25) '2'mid(128) '3'ull(255) "
                    "'+'/'-' step10 'r'eport 'x'reset 'h'elp\r\n");
}

static void poll_rx(void)
{
  while (uart1_available()) {
    int c = uart1_getc();
    if (c == 'o')      { set_duty(0); }
    else if (c == '1') { set_duty(25); }
    else if (c == '2') { set_duty(128); }
    else if (c == '3') { set_duty(255); }
    else if (c == '+') { set_duty((uint8_t)((g_duty + 10 > 255) ? 255 : g_duty + 10)); }
    else if (c == '-') { set_duty((uint8_t)((g_duty >= 10) ? g_duty - 10 : 0)); }
    else if (c == 'r') { report(); }
    else if (c == 'h') { help(); }
    else if (c == 'x') {
      /* Software reset (NVIC AIRCR SYSRESETREQ): reruns the FULL boot chain
         (vendor bootloader -> app) without touching USB power, so `mon` captures
         the boot live. Same bench aid as iotest (this board has no reset button). */
      uart1_send_string("[cmd] software reset — boot chain rerunning\r\n");
      delay_ms(5);
      AIRCR = AIRCR_VECTKEY | AIRCR_SYSRESETREQ;
      for (;;) { /* not reached — the reset takes effect within cycles */ }
    }
  }
}

int main(void)
{
  uart1_init(115200);
  board_init_io();          /* safe pin states (spindle pin reconfigured next) */
  spindle_gd32_hw_init();   /* TIM1 CH1 PWM, 1 kHz carrier, duty 0 (OFF), running */
  g_duty = 0;

  uart1_send_string("\r\n=== open-genmitsu SPINDLE/LASER PWM test (M2(c)) ===\r\n");
  uart1_send_string("GD32F103 @ 72 MHz | TIM1 CH1 PWM | 1 kHz carrier | real driver init path\r\n");
  uart1_send_string("SAFETY: spindle/laser MAY be connected. Boots OFF. Raise duty gradually,\r\n");
  uart1_send_string("keep E-stop handy. No motion (step/dir untouched). 'h'=help\r\n");
  report();

  uint32_t hb = 0;
  for (;;) {
    for (uint32_t slice = 0; slice < 20; slice++) {   /* 20 x 50 ms = 1 s */
      delay_ms(50);
      poll_rx();
    }
    if ((++hb % 2UL) == 0UL) {   /* ~2 s heartbeat: confirms liveness, low spam */
      uart1_send_string("alive duty="); send_u32(g_duty);
      uart1_send_string("/255\r\n");
    }
  }
  return 0; /* not reached */
}