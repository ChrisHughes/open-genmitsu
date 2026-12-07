/* AVR-compat shim: busy-wait delays. On GD32 these map to systick/timer in the
   hal layer; stubs for the size probe. Part of open-genmitsu. GPLv3. */
#ifndef OPEN_GENMITSU_AVRCOMPAT_DELAY_H
#define OPEN_GENMITSU_AVRCOMPAT_DELAY_H
#define F_CPU 8000000UL
static inline void _delay_us(double us) { (void)us; }
static inline void _delay_ms(double ms) { (void)ms; }
#endif
