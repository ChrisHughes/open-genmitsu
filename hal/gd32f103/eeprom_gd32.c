/*
  eeprom_gd32.c — GD32F103 settings persistence over a 1 KB flash page (M2(c)).

  Implements grbl's eeprom.h byte API so grbl's UNMODIFIED settings.c persists
  $$ / startup lines / coord data / build info verbatim (spec 08 §4, D-2). The
  two memcpy_*_with_checksum functions are copied VERBATIM from grbl eeprom.c
  so the checksum algorithm matches bit-for-bit — with ONE documented port
  addition: the block-write ends in eeprom_commit() (flash needs an explicit
  flush; AVR EEPROM writes were immediate on the vendor hardware).

  COMMIT POLICY: every grbl settings write path ends in a block write
  (settings_store_startup_line/build_info/coord_data/write_global_settings —
  all IDLE-only, and FORCE_BUFFER_SYNC_DURING_EEPROM_WRITE is enabled in
  config.h), so the flush at the end of memcpy_to_eeprom_with_checksum makes
  all of them persistent immediately. The only raw-put_char writes are the
  small zeroing pairs in settings_restore(); main_gd32.c's loop-top commit is
  the catch-all for those (residual power-loss window: documented in
  docs/IMPLEMENTATION_PLAN.md).

  Flash cannot take arbitrary byte writes (erase-before-write), so this is a
  page-buffered EEPROM: a 1 KB RAM mirror takes the byte writes, and
  eeprom_commit() flushes it (page erase + reprogram non-0xFFFF halfwords) via
  flash_gd32.c. grbl only calls the write path from write_global_settings(),
  which is IDLE-only, so the commit's bus-stalling erase never fights motion.

  Part of open-genmitsu. GPLv3.
*/
#include <stdint.h>
#include "eeprom.h"        /* grbl's eeprom API signatures (source of truth) */
#include "eeprom_gd32.h"   /* EEPROM_FLASH_BASE / EEPROM_PAGE_SIZE / init/commit */
#include "flash_gd32.h"    /* flash_unlock/lock/page_erase/program_halfword/read_byte */

/* RAM mirror of the flash settings page (grbl's eeprom address space). */
static uint8_t eeprom_image[EEPROM_PAGE_SIZE];
/* Set by eeprom_put_char; cleared by eeprom_commit / eeprom_gd32_init. */
static uint8_t eeprom_dirty = 0;

void eeprom_gd32_init(void)
{
  /* Load the flash page into the mirror. An erased (0xFF) page is fine:
     grbl's read_global_settings() checks the SETTINGS_VERSION byte and
     restores defaults when it mismatches. */
  for (uint32_t i = 0; i < EEPROM_PAGE_SIZE; i++) {
    eeprom_image[i] = flash_read_byte((uint32_t)(EEPROM_FLASH_BASE + i));
  }
  eeprom_dirty = 0;
}

unsigned char eeprom_get_char(unsigned int addr)
{
  if (addr >= EEPROM_PAGE_SIZE) { return 0xFF; }  /* out of range = erased */
  return eeprom_image[addr];
}

void eeprom_put_char(unsigned int addr, unsigned char new_value)
{
  if (addr >= EEPROM_PAGE_SIZE) { return; }       /* ignore out-of-range */
  eeprom_image[addr] = new_value;
  eeprom_dirty = 1;
}

/* ---- grbl eeprom.c memcpy_*_with_checksum, VERBATIM (see header note) ---- */

void memcpy_to_eeprom_with_checksum(unsigned int destination, char *source, unsigned int size) {
  unsigned char checksum = 0;
  for(; size > 0; size--) { 
    checksum = (checksum << 1) || (checksum >> 7);
    checksum += *source;
    eeprom_put_char(destination++, *(source++)); 
  }
  eeprom_put_char(destination, checksum);
  /* PORT ADDITION (not in grbl): flush the mirror to flash. grbl's AVR EEPROM
     wrote through immediately; GD32 flash needs the explicit page-commit. The
     checksum algorithm above is untouched. All callers are IDLE-only block
     writes (buffer-synced), so the erase stall never fights motion. */
  eeprom_commit();
}

int memcpy_from_eeprom_with_checksum(char *destination, unsigned int source, unsigned int size) {
  unsigned char data, checksum = 0;
  for(; size > 0; size--) { 
    data = eeprom_get_char(source++);
    checksum = (checksum << 1) || (checksum >> 7);
    checksum += data;    
    *(destination++) = data; 
  }
  return(checksum == eeprom_get_char(source));
}

/* ---- commit: flush the mirror to flash ---- */

void eeprom_commit(void)
{
  if (!eeprom_dirty) { return; }

  flash_unlock();
  flash_page_erase((uint32_t)EEPROM_FLASH_BASE);
  /* Program halfword-wise (flash granularity), skipping erased (0xFFFF)
     halfwords so we do not touch pages we did not change. Little-endian:
     byte[i] = low, byte[i+1] = high. */
  for (uint32_t i = 0; i < EEPROM_PAGE_SIZE; i += 2) {
    uint16_t hw = (uint16_t)(eeprom_image[i] | ((uint16_t)eeprom_image[i+1] << 8));
    if (hw != 0xFFFF) {
      flash_program_halfword((uint32_t)(EEPROM_FLASH_BASE + i), hw);
    }
  }
  flash_lock();
  eeprom_dirty = 0;
}