/*
  paneltest_main.c — offline-panel LCD + keypad bench test firmware (GD32F103
  3018-ProVer-V2).

  Validates the LCD/key half of the offline-controller milestone (spec 18) on the
  real panel BEFORE any UI work:
    1. Bring up the shared SPI2 bus (SCK=PB13, MOSI=PB15 — same pins the SD uses)
       and the ST7735S (CS=PB12, DC=PB9): init + a color-bar test pattern, so
       "the panel lights and draws" is visible at a glance.
    2. Bring up ADC0 channel 8 (PB0 = ADC01_IN8) — the panel's analog key divider
       — and report the raw 12-bit value on change, so each physical key's ladder
       level can be mapped from the serial log.
    3. 'r' redraws; 1 s heartbeat.

  NO motion, NO SD access, NO board-IO init: the stepper/e-stop are untouched and
  the stepper-enable rail (PA15) is never asserted, so nothing can move. Drop
  build/paneltest/firmware.bin on the SD as firmware.bin (stock bootloader chain).

  Bench-tuning knobs if the first light is imperfect (all in lcd_gd32.c / here):
    - image mirrored / rotated / upside-down  -> lcd->madctl bits (MY/MX/MV/RGB).
    - image shifted / clipped at an edge      -> lcd->xoff / lcd->yoff.
    - no color / wrong hues                   -> st7735.c init (gamma/power table).

  Part of open-genmitsu. GPLv3.
*/
#include <stdint.h>
#include <stdbool.h>

#include "gd32f103.h"
#include "spi_gd32.h"
#include "lcd_gd32.h"
#include "st7735.h"
#include "adc_gd32.h"
#include "keypad.h"
#include "board_panel.h"

void uart1_init(uint32_t baud);
void uart1_send_string(const char *s);
int  uart1_available(void);
int  uart1_getc(void);
void delay_ms(uint32_t ms);

static void send_u32(uint32_t v)
{
  char buf[11];
  int i = 10;
  buf[10] = '\0';
  do { buf[--i] = (char)('0' + (v % 10)); v /= 10; } while (v);
  uart1_send_string(&buf[i]);
}

static st7735_t lcd;

/* Panel key ladder (board-measured, board_panel.h) + a name table for the log. */
static const keypad_ladder_t k_lad = BOARD_KEY_LADDER;

static const char *key_name(key_id_t k)
{
  switch (k) {
    case KEY_BACK:    return "BACK";
    case KEY_SELECT:  return "SELECT";
    case KEY_STEP:    return "STEP";
    case KEY_Z_MINUS: return "Z-";
    case KEY_Z_PLUS:  return "Z+";
    case KEY_X_PLUS:  return "X+";
    case KEY_X_MINUS: return "X-";
    case KEY_Y_MINUS: return "Y-";
    case KEY_Y_PLUS:  return "Y+";
    case KEY_NONE:    break;
  }
  return "--";
}

/* Classic 8-bar color test pattern (RGB565, hardcoded — a static-inline call is
   not a constant expression). Vertical bars across the 128-px width, full height. */
static const uint16_t k_bars[8] = {
  0xFFFF,  /* white   */
  0xFFE0,  /* yellow  */
  0x07FF,  /* cyan    */
  0x07E0,  /* green   */
  0xF81F,  /* magenta */
  0xF800,  /* red     */
  0x001F,  /* blue    */
  0x0000,  /* black   */
};

static void draw_test_pattern(void)
{
  uint16_t bw = (uint16_t)(lcd.width / 8u);   /* 16 px per bar on a 128-px panel */
  for (unsigned i = 0; i < 8; i++) {
    uint16_t x0 = (uint16_t)(i * bw);
    uint16_t x1 = (i == 7) ? (uint16_t)(lcd.width - 1) : (uint16_t)(x0 + bw - 1);
    st7735_fill_rect(&lcd, x0, 0, x1, (uint16_t)(lcd.height - 1), k_bars[i]);
  }
}

int main(void)
{
  uart1_init(115200);

  uart1_send_string("\r\n=== open-genmitsu panel test (LCD + keys) ===\r\n");
  uart1_send_string("GD32F103 @ 72 MHz | ST7735S CS=PB12 DC=PB9 SCK/MOSI=PB13/15 | keys=ADC0 ch8 PB0\r\n");

  uart1_send_string("[spi] shared SPI2 bus (data phase)...\r\n");
  spi2_init(SPI_PSC_8);                 /* 4.5 MHz — LCD write clock */

  uart1_send_string("[lcd] init ST7735S + draw test pattern...\r\n");
  lcd_gd32_init(&lcd);
  draw_test_pattern();
  uart1_send_string("[lcd] done\r\n");

  uart1_send_string("[adc] init keypad ADC0 ch8 (PB0)...\r\n");
  adc_gd32_key_init();
  uint32_t baseline = adc_gd32_key_read();
  uart1_send_string("[key] idle baseline ADC=");
  send_u32(baseline);
  uart1_send_string("\r\n[key] press keys (ADC on change) | 'r' redraw | heartbeat 1 s (shows key=ADC)\r\n");

  uint32_t last = baseline;
  uint32_t beat = 0;
  uint32_t tick = 0;
  for (;;) {
    while (uart1_available()) {
      int c = uart1_getc();
      if (c == 'r') {
        draw_test_pattern();
        uart1_send_string("[lcd] redraw\r\n");
      }
    }

    /* Poll the key divider; report when it moves more than the debounce threshold
       (raw counts) so one press = one line, not a stream. */
    uint32_t v = adc_gd32_key_read();
    uint32_t diff = (v > last) ? (v - last) : (last - v);
    if (diff > 8u) {
      uart1_send_string("[key] ADC=");
      send_u32(v);
      uart1_send_string(" ");
      uart1_send_string(key_name(keypad_decode(&k_lad, v)));
      uart1_send_string("\r\n");
      last = v;
    }

    delay_ms(20);
    if (++tick >= 50u) {           /* ~1 s */
      tick = 0;
      /* The heartbeat doubles as an ADC diagnostic: it prints the current
         key-divider reading, so a frozen/constant value (ADC not converting, or
         the keys not actually wired to PB0) is visible even when no press ever
         crosses the change threshold above. */
      uart1_send_string("alive ");
      send_u32(beat++);
      uart1_send_string(" key=");
      send_u32(v);
      uart1_send_string(" ");
      uart1_send_string(key_name(keypad_decode(&k_lad, v)));
      uart1_send_string("\r\n");
    }
  }
  return 0; /* not reached */
}