/*
  sd_run.h — minimal SD job-run engine (M5 "run from the panel" core).

  PURE + host-testable: no registers, no grbl, no board deps. Every I/O
  operation is injected (sd_run_io_t), so the whole engine runs on the host
  against a RAM "file" (test/host/test_sd_run.c) and on target against sd_fat +
  the serial RX ring (hal/gd32f103 glue) — the same discipline as drivers/sd_fat
  and features/motion_gate.

  Job: take an open G-code file (via an injected sequential read), split it into
  lines, and feed them into grbl's RX ring (via an injected inject callback —
  the same serial_inject_line host input takes), with flow control so the
  128-byte ring can never overflow. Tracks progress (bytes/lines) + a state
  (RUNNING / DONE / STOPPED / ERROR) for the panel run screen.

  Deliberately minimal (M5 increment 1, owner 2026-12-14):
    - No pause/resume — stop only. Resume is a later increment.
    - No subdirectory / LFN traversal (that is the sd_fat boundary: root + 8.3).
    - Blank and ';' comment-only lines are SKIPPED (never meaningful G-code);
      inline comments after code are KEPT (grbl parses them).
    - Lines longer than SD_RUN_LINE_MAX-1 chars are truncated. Real G-code lines
      are far shorter, and grbl's own RX ring is 128 bytes, so this bound keeps a
      single injected line from ever overflowing the ring on its own.

  SAFETY: this TU never moves the machine. It only hands completed lines to the
  injected inject callback (the glue wires that to grbl's standard RX-ring input,
  so grbl's parser + STATE_ALARM lockout apply unchanged). The injected `halt`
  predicate (alarm / E-stop / stop) stops feeding immediately.

  Part of open-genmitsu. GPLv3.
*/
#ifndef SD_RUN_H
#define SD_RUN_H

#include <stdint.h>
#include <stdbool.h>

#define SD_RUN_LINE_MAX 128   /* max G-code line bytes incl. NUL — matches grbl's 128-byte RX ring */
#define SD_RUN_CHUNK    64    /* bytes pulled per io.read call (line assembly buffers across these) */

typedef enum {
  SD_RUN_IDLE = 0,    /* not started                                        */
  SD_RUN_RUNNING,     /* feeding lines into the ring                        */
  SD_RUN_PAUSED,      /* operator pause — feeding suspended, resume to go    */
  SD_RUN_DONE,        /* EOF reached; every line injected                   */
  SD_RUN_STOPPED,     /* operator stop requested                            */
  SD_RUN_ERROR        /* read error, or external halt (alarm / E-stop)      */
} sd_run_state_t;

/* Injected I/O. The glue wires these to the machine:
     read    <- sdfat_read          (sequential over the open file)
     inject  <- serial_inject_line  (grbl RX ring — the host-input path)
     rx_free <- serial_get_rx_buffer_available (flow control)
     halt    <- alarm / E-stop / stop predicate (true => stop feeding now)
     now_ms  <- a monotonic millisecond clock (elapsed-time display)
   `read` is required; the rest may be NULL (safe defaults in sd_run.c). */
typedef struct {
  int  (*read)(void *user, uint8_t *buf, uint32_t len);
  void (*inject)(void *user, const char *line);
  int  (*rx_free)(void *user);
  bool (*halt)(void *user);
  uint32_t (*now_ms)(void *user);
  void *user;
} sd_run_io_t;

typedef struct {
  sd_run_io_t    io;
  uint32_t       file_size;    /* total bytes (progress denominator)        */
  uint32_t       bytes_read;   /* bytes consumed from the file = file offset */
  uint32_t       lines_sent;   /* lines injected so far                     */
  sd_run_state_t state;
  bool           stop_req;     /* sd_run_stop() called                      */
  bool           read_error;   /* io.read returned < 0                      */
  bool           eof;          /* file fully consumed                       */
  bool           has_pending;  /* a line is read but not yet injected (ring full) */
  uint32_t       start_ms;     /* monotonic ms at start (elapsed baseline)  */
  uint32_t       pause_ms;     /* accumulated paused-out time (ms)          */
  uint32_t       pause_start_ms; /* ms when the current pause began (0 = not paused) */
  char           line[SD_RUN_LINE_MAX];
  uint16_t       line_len;
  uint8_t        chunk[SD_RUN_CHUNK];
  uint32_t       chunk_pos;
  uint32_t       chunk_len;
} sd_run_t;

/* Init a runner for an open file of `file_size` bytes. State = IDLE. */
void sd_run_init(sd_run_t *r, const sd_run_io_t *io, uint32_t file_size);

/* Start feeding (IDLE -> RUNNING). No-op in any other state. */
void sd_run_start(sd_run_t *r);

/* Request a stop; the runner transitions to STOPPED on the next poll. */
void sd_run_stop(sd_run_t *r);

/* Suspend / resume feeding (RUNNING <-> PAUSED). Feeding is suspended while
   paused; the elapsed clock excludes paused time. No-op in other states. */
void sd_run_pause(sd_run_t *r);
void sd_run_resume(sd_run_t *r);

/* Milliseconds of active (non-paused) run time since start. 0 before start /
   when no clock is injected. Call while polling for a live "counts up" readout. */
uint32_t sd_run_elapsed_ms(const sd_run_t *r);

/* Advance the job: feed as many lines as flow control allows. Call periodically
   (the glue drives this from the UI idle hook). Inspect sd_run_state() after. */
void sd_run_poll(sd_run_t *r);

sd_run_state_t sd_run_state(const sd_run_t *r);
bool           sd_run_active(const sd_run_t *r);    /* true while RUNNING     */
uint32_t       sd_run_percent(const sd_run_t *r);   /* 0..100, file consumed  */
uint32_t       sd_run_lines_sent(const sd_run_t *r);

#endif /* SD_RUN_H */