/*
  st7735.h — Sitronix ST7735S 128x160 TFT controller: PURE protocol driver.

  Hardware-agnostic (spec 10 §4b/§4c): this file contains NO register/GPIO/board
  deps. The SPI bus + the LCD CS/DC GPIO are injected as callbacks, exactly like
  the sd_fat read-callback pattern, so the whole driver runs on the host against
  a recording mock (test/host/test_st7735.c). The GD32 glue that fills the
  callbacks lives in hal/gd32f103/lcd_gd32.c.

  Panel (spec 18 §1.1, owner trace 2026-12-10): hd17012c14 glass with a Sitronix
  ST7735S COG, 128(RGB)x160, shared SPI2 bus with the SD (SCK=PB13, MOSI/SDA=
  PB15), LCD CS=PB12, DC=PB9. Write-only (no MISO). The init command set
  (0xB1../0xC0../0x36/0x3A/0x29/0x2C) is the ST7735S map — verified valid for
  this panel by spec 18 §2.3.

  Transaction shape: an ST7735 SPI transaction is ONE chip-select assertion that
  carries a command byte (DC low) followed by parameter/pixel bytes (DC high).
  begin()/end() frame that assertion; cmd()/data() drive DC + clock the bytes.
  Fills stream under a single RAMWR (re-issuing RAMWR would reset the address
  counter), chunked through a small staging buffer to bound SRAM use.

  Bare-metal minimalist (owner): hand-rolled, no TFT_eSPI / Adafruit_GFX.

  Part of open-genmitsu. GPLv3.
*/
#ifndef ST7735_H
#define ST7735_H

#include <stdint.h>
#include <stdbool.h>

/* ST7735 command bytes (datasheet §10). */
#define ST7735_CMD_SWRESET 0x01u
#define ST7735_CMD_SLPOUT  0x11u   /* sleep out — leave the power-on SLEEP mode */
#define ST7735_CMD_CASET   0x2Au   /* column address set (X window) */
#define ST7735_CMD_RASET   0x2Bu   /* row address set    (Y window) */
#define ST7735_CMD_RAMWR   0x2Cu   /* memory write (pixel stream)   */
#define ST7735_CMD_MADCTL  0x36u   /* memory data access control     */
#define ST7735_CMD_COLMOD  0x3Au   /* interface pixel format         */
#define ST7735_CMD_DISPON  0x29u   /* display on                     */

/* Pixels staged per RAMWR data() chunk (bounds SRAM; 64 px = 128 B). */
#define ST7735_STAGE_PIXELS 64u

typedef struct st7735_s st7735_t;

/* Injected transport + panel geometry. The HAL (lcd_gd32.c) supplies the five
   callbacks; a host test supplies recording no-ops. `user` is passed back to
   every callback (the HAL uses it to reach its GPIO/SPI state). */
struct st7735_s {
  void (*begin)(void *user);                          /* CS assert (low)   */
  void (*cmd)(void *user, uint8_t c);                 /* DC low + 1 byte   */
  void (*data)(void *user, const uint8_t *buf, uint16_t len); /* DC high + bytes */
  void (*end)(void *user);                            /* CS deassert       */
  void (*delay_ms)(void *user, uint32_t ms);          /* reset/porch timing */
  void *user;

  uint16_t width;     /* visible columns (128) */
  uint16_t height;    /* visible rows    (160) */
  uint8_t  madctl;    /* MADCTL (0x36): orientation / RGB-BGR — bench-tunable */
  uint8_t  colmod;    /* COLMOD (0x3A): 0x05 = 16-bit RGB565                  */
  uint16_t xoff;      /* column offset into the controller's RAM (bench-tune) */
  uint16_t yoff;      /* row offset    into the controller's RAM (bench-tune) */
};

/* Run the power-on init sequence (reset + frame-rate/porch/inversion/power +
   MADCTL + COLMOD + display-on). Call after the SPI bus + CS/DC are up. */
void st7735_init(st7735_t *d);

/* Set the CASET/RASET window to the inclusive rect [x0..x1] x [y0..y1] (panel
   coords; xoff/yoff are added). Does NOT start a memory write. */
void st7735_set_window(st7735_t *d, uint16_t x0, uint16_t y0,
                       uint16_t x1, uint16_t y1);

/* Fill the inclusive rect with one RGB565 color (window + streamed RAMWR). */
void st7735_fill_rect(st7735_t *d, uint16_t x0, uint16_t y0,
                      uint16_t x1, uint16_t y1, uint16_t color);

/* Fill the whole visible panel. */
void st7735_fill(st7735_t *d, uint16_t color);

/* RGB888 -> RGB565 (the pixel format COLMOD=0x05 streams). */
static inline uint16_t st7735_rgb565(uint8_t r, uint8_t g, uint8_t b)
{
  return (uint16_t)(((uint16_t)(r & 0x1Fu) << 11) |
                    ((uint16_t)(g & 0x3Fu) << 5) |
                    (uint16_t)(b & 0x1Fu));
}

#endif /* ST7735_H */