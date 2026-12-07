/* AVR-compat shim: flash is memory-mapped on ARM, so PROGMEM/__flash are
   no-ops (const data lands in .rodata = flash) and pgm_read_* are plain
   dereferences. Part of open-genmitsu. GPLv3. */
#ifndef OPEN_GENMITSU_AVRCOMPAT_PGMSCPACE_H
#define OPEN_GENMITSU_AVRCOMPAT_PGMSCPACE_H
#include <stdint.h>
#include <string.h>
#include <stdio.h>
#define PROGMEM
/* AVR-GCC PROGMEM storage-class keyword; no-op on ARM. */
#define __flash
#define PGM_P const char *
#define PSTR(s) (s)
#define F(a) (a)
#define pgm_read_byte(addr)       (*(const unsigned char  *)(addr))
#define pgm_read_byte_near(addr)  (*(const unsigned char  *)(addr))
#define pgm_read_word(addr)       (*(const unsigned short *)(addr))
#define pgm_read_word_near(addr)  (*(const unsigned short *)(addr))
#define pgm_read_dword(addr)      (*(const unsigned long  *)(addr))
#define pgm_read_dword_near(addr) (*(const unsigned long  *)(addr))
#define strcpy_P  strcpy
#define strncpy_P strncpy
#define strlen_P  strlen
#define strcmp_P  strcmp
#define strncmp_P strncmp
#define snprintf_P snprintf
#endif
