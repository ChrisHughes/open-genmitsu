/*
  st7735.c — ST7735S pure protocol driver. See st7735.h. Part of open-genmitsu.
  GPLv3.

  No register/GPIO/board access: every wire byte leaves through the injected
  begin/cmd/data/end callbacks, so this TU is host-unit-testable (a recording
  mock asserts the exact command/parameter stream). Register values for the
  panel-specific knobs (MADCTL/COLMOD/offsets) come from the st7735_t config the
  caller fills in.

  Init sequence: the frame-rate / porch / inversion values (0xB1/0xB2/0xB3/0xB4)
  are the vendor-verified ones decoded in spec 18 §2.3; the power-control values
  (0xC0/0xC5) are standard ST7735S. Spec 18 §2.3 notes byte-parity with the
  vendor driver is NOT required for a functional rebuild, and this table is the
  one place to tune on the bench if the panel needs it (the orientation/offset
  knobs live in the caller's st7735_t, not here).
*/
#include "st7735.h"

/* One init transaction: a command + up to 8 parameter bytes + an optional
   post-delay. `ndata == 0` = a bare command (e.g. SWRESET / DISPON). */
typedef struct {
  uint8_t cmd;
  uint8_t ndata;
  uint8_t data[8];
  uint16_t delay_after_ms;
} st7735_init_op_t;

/* Fire one begin/cmd[/data]/end transaction. */
static void st7735_xfer(st7735_t *d, uint8_t cmd, const uint8_t *data, uint16_t len)
{
  d->begin(d->user);
  d->cmd(d->user, cmd);
  if (len && data) {
    d->data(d->user, data, len);
  }
  d->end(d->user);
}

void st7735_init(st7735_t *d)
{
  /* Software reset + settle (ST7735S needs >=10 ms after SWRESET; 150 ms is the
     conventional margin). */
  st7735_xfer(d, ST7735_CMD_SWRESET, 0, 0);
  d->delay_ms(d->user, 150);

  /* Wake from sleep. The ST7735S comes out of power-on / SWRESET in SLEEP mode
     and will NOT display — even after DISPON — until SLPOUT (0x11) plus the
     sleep-out delay (datasheet: >=120 ms) have been issued. Omitting this is a
     classic "dark panel" bug. */
  st7735_xfer(d, ST7735_CMD_SLPOUT, 0, 0);
  d->delay_ms(d->user, 120);

  static const st7735_init_op_t seq[] = {
    /* FRMCTR1 (normal mode / full colors) — spec 18 §2.3 vendor value. */
    { 0xB1, 3, { 0x05, 0x3C, 0x3C }, 0 },
    /* FRMCTR2 (idle mode / 8-colors). */
    { 0xB2, 6, { 0x05, 0x3C, 0x3C, 0x05, 0x3C, 0x3C }, 0 },
    /* FRMCTR3 (partial mode / full colors). */
    { 0xB3, 6, { 0x05, 0x3C, 0x3C, 0x05, 0x3C, 0x3C }, 0 },
    /* INVCTR (display inversion control) — spec 18 §2.3 vendor value. */
    { 0xB4, 1, { 0x03 }, 0 },
    /* PWCTR1 (power control 1: AVDD). */
    { 0xC0, 1, { 0x23 }, 0 },
    /* VMCR1 (VCOM 1). */
    { 0xC5, 2, { 0x3E, 0x28 }, 0 },
  };

  for (unsigned i = 0; i < sizeof(seq) / sizeof(seq[0]); i++) {
    st7735_xfer(d, seq[i].cmd, seq[i].ndata ? seq[i].data : 0, seq[i].ndata);
    if (seq[i].delay_after_ms) {
      d->delay_ms(d->user, seq[i].delay_after_ms);
    }
  }

  /* Orientation + pixel format come from the caller's config (bench-tunable). */
  st7735_xfer(d, ST7735_CMD_MADCTL, &d->madctl, 1);
  st7735_xfer(d, ST7735_CMD_COLMOD, &d->colmod, 1);

  /* Display on + settle. */
  st7735_xfer(d, ST7735_CMD_DISPON, 0, 0);
  d->delay_ms(d->user, 100);
}

void st7735_set_window(st7735_t *d, uint16_t x0, uint16_t y0,
                       uint16_t x1, uint16_t y1)
{
  /* CASET/RASET carry 16-bit big-endian start/end addresses. The controller's
     RAM is larger than the visible area, so the caller's xoff/yoff shift the
     window into the RAM origin (default 0; bench-tune if the image is shifted). */
  uint16_t xs = (uint16_t)(x0 + d->xoff);
  uint16_t xe = (uint16_t)(x1 + d->xoff);
  uint16_t ys = (uint16_t)(y0 + d->yoff);
  uint16_t ye = (uint16_t)(y1 + d->yoff);

  uint8_t caset[4] = { (uint8_t)(xs >> 8), (uint8_t)(xs & 0xFF),
                       (uint8_t)(xe >> 8), (uint8_t)(xe & 0xFF) };
  uint8_t raset[4] = { (uint8_t)(ys >> 8), (uint8_t)(ys & 0xFF),
                       (uint8_t)(ye >> 8), (uint8_t)(ye & 0xFF) };

  st7735_xfer(d, ST7735_CMD_CASET, caset, 4);
  st7735_xfer(d, ST7735_CMD_RASET, raset, 4);
}

void st7735_fill_rect(st7735_t *d, uint16_t x0, uint16_t y0,
                      uint16_t x1, uint16_t y1, uint16_t color)
{
  if (x1 < x0 || y1 < y0) { return; }

  st7735_set_window(d, x0, y0, x1, y1);

  uint32_t npix = (uint32_t)(x1 - x0 + 1) * (uint32_t)(y1 - y0 + 1);

  /* One RAMWR, then stream the pixels in chunks under a single CS assertion —
     re-issuing RAMWR would reset the address counter, so the chunks all ride the
     one memory-write started here. RGB565 goes out high-byte-first (MSB first
     over SPI). The staging buffer bounds SRAM to ST7735_STAGE_PIXELS*2 bytes. */
  uint8_t stage[ST7735_STAGE_PIXELS * 2];
  uint8_t hi = (uint8_t)(color >> 8);
  uint8_t lo = (uint8_t)(color & 0xFF);

  d->begin(d->user);
  d->cmd(d->user, ST7735_CMD_RAMWR);

  uint32_t remaining = npix;
  while (remaining > 0) {
    uint32_t chunk = (remaining > ST7735_STAGE_PIXELS) ? ST7735_STAGE_PIXELS
                                                       : remaining;
    for (uint32_t i = 0; i < chunk; i++) {
      stage[2 * i]     = hi;
      stage[2 * i + 1] = lo;
    }
    d->data(d->user, stage, (uint16_t)(chunk * 2));
    remaining -= chunk;
  }

  d->end(d->user);
}

void st7735_fill(st7735_t *d, uint16_t color)
{
  st7735_fill_rect(d, 0, 0, (uint16_t)(d->width - 1), (uint16_t)(d->height - 1),
                   color);
}