/*
  sd_gd32.h — SD / SDHC card driver over SPI2 (read-only).

  Implements the SPI-mode card init + single-block read per the SD Physical
  Layer spec and the vendor's decoded sequence (spec 17 §2: CMD0 x20 / CMD8 /
  ACMD41(HCS) + CMD58 CCS / CMD16=512 legacy). READ ONLY — the stock app never
  writes SD (f_write is dead code, spec 17 §4) and this rebuild keeps that
  boundary (spec 10 §4-item-9: pass-1 SD scope = read-only).

  Card types: SDSC (byte addressing), SDHC/SDXC (block addressing). Capacity is
  taken from the FAT BPB at mount time (spec 17: vendor does no CSD math), so
  this driver reports type + OCR and reads 512-byte blocks.

  Part of open-genmitsu. GPLv3.
*/
#ifndef SD_GD32_H
#define SD_GD32_H

#include <stdint.h>
#include <stdbool.h>

/* Card type codes (spec 17 §2 vendor encoding). */
#define SD_TYPE_MMC      1
#define SD_TYPE_SDSC_V1  2   /* SDSC v1 (no CMD8)          */
#define SD_TYPE_SDSC     4   /* SDSC v2 (CMD8 + no CCS)    */
#define SD_TYPE_SDHC     6   /* SDHC / SDXC (CCS set)      */

typedef struct {
  int      initialized;      /* 1 after a successful sd_init()          */
  int      sdhc;             /* 1 = block addressing (SDHC/SDXC)        */
  uint8_t  type;             /* SD_TYPE_* above                         */
  uint32_t ocr;              /* operating-condition register (CMD58)    */
} sd_info_t;

/* Initialize the card (SPI mode). Returns 0 on success, negative on failure
   (SD_ERR_*). ALWAYS leaves the SPI2 bus in the data-phase prescaler (SPI_PSC_8,
   the LCD's clock) with the card deselected — on success AND on every failure
   path — because the panel LCD shares this bus (see sd_gd32.c). */
int sd_init(void);

/* Fast hot-plug presence probe: CMD0-only, small budget (~1 ms with a card,
   ~11 ms worst case absent). Returns 1 = card present, 0 = absent/unresponsive.
   NOTE: CMD0 resets a mounted card to idle state — callers that read blocks
   must re-init after a presence change. Leaves the SPI2 bus ready for the LCD
   (data-phase clock, card deselected). */
int sd_present(void);

#define SD_ERR_NONE     0
#define SD_ERR_NOCARD  (-1)  /* no response to CMD0 / ACMD41 timeout     */
#define SD_ERR_CMD     (-2)  /* unexpected command response              */
#define SD_ERR_DATA    (-3)  /* bad data token / read failure            */

/* Read one 512-byte block (CMD17) into `buf`. `block` is the LOGICAL block
   number; the driver applies SDSC byte-vs-SDHC block addressing internally.
   Returns 0 on success, negative SD_ERR_* on failure. */
int sd_read_block(uint32_t block, uint8_t *buf);

/* Read `nblocks` consecutive blocks (single-block loop; correct, no CMD18). */
int sd_read_blocks(uint32_t block, uint8_t *buf, uint32_t nblocks);

/* Current card info (valid after sd_init). */
const sd_info_t *sd_get_info(void);

/* ---- Pure helpers (no registers; host-unit-tested) ---- */

/* CRC-7 (x^7 + x^3 + 1) over `len` bytes — the SD command CRC. */
uint8_t sd_crc7(const uint8_t *data, uint32_t len);

/* CRC-16/CCITT (x^16 + x^12 + x^5 + 1, init 0xFFFF) — the SD data-block CRC. */
uint16_t sd_crc16(const uint8_t *data, uint32_t len);

/* The 6th command byte (CRC7 << 1 | stop-bit) for a command + arg. Verified
   against the SD-spec fixed values: CMD0/arg0 -> 0x95, CMD8/0x1AA -> 0x87. */
uint8_t sd_cmd_crc(uint8_t cmd, uint32_t arg);

/* Wire address for a logical block: SDHC = block number; SDSC = block*512. */
uint32_t sd_lba(uint32_t block, int sdhc);

#endif /* SD_GD32_H */