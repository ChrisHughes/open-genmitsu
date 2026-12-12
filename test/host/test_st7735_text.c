/*
  test_st7735_text.c — host unit test for the PURE ST7735S text renderer.

  st7735_text.c has no register/GPIO/board deps: every lit pixel leaves through
  the injected fill_rect callback. This test supplies a recording mock, then
  asserts:
    - glyph pixel extraction for known characters ('A', '1', space).
    - draw_text emits one background cell + the exact lit-pixel stream, with the
      correct per-character advance (6 px) and top-left origin.
    - clipping at the panel's right/bottom edges (no pixel past width/height).
    - st7735_text_width counts characters.

  Part of open-genmitsu. GPLv3.
*/
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#include <stdio.h>
#include "st7735_text.h"

/* ---- recording mock fill_rect ---- */
#define MAX_RECTS 512
typedef struct {
  uint16_t x0, y0, x1, y1, color;
} rect_t;
static rect_t g_rects[MAX_RECTS];
static int    g_n_rects;

static void m_fill(void *user, uint16_t x0, uint16_t y0,
                   uint16_t x1, uint16_t y1, uint16_t color)
{
  (void)user;
  if (g_n_rects < MAX_RECTS) {
    g_rects[g_n_rects].x0 = x0; g_rects[g_n_rects].y0 = y0;
    g_rects[g_n_rects].x1 = x1; g_rects[g_n_rects].y1 = y1;
    g_rects[g_n_rects].color = color;
  }
  g_n_rects++;
}

static int g_checks, g_fails;
#define CHECK(cond, ...) do { g_checks++; if (!(cond)) { \
    g_fails++; printf("  FAIL %s:%d: ", __FILE__, __LINE__); \
    printf(__VA_ARGS__); printf("\n"); } } while (0)

static st7735_t make_panel(uint16_t w, uint16_t h)
{
  st7735_t d;
  memset(&d, 0, sizeof(d));
  d.width = w; d.height = h;
  return d;
}

static void reset_mock(void) { g_n_rects = 0; memset(g_rects, 0, sizeof(g_rects)); }

int main(void)
{
  printf("test_st7735_text\n");

  /* ---- glyph pixel extraction ---- */
  /* 'A' = {0x7E,0x11,0x11,0x11,0x7E}: col 0 = 0x7E -> rows 1,2,3,4,5,6 set, row 0 clear. */
  CHECK(st7735_text_glyph_pixel('A', 0, 0) == false, "A col0 row0 should be clear");
  CHECK(st7735_text_glyph_pixel('A', 0, 1) == true,  "A col0 row1 should be set");
  CHECK(st7735_text_glyph_pixel('A', 4, 6) == true,  "A col4 row6 should be set");
  CHECK(st7735_text_glyph_pixel(' ', 0, 0) == false, "space has no pixels");
  /* '1' = {0x00,0x42,0x7F,0x40,0x00}: col 2 = 0x7F -> all 7 rows set. */
  CHECK(st7735_text_glyph_pixel('1', 2, 0) == true,  "1 col2 row0 set");
  CHECK(st7735_text_glyph_pixel('1', 2, 6) == true,  "1 col2 row6 set");
  CHECK(st7735_text_glyph_pixel('1', 0, 0) == false, "1 col0 row0 clear");
  /* Out-of-range char / col / row -> false, no crash. */
  CHECK(st7735_text_glyph_pixel('\n', 0, 0) == false, "newline out of range");
  CHECK(st7735_text_glyph_pixel(0x7F, 0, 0) == false, "DEL out of range");
  CHECK(st7735_text_glyph_pixel('A', 5, 0) == false, "col 5 out of range");
  CHECK(st7735_text_glyph_pixel('A', 0, 7) == false, "row 7 out of range");

  /* ---- width ---- */
  CHECK(st7735_text_width("hello") == 5, "width of 5 chars");
  CHECK(st7735_text_width("") == 0, "empty width");
  CHECK(st7735_text_width(NULL) == 0, "NULL width");

  /* ---- draw_text: single char, background + pixels ---- */
  st7735_t d = make_panel(128, 160);
  reset_mock();
  st7735_draw_text(&d, m_fill, NULL, 10, 20, "A", 0xFFFF, 0x0000);
  /* One background cell (5x7) + lit pixels for 'A'. 'A' lit-pixel count:
     col0=0x7E(6), col1=0x11(2), col2=0x11(2), col3=0x11(2), col4=0x7E(6) = 18. */
  CHECK(g_n_rects == 1 + 18, "A: 1 bg + 18 px, got %d", g_n_rects);
  CHECK(g_rects[0].x0 == 10 && g_rects[0].y0 == 20, "bg cell origin");
  CHECK(g_rects[0].x1 == 14 && g_rects[0].y1 == 26, "bg cell extent (5x7)");
  CHECK(g_rects[0].color == 0x0000, "bg color");
  /* First lit pixel of 'A' col0: lowest set row is row1 -> (10, 21). */
  CHECK(g_rects[1].x0 == 10 && g_rects[1].y0 == 21, "first A pixel at (10,21)");
  CHECK(g_rects[1].color == 0xFFFF, "pixel fg color");

  /* ---- advance: two chars, second cell starts +6 px ---- */
  reset_mock();
  st7735_draw_text(&d, m_fill, NULL, 0, 0, "AB", 0xFFFF, 0x0000);
  /* Find the second background cell: x0 == 6. */
  bool found_second_bg = false;
  for (int i = 0; i < g_n_rects; i++) {
    if (g_rects[i].x0 == 6 && g_rects[i].x1 == 10 && g_rects[i].y0 == 0) {
      found_second_bg = true;
    }
  }
  CHECK(found_second_bg, "second glyph background at x=6 (advance 6)");

  /* ---- clipping: char at right edge drops pixels past width ---- */
  reset_mock();
  /* Place 'A' so its cell starts at x=125 (panel width 128): cols 0,1,2 fit
     (125,126,127), cols 3,4 are past the edge and must be dropped. */
  st7735_draw_text(&d, m_fill, NULL, 125, 0, "A", 0xFFFF, 0x0000);
  for (int i = 0; i < g_n_rects; i++) {
    CHECK(g_rects[i].x1 < 128, "clipped: no pixel past width (x1=%u)", g_rects[i].x1);
  }

  /* ---- clipping: char entirely off-screen draws nothing ---- */
  reset_mock();
  st7735_draw_text(&d, m_fill, NULL, 200, 0, "A", 0xFFFF, 0x0000);
  CHECK(g_n_rects == 0, "off-screen char draws nothing, got %d", g_n_rects);

  /* ---- bg == fg: no background cell ---- */
  reset_mock();
  st7735_draw_text(&d, m_fill, NULL, 0, 0, " ", 0xFFFF, 0xFFFF);
  CHECK(g_n_rects == 0, "space with bg==fg draws nothing, got %d", g_n_rects);

  printf("test_st7735_text: %d checks, %d failures\n", g_checks, g_fails);
  return g_fails ? 1 : 0;
}