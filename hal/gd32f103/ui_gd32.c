/*
  ui_gd32.c — GD32F103 binding for the offline-panel UI. See ui_gd32.h.

  Target-only glue: no host unit test (same tier as lcd_gd32 / adc_gd32); the
  pure, host-tested halves it composes are features/ui (state machine), features/
  keypad (decode) and drivers/st7735 + st7735_text (render). This file is proven
  on the bench by the `make uitest` image (renders the live UI, logs every key +
  action on serial — no motion, no grbl).

  Part of open-genmitsu. GPLv3.
*/
#include "ui_gd32.h"

#include "gd32f103.h"
#include "spi_gd32.h"
#include "lcd_gd32.h"
#include "st7735.h"
#include "st7735_text.h"
#include "adc_gd32.h"
#include "keypad.h"
#include "board_panel.h"
#include "ui_panel3018.h"

/* The panel + the board key ladder (single TU includes board_panel.h, so its
   static tap tables are not duplicated). */
static st7735_t             s_lcd;
static const keypad_ladder_t s_ladder = BOARD_KEY_LADDER;

/* Optional key observer (bench logging). */
static ui_gd32_key_fn s_key_fn   = NULL;
static void          *s_key_user = NULL;

void ui_gd32_set_key_logger(ui_gd32_key_fn fn, void *user)
{
  s_key_fn   = fn;
  s_key_user = user;
}

/* ---- render seam adapters (ui_render_t -> ST7735 + 5x7 font) ---- */

/* fill_rect primitive: straight to the driver. `user` unused (s_lcd is static). */
static void ui_gd32_fill(void *user, uint16_t x0, uint16_t y0,
                         uint16_t x1, uint16_t y1, uint16_t color)
{
  (void)user;
  st7735_fill_rect(&s_lcd, x0, y0, x1, y1, color);
}

/* text primitive: the 5x7 font. White glyphs, NO background cell (bg == fg):
   the screens paint their own backgrounds (black/grey/blue) before drawing text,
   so a per-glyph background box would overwrite them. Per-screen background
   matching / a readable-on-grey palette is a later refinement (spec 19 §9). */
static void ui_gd32_text(void *user, int16_t x, int16_t y, const char *s)
{
  (void)user;
  st7735_draw_text(&s_lcd, ui_gd32_fill, NULL, x, y, s,
                   UI_COLOR_WHITE, UI_COLOR_WHITE);
}

void ui_gd32_init(ui_t *ui, ui_gd32_action_fn action, void *action_user)
{
  /* Shared SPI2 bus (SCK=PB13, MOSI=PB15 — same pins the SD uses) at the LCD
     write clock, then the ST7735S (CS=PB12, DC=PB9). Matches paneltest. */
  spi2_init(SPI_PSC_8);
  lcd_gd32_init(&s_lcd);
  st7735_fill(&s_lcd, UI_COLOR_BLACK);

  /* Analog keypad on PB0 (ADC0 ch8). */
  adc_gd32_key_init();

  /* Wire the seams + the panel3018 board ops, then paint the first screen. */
  ui_render_t render;
  render.fill_rect = ui_gd32_fill;
  render.text      = ui_gd32_text;
  render.user      = NULL;

  ui_init(ui, &render, action, action_user);
  ui_panel3018_bind(ui);
  ui_draw(ui);
}

void ui_gd32_poll_keys(ui_t *ui)
{
  /* Edge-detect one press per key-down: decode the ladder, emit on the rising
     edge (KEY_NONE -> key), hold suppressed, release re-arms. The ladder's
     ±150-count tolerance (taps ~400 apart) makes this robust to ADC noise. */
  static bool key_down = false;

  key_id_t k = keypad_decode(&s_ladder, adc_gd32_key_read());
  if (k != KEY_NONE) {
    if (!key_down) {
      if (s_key_fn != NULL) {
        s_key_fn(s_key_user, k);
      }
      ui_event_t ev;
      ev.type = UI_EVT_KEY;
      ev.key  = k;
      ui_push_event(ui, &ev);
      key_down = true;
    }
  } else {
    key_down = false;
  }
}