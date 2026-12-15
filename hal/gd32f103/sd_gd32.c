/*
  sd_gd32.c — SD / SDHC card driver over SPI2 (read-only). See sd_gd32.h.

  SPI protocol notes (SD Physical Layer Simplified Spec, SPI mode):
   - Command = 6 bytes on MOSI while CS low: 0x40|cmd, arg[31..24..8..0],
     CRC7<<1|stop. Response: the card holds MISO low until it answers (up to
     8 bytes of 0xFF padding = Ncr); we clock 0xFF until a non-0xFF byte (the
     response start bit) appears, then read the response bytes.
   - R1 = 1 byte (status). R7 (CMD8) = R1 + 4 bytes. R3 (CMD58/OCR) = R1 + 4.
   - Data read (CMD17): after R1==0, the card sends a data token 0xFE, then
     512 data bytes + 2 CRC bytes, then busy (MISO low) until programmed.

  Init clock is <= 400 kHz (SPI_PSC_128 = 281 kHz @ 36 MHz PCLK1) per the SD
  spec; we switch to the data-phase clock (SPI_PSC_8 = 4.5 MHz) once the card is
  active. The panel LCD SHARES this bus, so sd_init() restores SPI_PSC_8 on EVERY
  exit path — including the no-card / init-failure early returns (owner bench
  2026-12-14: leaking the 281 kHz init clock made the LCD 16x slower).
  Read-only: no CMD24/25, no write path (spec 10 §4-item-9 boundary).

  Part of open-genmitsu. GPLv3.
*/
#include "gd32f103.h"
#include "spi_gd32.h"
#include "sd_gd32.h"

static sd_info_t g_sd;

/* Response wait: the card may pad with up to 8 bytes of 0xFF (Ncr) before the
   start bit — the SD spec guarantees the response begins within 8 clock
   cycles. Clock 0xFF until a non-0xFF byte arrives or we time out.
   Bench 2026-12-12: the old 0x80000 budget was ~15 s per wait at the 281 kHz
   init clock, and MISO carries an internal pull-up (spi_gd32) — so an ABSENT
   card (MISO stuck high) spun the full timeout on each of the 20 CMD0 retries
   (~5 min). 0x400 is still 128x the spec's 8-bit window (generous for any
   compliant card) and makes a no-card probe fail fast (~0.6 s) — a
   prerequisite for probing SD presence at panel boot (uitest). */
#define SD_RESP_TIMEOUT 0x400u

/* Init-phase response wait: the SD spec guarantees a response start within
   Ncr = 8 bytes. 64 is 8x that (very generous for any compliant card) and
   keeps the bounded loops cheap: a no-card CMD0 probe fails in ~40 ms (was
   ~0.6 s with the 0x400 budget) and a wedged card's ACMD41 power-up loop is
   bounded to seconds, not minutes (owner bench 2026-12-14: boot-splash hang).
   The READ path keeps the larger SD_RESP_TIMEOUT (the CMD17 data token /
   busy-wait can legitimately be slower). */
#define SD_INIT_RESP_TIMEOUT 0x40u

/* Response wait with an explicit budget (the presence probe uses a smaller
   one so a no-card poll stays in the millisecond range). */
static uint8_t sd_resp_byte_to(uint32_t timeout)
{
  uint8_t b;
  do { b = spi2_xfer(0xFFu); } while (b == 0xFFu && --timeout);
  return b;                       /* 0xFF == timeout */
}

/* One command frame with an explicit response-wait budget. */
static uint8_t sd_cmd_to(uint8_t cmd, uint32_t arg, uint8_t crc,
                         uint32_t resp_timeout)
{
  spi2_cs(false);
  spi2_xfer(0xFFu);
  spi2_cs(true);
  spi2_xfer((uint8_t)(0x40u | cmd));
  spi2_xfer((uint8_t)(arg >> 24));
  spi2_xfer((uint8_t)(arg >> 16));
  spi2_xfer((uint8_t)(arg >> 8));
  spi2_xfer((uint8_t)arg);
  spi2_xfer(crc);
  return sd_resp_byte_to(resp_timeout);
}

/* Send one command (CS toggled high->low for a clean slate) and return the
   first response byte (R1) or 0xFF on timeout. */
static uint8_t sd_cmd(uint8_t cmd, uint32_t arg, uint8_t crc)
{
  return sd_cmd_to(cmd, arg, crc, SD_RESP_TIMEOUT);
}

/* CMD55 + ACMD41 (the application-specific command wrapper). Returns ACMD41's
   R1 or 0xFF. */
static uint8_t sd_acmd41(uint32_t arg)
{
  sd_cmd_to(55, 0, sd_cmd_crc(55, 0), SD_INIT_RESP_TIMEOUT); /* CMD55 -> R1 (ignored) */
  return sd_cmd_to(41, arg, sd_cmd_crc(41, arg), SD_INIT_RESP_TIMEOUT);
}

int sd_init(void)
{
  g_sd.initialized = 0;
  g_sd.sdhc = 0;
  g_sd.type = 0;
  g_sd.ocr = 0;

  spi2_init(SPI_PSC_128);          /* ~281 kHz init clock (SD spec <= 400 kHz) */
  spi2_cs(false);                  /* CS HIGH (deselected) — bench 2026-12-12:
                                      spi2_cs(true) asserts LOW; the old code
                                      selected the card here, violating the
                                      spec's CS-high power-up sequencing. */
  for (int i = 0; i < 10; i++) { spi2_xfer(0xFFu); }   /* >= 80 clocks, CS high */

  /* CMD0 GO_IDLE_STATE until the card reports idle (R1 bit0 == 1). */
  int idle = 0;
  for (int i = 0; i < 20; i++) {
    uint8_t r1 = sd_cmd_to(0, 0, sd_cmd_crc(0, 0), SD_INIT_RESP_TIMEOUT);
    if (r1 != 0xFFu && (r1 & 0x01u)) { idle = 1; break; }
  }
  if (!idle) {
    /* EVERY exit must hand the shared SPI2 bus back at the LCD's data-phase
       clock. The panel LCD shares this bus (spi_gd32); leaving it at the
       281 kHz init clock makes every LCD blit 16x slower (owner bench
       2026-12-14: "UI 10-25x slower, renders pixel by pixel" with NO card
       present — this no-card early return was the leak). */
    spi2_set_psc(SPI_PSC_8);
    spi2_cs(false);
    return SD_ERR_NOCARD;
  }

  /* CMD8 SEND_IF_COND (arg 0x1AA = 2.7-3.6V, check pattern 0xAA). A valid R7
     with check pattern 0xAA => the card understands CMD8 (SDHC/SDXC candidate;
     confirmed by CCS below). No response => SDSC v1 or MMC. */
  g_sd.sdhc = 0;
  uint8_t r1 = sd_cmd(8, 0x1AA, sd_cmd_crc(8, 0x1AA));
  if (r1 != 0xFFu) {
    uint8_t r7[4];
    spi2_read(r7, 4);
    /* R7 layout (MSB-first): r7[0]=bits31:24 .. r7[3]=bits7:0. Check pattern =
       R7[7:0] = r7[3]; voltage-accepted = R7[11:8] = r7[2] & 0x0F. */
    uint8_t check = r7[3];
    uint8_t volt  = (uint8_t)(r7[2] & 0x0Fu);
    if ((check & 0xFFu) == 0xAAu && volt == 0x1u) {
      g_sd.sdhc = 1;               /* tentative; CCS decides below */
    }
  }

  /* ACMD41 power-up loop: HCS=1 (arg bit30) for an SDHC candidate, else 0.
     R1 bit0 == 0 => the card is ready (OCR valid). The SD spec allows up to
     ~1 s for power-up; with a present card each round is ~0.4 ms at 281 kHz,
     so 2000 rounds covers a slow card's full window. The old 8000-round cap
     with the 0x400 response budget could block the boot for MINUTES on a
     wedged card (owner bench 2026-12-14: boot-splash hang); 2000 rounds with
     the 64-byte init budget bounds the worst case to seconds. */
  uint32_t arg = g_sd.sdhc ? 0x40000000u : 0x00000000u;
  int powered = 0;
  for (int i = 0; i < 2000; i++) {
    uint8_t a = sd_acmd41(arg);
    if (a != 0xFFu && (a & 0x01u) == 0) { powered = 1; break; }
  }
  if (!powered) {
    /* Restore the shared-bus LCD clock on this exit too (see the CMD0 note). */
    spi2_set_psc(SPI_PSC_8);
    spi2_cs(false);
    return SD_ERR_NOCARD;
  }

  if (g_sd.sdhc) {
    /* CMD58 READ_OCR: read the 4-byte OCR; CCS = OCR bit 30. */
    sd_cmd(58, 0, sd_cmd_crc(58, 0));
    uint8_t ocr[4];
    spi2_read(ocr, 4);
    g_sd.ocr = ((uint32_t)ocr[0] << 24) | ((uint32_t)ocr[1] << 16)
             | ((uint32_t)ocr[2] << 8) | (uint32_t)ocr[3];
    g_sd.sdhc = (g_sd.ocr & (1UL << 30)) ? 1 : 0;   /* CCS bit 30 */
    g_sd.type = g_sd.sdhc ? SD_TYPE_SDHC : SD_TYPE_SDSC;
  } else {
    /* SDSC v2 (CMD8 seen but no CCS) or v1/MMC. CMD16 = 512 for SDSC. */
    sd_cmd(16, 512, sd_cmd_crc(16, 512));
    sd_cmd(58, 0, sd_cmd_crc(58, 0));               /* OCR (optional, for info) */
    uint8_t ocr[4];
    spi2_read(ocr, 4);
    g_sd.ocr = ((uint32_t)ocr[0] << 24) | ((uint32_t)ocr[1] << 16)
             | ((uint32_t)ocr[2] << 8) | (uint32_t)ocr[3];
    g_sd.type = SD_TYPE_SDSC;
  }

  /* Data-phase clock (4.5 MHz) and leave the card deselected. Bench
     2026-12-12: spi2_cs(true) asserts LOW (selected) — the old tail left the
     card SELECTED, so every later LCD transaction on the shared bus was also
     seen by the card. spi2_cs(false) drives CS HIGH (deselected). */
  spi2_set_psc(SPI_PSC_8);
  spi2_cs(false);
  g_sd.initialized = 1;
  return SD_ERR_NONE;
}

/* Fast hot-plug presence probe (owner bench 2026-12-12, round 3: boot-only
   detection missed insert/remove while running). CMD0-only at the init clock
   with a small response budget: ~1 ms with a card, ~11 ms worst case absent —
   light enough to poll every second beside the UI key scanner. NOTE: CMD0
   resets a mounted card to idle state; callers that read blocks must re-init
   after a presence change (the P3 mount flow re-inits anyway). The SPI2 bus
   is left at the data-phase clock with the card deselected, so the LCD on the
   shared bus is undisturbed. Returns 1 = card present, 0 = absent/unresponsive. */
int sd_present(void)
{
  spi2_set_psc(SPI_PSC_128);        /* init clock (<= 400 kHz) per SD spec */
  spi2_cs(false);                   /* CS high (deselect) */
  for (int i = 0; i < 10; i++) { spi2_xfer(0xFFu); }   /* >= 80 clocks */
  int present = 0;
  for (int i = 0; i < 3; i++) {
    uint8_t r1 = sd_cmd_to(0, 0, sd_cmd_crc(0, 0), 0x80u);
    if (r1 != 0xFFu && (r1 & 0x01u)) { present = 1; break; }
  }
  spi2_set_psc(SPI_PSC_8);          /* restore the data-phase clock */
  spi2_cs(false);                   /* leave the card deselected (HIGH) */
  return present;
}

int sd_read_block(uint32_t block, uint8_t *buf)
{
  if (!g_sd.initialized) { return SD_ERR_NOCARD; }
  uint32_t addr = sd_lba(block, g_sd.sdhc);
  uint8_t r1 = sd_cmd(17, addr, sd_cmd_crc(17, addr));   /* CMD17 READ_SINGLE */
  if (r1 != 0x00u) { return SD_ERR_CMD; }

  /* Wait for the data token 0xFE (the card may pad 0xFF first). */
  uint32_t t = SD_RESP_TIMEOUT;
  uint8_t token;
  do { token = spi2_xfer(0xFFu); } while (token == 0xFFu && --t);
  if (token != 0xFEu) { return SD_ERR_DATA; }

  spi2_read(buf, 512);
  spi2_xfer(0xFFu);                    /* data CRC (2 bytes; not verified here) */
  spi2_xfer(0xFFu);

  /* Wait out the card's programming busy (MISO held low until ready). */
  t = SD_RESP_TIMEOUT;
  uint8_t b;
  do { b = spi2_xfer(0xFFu); } while (b == 0x00u && --t);
  return SD_ERR_NONE;
}

int sd_read_blocks(uint32_t block, uint8_t *buf, uint32_t nblocks)
{
  for (uint32_t i = 0; i < nblocks; i++) {
    int rc = sd_read_block(block + i, buf + (size_t)i * 512u);
    if (rc != SD_ERR_NONE) { return rc; }
  }
  return SD_ERR_NONE;
}

const sd_info_t *sd_get_info(void) { return &g_sd; }

/* ---- Pure helpers (host-unit-tested) ---- */

uint8_t sd_crc7(const uint8_t *data, uint32_t len)
{
  uint8_t crc = 0;
  for (uint32_t i = 0; i < len; i++) {
    uint8_t b = data[i];
    for (int j = 7; j >= 0; j--) {
      uint8_t bit = (uint8_t)(((crc >> 6) ^ ((b >> j) & 1u)) & 1u);
      crc = (uint8_t)((crc << 1) & 0x7Fu);
      if (bit) { crc ^= 0x09u; }        /* x^7 + x^3 + 1 */
    }
  }
  return crc;
}

uint16_t sd_crc16(const uint8_t *data, uint32_t len)
{
  uint16_t crc = 0xFFFFu;
  for (uint32_t i = 0; i < len; i++) {
    crc ^= (uint16_t)((uint16_t)data[i] << 8);
    for (int j = 0; j < 8; j++) {
      if (crc & 0x8000u) { crc = (uint16_t)((crc << 1) ^ 0x1021u); }
      else               { crc = (uint16_t)(crc << 1); }
    }
  }
  return crc;
}

uint8_t sd_cmd_crc(uint8_t cmd, uint32_t arg)
{
  uint8_t frame[5];
  frame[0] = (uint8_t)(0x40u | cmd);
  frame[1] = (uint8_t)(arg >> 24);
  frame[2] = (uint8_t)(arg >> 16);
  frame[3] = (uint8_t)(arg >> 8);
  frame[4] = (uint8_t)arg;
  return (uint8_t)((sd_crc7(frame, 5) << 1) | 1u);
}

uint32_t sd_lba(uint32_t block, int sdhc)
{
  return sdhc ? block : (block << 9);   /* SDSC uses byte addressing (x512) */
}