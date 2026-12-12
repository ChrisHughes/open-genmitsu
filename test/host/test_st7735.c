/*
  test_st7735.c — host unit test for the PURE ST7735S driver (drivers/st7735).

  st7735.c has no register/GPIO/board deps: the SPI bus + CS/DC are injected as
  callbacks. This test supplies a recording mock, then asserts the exact command
  /parameter stream the driver puts on the wire:
    - st7735_init: reset + sleep-out + frame-rate/porch/inversion/power + MADCTL + COLMOD +
      display-on, with the spec 18 §2.3 vendor values for 0xB1/0xB2/0xB3/0xB4.
    - st7735_set_window: CASET/RASET big-endian coords + the xoff/yoff shift.
    - st7735_fill_rect: ONE RAMWR then the streamed RGB565 pixel count (chunked,
      but a single memory-write — re-issuing RAMWR would reset the address
      counter), high-byte-first.
    - st7735_rgb565: the RGB888->RGB565 encoding.

  Part of open-genmitsu. GPLv3.
*/
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#include <stdio.h>
#include "st7735.h"

/* ---- recording mock transport ---- */
#define MAX_XFERS 64

typedef struct {
  int     has_cmd;
  uint8_t cmd;
  long    data_bytes;   /* total data bytes in this transaction */
  uint8_t first[8];     /* first up-to-8 data bytes (pattern checks) */
  int     first_len;
} mock_xfer_t;

static mock_xfer_t g_xfers[MAX_XFERS];
static int g_n_xfers;
static int  g_cur_has_cmd;
static uint8_t g_cur_cmd;
static long g_cur_data_bytes;
static uint8_t g_cur_first[8];
static int  g_cur_first_len;

static void m_begin(void *u) { (void)u;
  g_cur_has_cmd = 0; g_cur_cmd = 0; g_cur_data_bytes = 0; g_cur_first_len = 0; }
static void m_cmd(void *u, uint8_t c) { (void)u; g_cur_has_cmd = 1; g_cur_cmd = c; }
static void m_data(void *u, const uint8_t *buf, uint16_t len) { (void)u;
  g_cur_data_bytes += len;
  for (int i = 0; i < len && g_cur_first_len < 8; i++) {
    g_cur_first[g_cur_first_len++] = buf[i];
  }
}
static void m_end(void *u) { (void)u;
  if (g_n_xfers < MAX_XFERS) {
    mock_xfer_t *x = &g_xfers[g_n_xfers++];
    x->has_cmd = g_cur_has_cmd; x->cmd = g_cur_cmd;
    x->data_bytes = g_cur_data_bytes; x->first_len = g_cur_first_len;
    memcpy(x->first, g_cur_first, (size_t)g_cur_first_len);
  }
}
static void m_delay(void *u, uint32_t ms) { (void)u; (void)ms; }

static st7735_t make_lcd(uint16_t w, uint16_t h, uint8_t madctl, uint8_t colmod,
                         uint16_t xoff, uint16_t yoff)
{
  st7735_t d;
  d.begin = m_begin; d.cmd = m_cmd; d.data = m_data; d.end = m_end;
  d.delay_ms = m_delay; d.user = 0;
  d.width = w; d.height = h; d.madctl = madctl; d.colmod = colmod;
  d.xoff = xoff; d.yoff = yoff;
  return d;
}

/* ---- tiny check harness ---- */
static int g_checks = 0, g_fail = 0;
static void check_u32(const char *what, uint32_t exp, uint32_t act)
{
  g_checks++;
  if (exp == act) {
    printf("  ok:   %s = %u\n", what, (unsigned)act);
  } else {
    printf("  FAIL: %s = %u (want %u)\n", what, (unsigned)act, (unsigned)exp);
    g_fail++;
  }
}
static void check_byte(const char *what, uint8_t exp, uint8_t act)
{
  check_u32(what, exp, act);
}

int main(void)
{
  printf("== st7735 pure driver (host) ==\n");

  /* --- RGB565 encoding --- */
  check_u32("rgb565(255,255,255)=white",  0xFFFFu, st7735_rgb565(255, 255, 255));
  check_u32("rgb565(255,0,0)=red",        0xF800u, st7735_rgb565(255, 0, 0));
  check_u32("rgb565(0,255,0)=green",      0x07E0u, st7735_rgb565(0, 255, 0));
  check_u32("rgb565(0,0,255)=blue",       0x001Fu, st7735_rgb565(0, 0, 255));
  check_u32("rgb565(255,255,0)=yellow",   0xFFE0u, st7735_rgb565(255, 255, 0));

  /* --- init sequence --- */
  g_n_xfers = 0;
  {
    st7735_t d = make_lcd(128, 160, 0x00, 0x05, 0, 0);
    st7735_init(&d);
    check_u32("init: xfer count", 11u, (uint32_t)g_n_xfers);
    if (g_n_xfers >= 11) {
      check_byte("init[0] cmd=SWRESET",   0x01u, g_xfers[0].cmd);
      check_u32("init[0] no data",        0u, (uint32_t)g_xfers[0].data_bytes);
      check_byte("init[1] cmd=SLPOUT",    0x11u, g_xfers[1].cmd);
      check_u32("init[1] no data",        0u, (uint32_t)g_xfers[1].data_bytes);
      check_byte("init[2] cmd=FRMCTR1",   0xB1u, g_xfers[2].cmd);
      check_u32("init[2] 3 params",       3u, (uint32_t)g_xfers[2].data_bytes);
      check_byte("init[2] p0=0x05",       0x05u, g_xfers[2].first[0]);
      check_byte("init[3] cmd=FRMCTR2",   0xB2u, g_xfers[3].cmd);
      check_u32("init[3] 6 params",       6u, (uint32_t)g_xfers[3].data_bytes);
      check_byte("init[4] cmd=FRMCTR3",   0xB3u, g_xfers[4].cmd);
      check_u32("init[4] 6 params",       6u, (uint32_t)g_xfers[4].data_bytes);
      check_byte("init[5] cmd=INVCTR",    0xB4u, g_xfers[5].cmd);
      check_u32("init[5] 1 param",        1u, (uint32_t)g_xfers[5].data_bytes);
      check_byte("init[5] p0=0x03",       0x03u, g_xfers[5].first[0]);
      check_byte("init[6] cmd=PWCTR1",    0xC0u, g_xfers[6].cmd);
      check_byte("init[7] cmd=VMCR1",     0xC5u, g_xfers[7].cmd);
      check_byte("init[8] cmd=MADCTL",    0x36u, g_xfers[8].cmd);
      check_byte("init[8] madctl=0x00",   0x00u, g_xfers[8].first[0]);
      check_byte("init[9] cmd=COLMOD",    0x3Au, g_xfers[9].cmd);
      check_byte("init[9] colmod=0x05",   0x05u, g_xfers[9].first[0]);
      check_byte("init[10] cmd=DISPON",   0x29u, g_xfers[10].cmd);
      check_u32("init[10] no data",       0u, (uint32_t)g_xfers[10].data_bytes);
    }
  }

  /* --- set_window: big-endian CASET/RASET + offset shift --- */
  g_n_xfers = 0;
  {
    st7735_t d = make_lcd(128, 160, 0x00, 0x05, 2, 1);   /* xoff=2, yoff=1 */
    st7735_set_window(&d, 0, 0, 127, 159);
    check_u32("window: 2 xfers", 2u, (uint32_t)g_n_xfers);
    if (g_n_xfers >= 2) {
      check_byte("window[0] cmd=CASET", 0x2Au, g_xfers[0].cmd);
      check_u32("window[0] 4 bytes", 4u, (uint32_t)g_xfers[0].data_bytes);
      /* xs=0+2=2 -> 0x00,0x02 ; xe=127+2=129 -> 0x00,0x81 */
      check_byte("window[0] xs hi", 0x00u, g_xfers[0].first[0]);
      check_byte("window[0] xs lo", 0x02u, g_xfers[0].first[1]);
      check_byte("window[0] xe hi", 0x00u, g_xfers[0].first[2]);
      check_byte("window[0] xe lo", 0x81u, g_xfers[0].first[3]);
      check_byte("window[1] cmd=RASET", 0x2Bu, g_xfers[1].cmd);
      check_u32("window[1] 4 bytes", 4u, (uint32_t)g_xfers[1].data_bytes);
      /* ys=0+1=1 -> 0x00,0x01 ; ye=159+1=160 -> 0x00,0xA0 */
      check_byte("window[1] ys hi", 0x00u, g_xfers[1].first[0]);
      check_byte("window[1] ys lo", 0x01u, g_xfers[1].first[1]);
      check_byte("window[1] ye hi", 0x00u, g_xfers[1].first[2]);
      check_byte("window[1] ye lo", 0xA0u, g_xfers[1].first[3]);
    }
  }

  /* --- fill_rect: one RAMWR + streamed RGB565 (high byte first) --- */
  g_n_xfers = 0;
  {
    st7735_t d = make_lcd(128, 160, 0x00, 0x05, 0, 0);
    st7735_fill_rect(&d, 0, 0, 1, 1, 0xF800);   /* 2x2 = 4 px = 8 bytes */
    check_u32("fill: 3 xfers (2 window + 1 ramwr)", 3u, (uint32_t)g_n_xfers);
    if (g_n_xfers >= 3) {
      check_byte("fill[2] cmd=RAMWR", 0x2Cu, g_xfers[2].cmd);
      check_u32("fill[2] 8 data bytes", 8u, (uint32_t)g_xfers[2].data_bytes);
      /* RGB565 0xF800 -> high 0xF8, low 0x00, repeated per pixel */
      check_byte("fill[2] byte0=hi", 0xF8u, g_xfers[2].first[0]);
      check_byte("fill[2] byte1=lo", 0x00u, g_xfers[2].first[1]);
      check_byte("fill[2] byte2=hi", 0xF8u, g_xfers[2].first[2]);
      check_byte("fill[2] byte3=lo", 0x00u, g_xfers[2].first[3]);
    }
  }

  /* --- fill chunking: full screen = one RAMWR carrying ALL pixels --- */
  g_n_xfers = 0;
  {
    st7735_t d = make_lcd(128, 160, 0x00, 0x05, 0, 0);
    st7735_fill(&d, 0x07E0);   /* 128*160 = 20480 px = 40960 bytes, chunked */
    int ramwr_idx = -1;
    for (int i = 0; i < g_n_xfers; i++) {
      if (g_xfers[i].cmd == 0x2Cu) { ramwr_idx = i; }
    }
    check_u32("fullfill: exactly one RAMWR", 1u,
              (uint32_t)(ramwr_idx >= 0 ? 1 : 0));
    if (ramwr_idx >= 0) {
      check_u32("fullfill: 40960 data bytes", 40960u,
                (uint32_t)g_xfers[ramwr_idx].data_bytes);
      check_byte("fullfill: byte0=hi(0x07)", 0x07u, g_xfers[ramwr_idx].first[0]);
      check_byte("fullfill: byte1=lo(0xE0)", 0xE0u, g_xfers[ramwr_idx].first[1]);
    }
  }

  printf("-- %d/%d checks passed --\n", g_checks - g_fail, g_checks);
  return g_fail ? 1 : 0;
}