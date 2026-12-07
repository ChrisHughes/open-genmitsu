/* AVR-compat shim: watchdog. On GD32 this maps to IWDG in the hal layer.
   Part of open-genmitsu. GPLv3. */
#ifndef OPEN_GENMITSU_AVRCOMPAT_WDT_H
#define OPEN_GENMITSU_AVRCOMPAT_WDT_H
#include <stdint.h>
#define WDT_OFF 0
#define WDT_ENABLE 0
static inline void wdt_enable(uint8_t x)  { (void)x; }
static inline void wdt_disable(void)      { }
static inline void wdt_reset(void)        { }
#endif
