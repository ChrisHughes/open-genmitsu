/* AVR-compat shim: grbl's grbl.h includes <avr/io.h> for AVR register access.
   On GD32 the port surface (hal/gd32f103) provides register access; for the
   host/core size probe this is a stub. Part of open-genmitsu. GPLv3. */
#ifndef OPEN_GENMITSU_AVRCOMPAT_IO_H
#define OPEN_GENMITSU_AVRCOMPAT_IO_H
#include <stdint.h>
#endif
