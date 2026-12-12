/*
  sdtest_main.c — SD-read bench test firmware (GD32F103 3018-ProVer-V2).

  Validates the SD-read half of the offline-controller milestone BEFORE the LCD /
  key work (which is blocked on the panel pin-map, ledger A13):
    1. CRC self-check: sd_cmd_crc(0,0) must equal the SD-spec 0x95 and
       sd_cmd_crc(8,0x1AA) the 0x87 — proves the CRC-7 implementation without a
       card (a bench oracle for the pure helpers).
    2. sd_init() over SPI2 (CS=PB1, SCK/MISO/MOSI=PB13/14/15): card type / SDHC / OCR.
    3. Mount the read-only FAT layer and enumerate the root directory to serial
       (name + size per file), plus the volume capacity from the BPB.
    4. 'r' re-enumerates (swap cards without a power-cycle); 1 s heartbeat.

  READ ONLY — no motion, no SD writes (spec 10 §4-item-9 boundary). Drop
  build/sdtest/firmware.bin on the SD as firmware.bin (stock bootloader chain).

  Part of open-genmitsu. GPLv3.
*/
#include <stdint.h>
#include <stdbool.h>

#include "gd32f103.h"
#include "sd_gd32.h"
#include "sd_fat.h"

void uart1_init(uint32_t baud);
void uart1_send_string(const char *s);
int  uart1_available(void);
int  uart1_getc(void);
void delay_ms(uint32_t ms);

static void send_u32(uint32_t v)
{
  char buf[11];
  int i = 10;
  buf[10] = '\0';
  do { buf[--i] = (char)('0' + (v % 10)); v /= 10; } while (v);
  uart1_send_string(&buf[i]);
}

static void send_hex32(uint32_t v)
{
  static const char H[] = "0123456789ABCDEF";
  char buf[9];
  for (int i = 0; i < 8; i++) { buf[i] = H[(v >> (4 * (7 - i))) & 0xFUL]; }
  buf[8] = '\0';
  uart1_send_string("0x");
  uart1_send_string(buf);
}

/* sdfat disk-read callback -> sd_gd32 single/multi block read. */
static int sd_disk_read(uint32_t sector, uint8_t *buf, uint32_t count)
{
  return sd_read_blocks(sector, buf, count);
}

/* Enumeration callback: print "  NAME.EXT  <size>". */
static int print_file_cb(const char *name, uint32_t size, void *user)
{
  (void)user;
  uart1_send_string("  ");
  uart1_send_string(name);
  uart1_send_string("   ");
  send_u32(size);
  uart1_send_string(" B\r\n");
  return 0;
}

static void crc_selftest(void)
{
  uint8_t c0 = sd_cmd_crc(0, 0);
  uint8_t c8 = sd_cmd_crc(8, 0x1AA);
  uart1_send_string("[crc] CMD0="); send_hex32(c0);
  uart1_send_string(" (want 0x95)  CMD8="); send_hex32(c8);
  uart1_send_string(" (want 0x87)  -> ");
  uart1_send_string((c0 == 0x95 && c8 == 0x87) ? "PASS\r\n" : "FAIL\r\n");
}

/* Mount-failure diagnostic: dump sector 0 so the bench log shows *why* the
   mount bailed — is sector 0 an MBR (partition table present?) or a foreign /
   corrupted BPB? Read-only; fires only when sdfat_mount returns non-zero. */
static void dump_sec0_diag(void)
{
  static uint8_t sec[512];
  int rr = sd_read_block(0, sec);
  uart1_send_string("[sec0] read rc=");
  send_u32((uint32_t)(rr < 0 ? -rr : rr));
  if (rr != 0) { uart1_send_string("  (read failed)\r\n"); return; }
  uart1_send_string("\r\n[sec0] sig=");
  send_hex32(((uint32_t)sec[510] << 8) | (uint32_t)sec[511]);
  uart1_send_string("  MBR part0: type=");
  send_hex32(sec[446 + 4]);
  uart1_send_string(" lba=");
  send_hex32((uint32_t)sec[454] | ((uint32_t)sec[455] << 8) |
             ((uint32_t)sec[456] << 16) | ((uint32_t)sec[457] << 24));
  uart1_send_string("\r\n[sec0] BPB: bps=");
  send_hex32((uint32_t)sec[11] | ((uint32_t)sec[12] << 8));
  uart1_send_string(" spc=");
  send_hex32(sec[13]);
  uart1_send_string(" nfat=");
  send_hex32(sec[16]);
  uart1_send_string("\r\n");
}

static void enumerate(void)
{
  static sdfat_t fs;
  int rc = sdfat_mount(&fs, sd_disk_read);
  if (rc != 0) {
    dump_sec0_diag();
    uart1_send_string("[fat] mount failed (rc=");
    send_u32((uint32_t)(-rc));
    uart1_send_string(") — no card / not FAT?\r\n");
    return;
  }
  uart1_send_string("[fat] mounted: FAT");
  send_u32(fs.fat_type);
  uart1_send_string("  sectors=");
  send_u32(fs.total_sectors);
  uart1_send_string("  (~");
  send_u32(fs.total_sectors / 2048u);   /* KiB-ish (MB would need more digits) */
  uart1_send_string("K)\r\n");
  uart1_send_string("[fat] root directory:\r\n");
  sdfat_list_root(&fs, print_file_cb, NULL);
  uart1_send_string("[fat] end of list\r\n");
}

int main(void)
{
  uart1_init(115200);

  uart1_send_string("\r\n=== open-genmitsu SD-read test ===\r\n");
  uart1_send_string("GD32F103 @ 72 MHz | SD SPI2 CS=PB1 SCK/MISO/MOSI=PB13/14/15 | READ-ONLY\r\n");

  crc_selftest();

  uart1_send_string("[sd] init...\r\n");
  int rc = sd_init();
  if (rc != SD_ERR_NONE) {
    uart1_send_string("[sd] init FAILED (rc=");
    send_u32((uint32_t)(-rc));
    uart1_send_string(") — check card / wiring\r\n");
  } else {
    const sd_info_t *info = sd_get_info();
    uart1_send_string("[sd] OK: type=");
    send_u32(info->type);
    uart1_send_string(info->sdhc ? " SDHC/SDXC (block)" : " SDSC (byte)");
    uart1_send_string("  OCR=");
    send_hex32(info->ocr);
    uart1_send_string("\r\n");
    enumerate();
  }

  uart1_send_string("[sd] 'r' re-enumerate | heartbeat 1 s\r\n");
  uint32_t beat = 0;
  for (;;) {
    while (uart1_available()) {
      int c = uart1_getc();
      if (c == 'r') { enumerate(); }
    }
    delay_ms(1000);
    uart1_send_string("alive ");
    send_u32(beat++);
    uart1_send_string("\r\n");
  }
  return 0; /* not reached */
}