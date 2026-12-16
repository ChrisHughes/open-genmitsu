/*
  lcd_gd32.c — ST7735S-over-SPI2 HAL glue. See lcd_gd32.h. Part of open-genmitsu.
  GPLv3.

  The ST7735S transaction shape is one CS assertion carrying a command byte
  (DC low) then data bytes (DC high). begin()/end() frame the CS (PB12, active
  low); cmd()/data() drive DC (PB9) and clock bytes over SPI2 (spi_gd32). The SD
  shares this bus but stays deselected (its CS = PB1 is held high by spi2_init),
  so there is no bus contention while talking to the LCD.

  Register/pin sources: GD32F10x UM (SPI2 = UM §18.5, already UM-verified in
  spi_gd32.c); pins from board_config.h (spec 18 §1.1 owner trace).
*/
#include "gd32f103.h"
#include "gpio_gd32f103.h"
#include "board_config.h"
#include "spi_gd32.h"
#include "lcd_gd32.h"

/* SysTick millisecond delay (weak, system_gd32f103.c) — same extern pattern the
   bench test mains use. uint16_t matches grbl's nuts_bolts.h declaration (a
   uint32_t here is an LTO -Wlto-type-mismatch against the strong grbl def). */
void delay_ms(uint16_t ms);

#define LCD_PORT    ((gpio_port_t)BOARD_LCD_PORT)
#define LCD_CS_PIN  BOARD_LCD_CS_PIN
#define LCD_DC_PIN  BOARD_LCD_DC_PIN

/* DC line: low = command, high = data (ST7735 D/C#). */
static void lcd_dc_cmd(void)  { gpio_clear(LCD_PORT, LCD_DC_PIN); }
static void lcd_dc_data(void) { gpio_set(LCD_PORT, LCD_DC_PIN); }

/* st7735_t transport callbacks. `user` is unused (the pins are fixed for this
   board); kept for interface symmetry + future multi-panel boards. */
static void lcd_begin(void *user) { (void)user; gpio_clear(LCD_PORT, LCD_CS_PIN); }
static void lcd_end(void *user)   { (void)user; gpio_set(LCD_PORT, LCD_CS_PIN); }
static void lcd_cmd(void *user, uint8_t c)
{
  (void)user;
  lcd_dc_cmd();
  spi2_xfer(c);
}
static void lcd_data(void *user, const uint8_t *buf, uint16_t len)
{
  (void)user;
  lcd_dc_data();
  spi2_write(buf, len);
}
static void lcd_delay(void *user, uint32_t ms) { (void)user; delay_ms(ms); }

void lcd_gd32_init(st7735_t *lcd)
{
  gpio_clock_enable(LCD_PORT);

  /* CS idle HIGH (deselected) + DC set, both BEFORE the mode switch so neither
     glitches. Push-pull outputs. */
  gpio_write(LCD_PORT, LCD_CS_PIN, true);
  gpio_configure(LCD_PORT, LCD_CS_PIN, GPIO_MODE_OUTPUT_PP);
  gpio_write(LCD_PORT, LCD_DC_PIN, true);
  gpio_configure(LCD_PORT, LCD_DC_PIN, GPIO_MODE_OUTPUT_PP);

  lcd->begin    = lcd_begin;
  lcd->cmd      = lcd_cmd;
  lcd->data     = lcd_data;
  lcd->end      = lcd_end;
  lcd->delay_ms = lcd_delay;
  lcd->user     = 0;

  /* Panel geometry + orientation defaults (spec 18: 128x160 ST7735S, RGB565).
     madctl / xoff / yoff are the bench-tuning knobs — if the first-light image
     is mirrored, rotated, or shifted, flip the MADCTL MY/MX/MV/RGB bits and/or
     the RAM offsets here (ST7735S datasheet §10.1.29 / §9.11). */
  lcd->width  = 128;
  lcd->height = 160;
  /* Orientation (owner bench 2026-12-12: the panel came up upside-down).
     MADCTL MY|MX = 0x80|0x40 rotates the scan 180 deg while keeping the
     128x160 portrait geometry (no MV row/col swap). The RGB/BGR bit stays 0
     because colors were already correct at madctl=0x00. Bench-tunable. */
  lcd->madctl = 0xC0;
  lcd->colmod = 0x05;   /* 16-bit/pixel RGB565 (COLMOD 3Ah = 05h) */
  /* RAM window offset (owner bench 2026-12-12, round 3: with xoff=1 a single
     white column remained at one edge). The ST7735S visible area sits at GRAM
     columns 2..129 / rows 1..160 — the standard colstart=2 geometry every
     ST7735S library uses — so xoff=1 wrote GRAM 1..128: one column short of
     the visible window, which then showed unpainted (white) RAM. xoff=2 covers
     exactly the visible slice; yoff=1 already matched. If a border ever shows
     again, nudge these numbers (each +1 shifts the window one GRAM column/row
     toward the high end; a white column on the other edge => went too far). */
  lcd->xoff   = 2;
  lcd->yoff   = 1;

  st7735_init(lcd);
}