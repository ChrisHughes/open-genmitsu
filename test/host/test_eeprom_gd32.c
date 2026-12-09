/*
  test_eeprom_gd32.c — host unit test for the GD32 settings persistence layer
  (hal/gd32f103/eeprom_gd32.c, M2(c), spec 08 §4).

  Compiles the REAL eeprom_gd32.c (grbl eeprom byte API over a page-buffered
  flash mirror) against stubbed flash_gd32 functions backed by a RAM model of
  the 1 KB settings page. The stubs map addresses relative to EEPROM_FLASH_BASE
  (0x0801E000 — the real settings-page address, so NO register relocation and no
  64-bit truncation) onto the model. Exercises byte access, the verbatim grbl
  checksum blocks, commit erase/program, round-trip, and bounds safety.

  Part of open-genmitsu. GPLv3.
*/
#include <stdio.h>
#include <stdint.h>
#include <string.h>

#include "eeprom.h"        /* grbl eeprom API signatures */
#include "eeprom_gd32.h"   /* EEPROM_FLASH_BASE / EEPROM_PAGE_SIZE / init/commit */
#include "flash_gd32.h"    /* flash function declarations (stubbed below) */

/* RAM model of the 1 KB flash settings page. */
static uint8_t g_flash_model[EEPROM_PAGE_SIZE] __attribute__((aligned(4)));

/* ---- flash_gd32 stubs (eeprom_gd32.c's only external deps) ---- */
static int g_erase_calls = 0, g_program_calls = 0, g_unlock_calls = 0, g_lock_calls = 0;

void flash_unlock(void) { g_unlock_calls++; }
void flash_lock(void) { g_lock_calls++; }
void flash_page_erase(uint32_t addr) {
  (void)addr;
  g_erase_calls++;
  memset(g_flash_model, 0xFF, sizeof(g_flash_model));
}
void flash_program_halfword(uint32_t addr, uint16_t data) {
  uint32_t offset = addr - (uint32_t)EEPROM_FLASH_BASE;
  g_program_calls++;
  memcpy(&g_flash_model[offset], &data, 2);
}
uint8_t flash_read_byte(uint32_t addr) {
  return g_flash_model[addr - (uint32_t)EEPROM_FLASH_BASE];
}

static int g_checks = 0, g_failed = 0;
#define CHECK(cond, msg) \
  do { g_checks++; if (!(cond)) { g_failed++; \
    printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, msg); } } while (0)

static void reset_flash(void) {
  memset(g_flash_model, 0xFF, sizeof(g_flash_model));
  g_erase_calls = g_program_calls = g_unlock_calls = g_lock_calls = 0;
}

int main(void) {
  /* 1: init from an erased page -> mirror reads 0xFF everywhere. */
  reset_flash();
  eeprom_gd32_init();
  CHECK(eeprom_get_char(0) == 0xFF, "erased init: addr0 = 0xFF");
  CHECK(eeprom_get_char(511) == 0xFF, "erased init: addr511 = 0xFF");
  CHECK(eeprom_get_char(1023) == 0xFF, "erased init: addr1023 = 0xFF");

  /* 2: put_char updates the mirror; get_char reads it back. */
  eeprom_put_char(0, 0x32);
  eeprom_put_char(1, 0xAB);
  CHECK(eeprom_get_char(0) == 0x32, "put/get addr0");
  CHECK(eeprom_get_char(1) == 0xAB, "put/get addr1");
  CHECK(eeprom_get_char(2) == 0xFF, "untouched addr2 still 0xFF");

  /* 3: commit flushes the mirror (erase + program only non-0xFFFF halfwords). */
  eeprom_commit();
  CHECK(g_erase_calls == 1, "commit erased once");
  CHECK(g_unlock_calls == 1 && g_lock_calls == 1, "commit unlocked+locked once");
  CHECK(g_program_calls == 1, "commit programmed exactly 1 halfword (skip 0xFFFF)");
  CHECK(g_flash_model[0] == 0x32, "flash[0] = 0x32 after commit");
  CHECK(g_flash_model[1] == 0xAB, "flash[1] = 0xAB after commit");
  CHECK(g_flash_model[2] == 0xFF, "flash[2] untouched (0xFF)");

  /* 4: commit when clean is a no-op. */
  int e0 = g_erase_calls;
  eeprom_commit();
  CHECK(g_erase_calls == e0, "clean commit does not erase");

  /* 5: round-trip — re-init from flash recovers the mirror. */
  eeprom_gd32_init();
  CHECK(eeprom_get_char(0) == 0x32, "round-trip addr0");
  CHECK(eeprom_get_char(1) == 0xAB, "round-trip addr1");

  /* 6: checksum block write/read (verbatim grbl algorithm). */
  char src[16], dst[16];
  for (int i = 0; i < 16; i++) { src[i] = (char)(i * 7 + 1); dst[i] = 0; }
  memcpy_to_eeprom_with_checksum(200, src, 16);
  eeprom_commit();
  eeprom_gd32_init();
  CHECK(memcpy_from_eeprom_with_checksum(dst, 200, 16) == 1, "checksum block read OK");
  CHECK(memcmp(src, dst, 16) == 0, "checksum block data matches");

  /* 7: a corrupted data byte -> checksum mismatch. NOTE: grbl's checksum uses
     `(c << 1) || (c >> 7)` — a LOGICAL or, so once the accumulator is nonzero
     it collapses to `1 + last byte`. Corrupting any byte except the final one
     of the block is (by grbl's own algorithm) undetectable; we corrupt the
     final data byte, which the verbatim algorithm does catch. */
  eeprom_put_char(215, (unsigned char)(eeprom_get_char(215) ^ 0xFF));
  eeprom_commit();
  eeprom_gd32_init();
  CHECK(memcpy_from_eeprom_with_checksum(dst, 200, 16) == 0, "corrupted byte -> checksum fail");

  /* 8: out-of-range access is safe (no crash, no corruption). */
  CHECK(eeprom_get_char(2000) == 0xFF, "out-of-range read = 0xFF");
  eeprom_put_char(2000, 0x55);
  CHECK(eeprom_get_char(2000) == 0xFF, "out-of-range write ignored");

  /* 9: block writes auto-commit (PORT ADDITION): the flash already holds the
     data when memcpy_to_eeprom_with_checksum returns — grbl settings writes
     (all of which end in a block write) are persistent without an explicit
     eeprom_commit(). */
  reset_flash();
  eeprom_gd32_init();
  memcpy_to_eeprom_with_checksum(500, src, 16);
  CHECK(g_erase_calls == 1, "block write erased once");
  CHECK(memcmp(&g_flash_model[500], src, 16) == 0, "block write landed in flash");
  CHECK(g_flash_model[516] != 0xFF, "block checksum landed in flash");

  printf("eeprom_gd32: %d checks, %d failed\n", g_checks, g_failed);
  return g_failed ? 1 : 0;
}