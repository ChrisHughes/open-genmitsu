/*
  sd_run.c — minimal SD job-run engine. See sd_run.h for the contract.
  Part of open-genmitsu. GPLv3.
*/
#include "sd_run.h"
#include <string.h>   /* memset */

/* True for a line that carries no G-code: blank (whitespace only) or a ';'
   comment before any code. Inline comments after code ("G1 X5 ; note") are KEPT
   (the first non-whitespace, non-';' char means real code). grbl would accept
   either, but skipping the empty ones keeps the RX ring + planner quiet. */
static bool is_skippable(const char *line, uint16_t len)
{
  for (uint16_t i = 0; i < len; i++) {
    char c = line[i];
    if (c == ';') { return true; }                          /* comment-only line */
    if (c == ' ' || c == '\t' || c == '\r') { continue; }   /* skip whitespace   */
    return false;                                           /* real code -> keep */
  }
  return true;                                              /* blank -> skip     */
}

/* Extract the next line from the file into r->line (NUL-terminated, any trailing
   '\r' of a CRLF pair stripped). Returns true on a line — including a final
   line with no trailing newline — false at EOF with nothing left. Sets r->eof
   when the file is exhausted and r->read_error if io.read fails. One call assembles
   exactly one line, buffering across SD_RUN_CHUNK refills as needed. */
static bool next_line(sd_run_t *r)
{
  r->line_len = 0;                       /* fresh line on every call */
  for (;;) {
    while (r->chunk_pos < r->chunk_len) {
      char c = (char)r->chunk[r->chunk_pos++];
      if (c == '\n') {
        if (r->line_len > 0 && r->line[r->line_len - 1] == '\r') { r->line_len--; }
        r->line[r->line_len] = '\0';
        return true;
      }
      if (r->line_len < SD_RUN_LINE_MAX - 1) { r->line[r->line_len++] = c; }
      /* else: overflow — keep scanning to the newline, dropping the excess */
    }
    /* chunk exhausted */
    if (r->eof) {
      if (r->line_len > 0) { r->line[r->line_len] = '\0'; return true; }
      return false;
    }
    if (r->io.read == NULL) { r->read_error = true; return false; }
    int n = r->io.read(r->io.user, r->chunk, SD_RUN_CHUNK);
    if (n < 0) { r->read_error = true; return false; }
    if (n == 0) { r->eof = true; r->chunk_len = 0; r->chunk_pos = 0; continue; }
    r->bytes_read += (uint32_t)n;
    r->chunk_len  = (uint32_t)n;
    r->chunk_pos  = 0;
  }
}

void sd_run_init(sd_run_t *r, const sd_run_io_t *io, uint32_t file_size)
{
  if (r == NULL) { return; }
  memset(r, 0, sizeof(*r));
  if (io != NULL) { r->io = *io; }
  r->file_size = file_size;
  r->state     = SD_RUN_IDLE;
}

void sd_run_start(sd_run_t *r)
{
  if (r == NULL || r->state != SD_RUN_IDLE) { return; }
  r->state          = SD_RUN_RUNNING;
  r->start_ms       = (r->io.now_ms != NULL) ? r->io.now_ms(r->io.user) : 0u;
  r->pause_ms       = 0u;
  r->pause_start_ms = 0u;
}

void sd_run_stop(sd_run_t *r)
{
  if (r == NULL) { return; }
  r->stop_req = true;
}

void sd_run_pause(sd_run_t *r)
{
  if (r == NULL || r->state != SD_RUN_RUNNING) { return; }
  r->state          = SD_RUN_PAUSED;
  r->pause_start_ms = (r->io.now_ms != NULL) ? r->io.now_ms(r->io.user) : 0u;
}

void sd_run_resume(sd_run_t *r)
{
  if (r == NULL || r->state != SD_RUN_PAUSED) { return; }
  if (r->io.now_ms != NULL && r->pause_start_ms != 0u) {
    r->pause_ms += (uint32_t)(r->io.now_ms(r->io.user) - r->pause_start_ms);
  }
  r->pause_start_ms = 0u;
  r->state          = SD_RUN_RUNNING;
}

uint32_t sd_run_elapsed_ms(const sd_run_t *r)
{
  if (r == NULL || r->state == SD_RUN_IDLE || r->io.now_ms == NULL) { return 0u; }
  uint32_t now = r->io.now_ms(r->io.user);
  uint32_t paused = r->pause_ms;
  if (r->pause_start_ms != 0u) {                 /* currently paused */
    paused += (uint32_t)(now - r->pause_start_ms);
  }
  return (uint32_t)(now - r->start_ms) - paused;
}

void sd_run_poll(sd_run_t *r)
{
  if (r == NULL) { return; }
  if (r->state != SD_RUN_RUNNING && r->state != SD_RUN_PAUSED) { return; }

  /* External halt (alarm / E-stop) wins — stop feeding, flag the error. Checked
     even while paused so a fault during a pause still surfaces. */
  if (r->io.halt != NULL && r->io.halt(r->io.user)) { r->state = SD_RUN_ERROR; return; }
  if (r->stop_req) { r->state = SD_RUN_STOPPED; return; }

  /* Paused: feeding is suspended (the operator will resume). The elapsed clock
     already excludes paused time (sd_run_elapsed_ms), so just hold here. */
  if (r->state == SD_RUN_PAUSED) { return; }

  for (;;) {
    /* 1) A line is pending (read but the ring had no room): inject it the moment
          there is space for the line + its newline. Never overflow the ring. */
    if (r->has_pending) {
      int free_bytes = (r->io.rx_free != NULL)
                     ? r->io.rx_free(r->io.user) : SD_RUN_LINE_MAX;
      if (free_bytes >= (int)r->line_len + 1) {
        if (r->io.inject != NULL) { r->io.inject(r->io.user, r->line); }
        r->lines_sent++;
        r->has_pending = false;
        continue;                    /* re-check halt/eof, keep feeding */
      }
      break;                         /* ring full — wait for grbl to drain */
    }

    /* 2) Nothing pending and the file is exhausted: done. */
    if (r->eof) { r->state = SD_RUN_DONE; break; }

    /* 3) Read the next non-skippable line into r->line (marked pending). */
    bool got = false;
    while (!r->eof && !r->read_error) {
      if (!next_line(r)) { break; }
      if (!is_skippable(r->line, r->line_len)) { got = true; break; }
    }
    if (r->read_error) { r->state = SD_RUN_ERROR; break; }
    if (!got) { r->state = SD_RUN_DONE; break; }   /* hit EOF while skipping */
    r->has_pending = true;                          /* top of loop injects it */
  }
}

sd_run_state_t sd_run_state(const sd_run_t *r)
{
  return (r != NULL) ? r->state : SD_RUN_IDLE;
}

bool sd_run_active(const sd_run_t *r)
{
  return (r != NULL) && (r->state == SD_RUN_RUNNING);
}

uint32_t sd_run_percent(const sd_run_t *r)
{
  if (r == NULL || r->file_size == 0u) { return 0u; }
  uint32_t p = (r->bytes_read * 100u) / r->file_size;
  return (p > 100u) ? 100u : p;
}

uint32_t sd_run_lines_sent(const sd_run_t *r)
{
  return (r != NULL) ? r->lines_sent : 0u;
}