/*
  adc_gd32.h — GD32F103 polled ADC0 read for the offline-panel keypad.

  The panel keys are an analog resistive divider on PB0 (spec 18 §1.1, owner
  trace); PB0 = ADC01_IN8 (GD32F103 datasheet), so the keys read on ADC0 channel
  8. This mirrors the vendor's own choice: spec 17 §1's unresolved 0x40012400
  peripheral is GD32 ADC0 (UM §11.7), and its init touched GPIOB — i.e. the
  vendor scanned these keys on this same ADC0/PB0 path.

  Part of open-genmitsu. GPLv3.
*/
#ifndef ADC_GD32_H
#define ADC_GD32_H

#include <stdint.h>

/* Enable the ADC0 clock, set the ADC prescaler, put PB0 in analog mode, and run
   the UM §11.4.1 foreground calibration + single-conversion setup for the key
   channel. Call once at boot (after the system clock is up). */
void adc_gd32_key_init(void);

/* One-shot polled conversion of the key channel; returns the 12-bit result
   (0..4095). No interrupt (matches the polled vendor design). Safe to call
   repeatedly to scan the keys. */
uint32_t adc_gd32_key_read(void);

#endif /* ADC_GD32_H */