/*
  flash_gd32.h — GD32F103 FMC (flash controller) low-level driver (M2(c)).

  Wraps the GD32F10x UM §2.3/§2.4 unlock / page-erase / halfword-program
  sequences for the main flash. Used by eeprom_gd32.c to persist the grbl
  settings page; kept module-scoped so the FMC register sequence is testable
  and reusable (any future flash-resident storage).

  Register map / bit definitions live in gd32f103.h (FMC_KEY0/STAT0/CTL0/
  ADDR0). This driver assumes the caller has verified the target page is
  outside the running code's path for long operations (a page erase stalls
  instruction fetch from the same bank while BUSY).

  Part of open-genmitsu. GPLv3.
*/
#ifndef FLASH_GD32_H
#define FLASH_GD32_H

#include <stdint.h>

/* Unlock FMC_CTL0 (write the two KEY0 sequence values). Idempotent-safe: the
   hardware ignores a wrong sequence by re-locking, and we always write both. */
void flash_unlock(void);

/* Re-lock FMC_CTL0 (set LK). */
void flash_lock(void);

/* Erase the 1 KB page containing `addr` (addr must be page-aligned). Blocks
   until BUSY clears. Caller must flash_unlock() first. */
void flash_page_erase(uint32_t addr);

/* Program one halfword at `addr` (2-byte aligned). The target must be erased
   (0xFFFF) or this sets PGERR and the write is rejected. Blocks until done.
   Caller must flash_unlock() first. */
void flash_program_halfword(uint32_t addr, uint16_t data);

/* Memory-mapped flash read (no FMC command needed; flash is in the address map). */
uint8_t flash_read_byte(uint32_t addr);

#endif /* FLASH_GD32_H */