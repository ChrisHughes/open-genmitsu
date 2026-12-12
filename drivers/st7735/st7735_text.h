/*
  st7735_text.h — ST7735S text rendering: a compact 5x7 bitmap font + draw_text.

  Hardware-agnostic (spec 10 §4b/§4c), same pattern as the pure st7735.c driver:
  no register/GPIO/board deps. Text leaves through the injected fill_rect
  callback (the caller wires it to st7735_fill_rect on a real panel, or a
  recording mock on the host), so the whole renderer is host-unit-testable
  (test/host/test_st7735_text.c).

  The panel UI's render seam (features/ui/ui_types.h ui_render_t.text) binds to
  this. A 5x7 cell + 1 px inter-character gap means the 128-px-wide panel fits
  18 characters per line; the 160-px-tall panel fits 20 rows.

  Font data is a public-domain-style 5x7 ASCII set (printable 0x20..0x7E): each
  glyph is 5 column bytes, each byte's low 7 bits are top-to-bottom rows (bit 0
  = topmost). Only the glyphs the panel UI needs are included; anything else
  renders as a filled box placeholder (never a crash).

  Part of open-genmitsu. GPLv3.
*/
#ifndef ST7735_TEXT_H
#define ST7735_TEXT_H

#include <stdint.h>
#include "st7735.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Glyph cell geometry (pixels). A drawn character occupies W x H, plus a 1 px
   gap to the next character. */
#define ST7735_TEXT_GLYPH_W   5
#define ST7735_TEXT_GLYPH_H   7
#define ST7735_TEXT_GAP       1
#define ST7735_TEXT_ADVANCE   (ST7735_TEXT_GLYPH_W + ST7735_TEXT_GAP)  /* 6 */

/* Draw `s` at (x, y) — the TOP-LEFT corner of the glyph cell — in `color`
   (RGB565), one character at a time via `fill_rect` (one call per lit pixel).
   `fg` is the glyph colour, `bg` the background behind each glyph (set to the
   screen colour so text overwrites cleanly); pass bg == fg for no background.
   Characters advance left-to-right; '\n' is not special (callers position rows).
   Strings are clipped to the panel: a glyph past `width`/`height` is dropped. */
void st7735_draw_text(const st7735_t *d,
                      void (*fill_rect)(void *user, uint16_t x0, uint16_t y0,
                                        uint16_t x1, uint16_t y1, uint16_t color),
                      void *user,
                      int16_t x, int16_t y, const char *s,
                      uint16_t fg, uint16_t bg);

/* Pixel test for one glyph (exposed for host tests): returns true if the pixel
   at column `col` (0..4), row `row` (0..6) of glyph `c` is set. Out-of-range
   glyphs / rows / columns return false. */
bool st7735_text_glyph_pixel(char c, uint8_t col, uint8_t row);

/* Number of characters `s` would advance (for layout / width checks). */
uint16_t st7735_text_width(const char *s);

#ifdef __cplusplus
}
#endif

#endif /* ST7735_TEXT_H */