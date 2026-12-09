/*
  flash_gd32.c — GD32F103 FMC low-level flash driver (M2(c)).

  Sequences per GD32F10x UM §2.3.5 (page erase), §2.3.6 (program), §2.3.3
  (unlock). Register/bit definitions are in gd32f103.h. This mirrors the
  vendor app's own FMC driver (spec 08 §1: unlock / status-poll / sector-erase /
  halfword-program) but is written clean-room from the public UM.

  Notes:
   - A page erase / program makes the flash array BUSY; instruction fetch from
     the same bank stalls until it clears, so the busy-wait below effectively
     parks the CPU until the operation finishes. Settings commits therefore run
     in IDLE state (grbl's write_global_settings is IDLE-only) — no motion, and
     the serial RX ring absorbs host traffic during the ~tens-of-ms erase.
   - Program only clears bits: the target halfword must be 0xFFFF (erased) or
     the FMC sets PGERR and rejects the write. eeprom_commit erases the page
     first, so every program targets a freshly-erased halfword.

  Part of open-genmitsu. GPLv3.
*/
#include "gd32f103.h"
#include "flash_gd32.h"

/* Block until the FMC is idle (BUSY clears). Flash ops always complete in
   hardware; no timeout in v1 (matches the vendor's basic poll). */
static void flash_wait_busy(void)
{
  while (FMC_STAT0 & FMC_STAT0_BUSY) { /* spin */ }
}

void flash_unlock(void)
{
  /* UM §2.3.3: two consecutive KEY0 writes clear the CTL0 LK bit. A wrong
     sequence re-locks, so always write both in order. */
  FMC_KEY0 = FMC_KEY0_UNLOCK1;
  FMC_KEY0 = FMC_KEY0_UNLOCK2;
}

void flash_lock(void)
{
  FMC_CTL0 |= FMC_CTL0_LK;
}

void flash_page_erase(uint32_t addr)
{
  flash_wait_busy();
  FMC_CTL0 |= FMC_CTL0_PER;      /* page-erase command            */
  FMC_ADDR0 = addr;              /* target page (page-aligned)    */
  FMC_CTL0 |= FMC_CTL0_START;    /* launch (START self-clears)    */
  flash_wait_busy();
  FMC_CTL0 &= ~FMC_CTL0_PER;     /* clear the command bit         */
}

void flash_program_halfword(uint32_t addr, uint16_t data)
{
  flash_wait_busy();
  FMC_CTL0 |= FMC_CTL0_PG;       /* program command               */
  *(volatile uint16_t *)addr = data;  /* DBUS halfword write      */
  flash_wait_busy();
  FMC_CTL0 &= ~FMC_CTL0_PG;      /* clear the command bit         */
}

uint8_t flash_read_byte(uint32_t addr)
{
  return *(const volatile uint8_t *)addr;
}