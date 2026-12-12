/*
  lcd_gd32.h — GD32F103 glue for the ST7735S panel LCD (offline controller).

  Fills the pure st7735_t transport with the HAL callbacks over the shared SPI2
  bus + the LCD CS/DC GPIO, then runs the panel init. Board pins come from
  board_config.h (spec 18 §1.1): LCD CS = PB12, DC = PB9; SCK/MOSI are the SD's
  SPI2 AF pins (PB13/PB15) already set up by spi2_init(). The LCD is write-only
  (no MISO used).

  Part of open-genmitsu. GPLv3.
*/
#ifndef LCD_GD32_H
#define LCD_GD32_H

#include "st7735.h"

/* Configure the LCD CS (PB12) + DC (PB9) GPIO, wire `lcd` to the SPI2 transport,
   set the panel geometry/orientation defaults, and run st7735_init(). The caller
   must have already run spi2_init() (the LCD shares SCK/MOSI with the SD). After
   this, draw with the st7735_* functions on `lcd`. */
void lcd_gd32_init(st7735_t *lcd);

#endif /* LCD_GD32_H */