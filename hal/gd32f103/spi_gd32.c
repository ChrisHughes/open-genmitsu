/*
  spi_gd32.c — GD32F103 SPI2 polled master (SD-card slot). See spi_gd32.h.

  Register layout is UM-verified (GD32F10x UM Rev3.0 §18.5): SPI_STAT RBNE=bit0
  / TBE=bit1 / TRANS=bit7 (NOT the dirty agent's off-by-one "bit1 RXNE/bit2 TXE"
  — see gd32f103.h note). Polling: wait TBE before writing DATA, wait RBNE after,
  read DATA (which clears RBNE). Overrun (RXORERR) is cleared by the DATA read +
  a STAT read per the UM RXORERR clear sequence.

  Part of open-genmitsu. GPLv3.
*/
#include "gd32f103.h"
#include "gpio_gd32f103.h"
#include "board_config.h"
#include "spi_gd32.h"

/* SD pins come from board_config.h (single source of truth; spec 18 §1.1). The
   microSD is wired in SPI mode over the shared HC245 panel bus:
     CS   = BOARD_SD_CS_PIN   (PB1, GPIO — NOT PB12; PB12 is the LCD's CS)
     SCK/MISO/MOSI = BOARD_SD_*_PIN, which must equal SPI2's MCU-fixed AF pins
                     (PB13/PB14/PB15). Port char -> gpio_port_t uses the enum's
     char values (GPIO_PORT_B='B'), the same pattern as estop_gd32.c. */
#define SPI2_PORT      ((gpio_port_t)BOARD_SD_SPI_PORT)
#define SPI2_CS_PIN    BOARD_SD_CS_PIN
#define SPI2_SCK_PIN   BOARD_SD_SCK_PIN
#define SPI2_MISO_PIN  BOARD_SD_MISO_PIN
#define SPI2_MOSI_PIN  BOARD_SD_MOSI_PIN

/* Per-byte bound on the TBE/RBNE polling loops in spi2_xfer(). The slowest
   legitimate byte is the SD *init* clock (SPI_PSC_128 = 281 kHz => ~28 us/byte,
   ~400-800 poll iterations at 72 MHz); this cap (~0.6-1.1 ms) is >10x that, so
   it never fires on healthy traffic but DOES bound a true bus/peripheral stall.
   Without it a stuck SPI2 (or a card that stops clocking mid-read) hangs the CPU
   forever — and because the panel LCD shares this bus, an unbounded wait here
   freezes the whole UI and, at boot, wedges sd_mount_and_list() before grbl's
   reset loop ever starts (owner bench 2026-12-14: boot-splash lockup). On
   timeout we return 0xFF, which the SD driver already reads as "no response"
   (sd_cmd checks r1 != 0xFF), so a stall degrades to a clean mount failure. */
#define SPI2_XFER_TIMEOUT  0x2000u

void spi2_init(uint32_t psc)
{
  gpio_clock_enable(SPI2_PORT);

  /* SD CS (BOARD_SD_CS_PIN = PB1): general-purpose output push-pull, idle HIGH
     (deselected). Set the level BEFORE the mode switch so the pin never glitches
     low. (PB12 is the LCD's CS on this shared bus — not driven here.) */
  gpio_write(SPI2_PORT, SPI2_CS_PIN, true);
  gpio_configure(SPI2_PORT, SPI2_CS_PIN, GPIO_MODE_OUTPUT_PP);

  /* PB13 = SCK, PB15 = MOSI: alternate-function push-pull 50 MHz.
     PB14 = MISO: input with pull-up. */
  gpio_configure(SPI2_PORT, SPI2_SCK_PIN, GPIO_MODE_AF_PP);
  gpio_configure(SPI2_PORT, SPI2_MISO_PIN, GPIO_MODE_INPUT_PU);
  gpio_configure(SPI2_PORT, SPI2_MOSI_PIN, GPIO_MODE_AF_PP);

  /* Peripheral clock (APB1). */
  RCC_APB1ENR |= RCC_APB1ENR_SPI2EN;

  /* CTL0: master, mode 0 (CKPL=0/CKPH=0), 8-bit (FF16=0), MSB-first (LF=0),
     software NSS held HIGH (SWNSSEN=1, SWNSS=1) so no hardware-NSS CONFERR, and
     the requested prescaler. SPIEN is set last (single write arms the block). */
  SPI2_CTL0 = SPI_CTL0_MSTMOD | SPI_CTL0_SWNSS_EN | SPI_CTL0_SWNSS
            | SPI_CTL0_PSC(psc);
  SPI2_CTL0 |= SPI_CTL0_SPIEN;
}

void spi2_set_psc(uint32_t psc)
{
  /* The prescaler must not change mid-transfer: disable, swap, re-enable. */
  SPI2_CTL0 &= ~SPI_CTL0_SPIEN;
  SPI2_CTL0 = (SPI2_CTL0 & ~SPI_CTL0_PSC_MASK) | SPI_CTL0_PSC(psc) | SPI_CTL0_SPIEN;
}

void spi2_cs(bool assert)
{
  gpio_write(SPI2_PORT, SPI2_CS_PIN, !assert);   /* assert = LOW */
}

uint8_t spi2_xfer(uint8_t tx)
{
  /* Wait for the transmit buffer to be empty, then push the byte. Bounded by
     SPI2_XFER_TIMEOUT so a stalled bus can never hang the caller (see note). */
  uint32_t t = SPI2_XFER_TIMEOUT;
  while ((SPI2_STAT & SPI_STAT_TBE) == 0) { if (--t == 0u) { return 0xFFu; } }
  SPI2_DATA = tx;
  /* Wait for the received byte, then read it (clears RBNE). */
  t = SPI2_XFER_TIMEOUT;
  while ((SPI2_STAT & SPI_STAT_RBNE) == 0) { if (--t == 0u) { return 0xFFu; } }
  uint8_t rx = (uint8_t)SPI2_DATA;
  /* Clear a receive-overrun if one latched (read DATA then STAT per UM). */
  if (SPI2_STAT & SPI_STAT_RXORERR) { (void)SPI2_DATA; (void)SPI2_STAT; }
  return rx;
}

void spi2_write(const uint8_t *tx, size_t n)
{
  for (size_t i = 0; i < n; i++) { spi2_xfer(tx[i]); }
}

void spi2_read(uint8_t *rx, size_t n)
{
  for (size_t i = 0; i < n; i++) { rx[i] = spi2_xfer(0xFFu); }
}

void spi2_write_read(const uint8_t *tx, uint8_t *rx, size_t n)
{
  for (size_t i = 0; i < n; i++) { rx[i] = spi2_xfer(tx[i]); }
}