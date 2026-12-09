/*
  eeprom_gd32.h — GD32F103 settings persistence (M2(c)), spec 08 §4.

  Implements grbl's eeprom.h API (eeprom_get_char / eeprom_put_char /
  memcpy_to_eeprom_with_checksum / memcpy_from_eeprom_with_checksum) over a
  single 1 KB FMC flash page, so grbl's UNMODIFIED settings.c persists $$ /
  startup lines / coord data / build info exactly as on AVR.

  Layout decision (spec 08 §4, DECIDED): the page is a direct 1:1 mirror of
  grbl's eeprom address space (SETTINGS_VERSION at addr 0, settings_t at
  EEPROM_ADDR_GLOBAL=1, params @512, startup @768, build info @942 — all < 1 KB).
  This is GRBL-shaped, NOT the vendor's 0x0B-magic page (spec §2); byte-level
  interop with stock is out of scope v1. grbl's own SETTINGS_VERSION byte is the
  page-validity marker and memcpy_*_with_checksum supplies per-block checksums.

  The page sits at 0x0801E000, outside the app image (0x6800-0x1DFFF), so
  settings survive SD-card updates (A17). A 1 KB RAM mirror buffers byte writes
  (flash cannot take arbitrary byte writes); eeprom_commit() flushes it.

  Part of open-genmitsu. GPLv3.
*/
#ifndef EEPROM_GD32_H
#define EEPROM_GD32_H

#include <stdint.h>

/* Settings page: 1 KB at 0x0801E000 (spec 08 §4). Relocatable to a RAM model
   for host unit tests (same mechanism as USART1/NVIC bases). */
#ifdef OG_TEST_REGISTER_BASE_RELOCATE
extern uintptr_t og_test_flash_base;   /* strong in test_eeprom_gd32.c -> RAM */
#define EEPROM_FLASH_BASE     og_test_flash_base
#else
#define EEPROM_FLASH_BASE     0x0801E000UL
#endif
#define EEPROM_PAGE_SIZE      1024

/* Load the flash settings page into the RAM mirror. Call once at boot before
   settings_init(). An erased (0xFF) page is fine: grbl's read_global_settings()
   checks the SETTINGS_VERSION byte and restores defaults when it mismatches. */
void eeprom_gd32_init(void);

/* Flush the RAM mirror to flash (erase page + reprogram non-0xFFFF halfwords)
   if any eeprom_put_char has happened since the last commit/init. Safe to call
   when clean (no-op). Run in IDLE state (page erase stalls the bus). */
void eeprom_commit(void);

#endif /* EEPROM_GD32_H */