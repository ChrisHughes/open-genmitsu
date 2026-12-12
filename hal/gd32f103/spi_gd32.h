/*
  spi_gd32.h — GD32F103 SPI2 polled master driver (SD-card slot).

  SPI2 (= GD32 "SPI1" @0x40003800, STM32 "SPI2") drives the microSD over the
  shared HC245 panel bus (spec 18 §1.1). Pins come from board_config.h:
    CS = BOARD_SD_CS_PIN (PB1, software GPIO, idle high — NOT PB12; PB12 is the
    LCD's CS), SCK = PB13 (AF), MISO = PB14 (in, PU), MOSI = PB15 (AF). The
    SCK/MISO/MOSI are SPI2's MCU-fixed alternate-function pins (board_config
    mirrors them); CS (PB1) is the board-specific GPIO choice.

  Polled, no IRQ (matches the vendor design — spec 05/17: SD is the app's only
  polled-SPI user). Master mode 0 (CKPL=0/CKPH=0), 8-bit, MSB-first, software
  NSS held high (CS driven by gpio). Two prescaler settings: a slow init clock
  (SD spec: <= 400 kHz during card init) and a faster data-phase clock.

  Part of open-genmitsu. GPLv3.
*/
#ifndef SPI_GD32_H
#define SPI_GD32_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

/* SPI_CTL0 PSC[2:0] encodings (UM §18.5.1): 000 = PCLK/2 ... 111 = PCLK/256.
   SPI2 is on APB1 (PCLK1 = 36 MHz @ 72 MHz sysclk). */
#define SPI_PSC_2    0u   /* 18 MHz   */
#define SPI_PSC_4    1u   /* 9 MHz    */
#define SPI_PSC_8    2u   /* 4.5 MHz  <- data phase */
#define SPI_PSC_16   3u   /* 2.25 MHz */
#define SPI_PSC_32   4u   /* 1.125 MHz*/
#define SPI_PSC_64   5u   /* 562 kHz  */
#define SPI_PSC_128  6u   /* 281 kHz  <- init phase (SD spec <= 400 kHz) */
#define SPI_PSC_256  7u   /* 140 kHz  */

/* Bring up SPI2 as master mode 0 at the given prescaler; configures the SD pins
   (SCK/MISO/MOSI AF + CS GPIO, from board_config.h) and enables the APB1 clock.
   CS (PB1) left HIGH (deselected). */
void spi2_init(uint32_t psc);

/* Switch prescaler on the fly (SPI disabled/re-enabled around the change). */
void spi2_set_psc(uint32_t psc);

/* Chip-select: assert = drive the SD CS (PB1) LOW (card selected), false = HIGH. */
void spi2_cs(bool assert);

/* Full-duplex one byte: writes `tx`, returns the byte clocked in. */
uint8_t spi2_xfer(uint8_t tx);

/* Write `n` bytes (discard rx). */
void spi2_write(const uint8_t *tx, size_t n);

/* Read `n` bytes (writes 0xFF on the wire). */
void spi2_read(uint8_t *rx, size_t n);

/* Full-duplex `n` bytes. */
void spi2_write_read(const uint8_t *tx, uint8_t *rx, size_t n);

#endif /* SPI_GD32_H */