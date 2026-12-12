/*
  syscalls_gd32.c — bare-metal newlib syscall shim for the GD32F103 app.

  newlib's stdio/malloc machinery references _sbrk() to grow the process heap.
  It gets pulled in, for example, by the panel UI's snprintf float formatting
  (features/ui_panel3018 DRO / settings). Bare metal has no OS to service the
  call, so we provide a minimal bump allocator:

    - the heap grows UP from `end` (end of .bss; PROVIDE'd by gd32f103_app.ld);
    - it is bounded by the bottom of the stack reservation (_estack minus the
      linker's _Min_Stack_Size), so it can never collide with the descending
      stack;
    - there is no free() — the only consumer is transient stdio buffering, and a
      free path would just add code (owner size constraint).

  Only linked into images that pull in newlib stdio; -Wl,--gc-sections drops it
  from images that do not (banner / paneltest / etc. never reference _sbrk).

  Part of open-genmitsu. GPLv3.
*/
#include <stddef.h>
#include <stdint.h>
#include <errno.h>

/* Linker-provided (gd32f103_app.ld): `end` = end of .bss (heap start);
   `_estack` = top of RAM (the initial stack pointer). */
extern char end;
extern char _estack;

/* gd32f103_app.ld reserves _Min_Stack_Size (0x800) for the stack at the top of
   RAM; keep that intact so the heap can never reach it. */
#define STACK_RESERVE 0x800u

void *_sbrk(intptr_t incr)
{
  static char *heap = NULL;
  char *prev;
  uint32_t limit;

  if (heap == NULL) {
    heap = &end;
  }
  prev = heap;
  limit = (uint32_t)&_estack - STACK_RESERVE;

  if ((uint32_t)heap + (uint32_t)incr > limit) {
    errno = ENOMEM;
    return (void *)-1;
  }
  heap = (char *)((uint32_t)heap + (uint32_t)incr);
  return (void *)prev;
}