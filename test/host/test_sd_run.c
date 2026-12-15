/*
  test_sd_run.c — host tests for the SD job-run engine (features/sd_run).

  The engine is pure (all I/O injected), so this drives it against a RAM "file"
  with mock read / inject / rx_free / halt callbacks — no hardware, no grbl, no
  sd_fat. The rx_free mock simulates the 128-byte RX ring filling as lines are
  injected (g_ring_used), so flow-control hold + drain-resume is genuinely
  exercised, not stubbed.

  Covers: line splitting (LF / CRLF / no-trailing-newline / line longer than one
  chunk), comment + blank skipping with inline comments kept, ring flow control
  (hold when full, resume on drain, one-line-at-a-time), progress, and the state
  machine (RUNNING / DONE / STOPPED / ERROR via stop, halt, read error).

  Part of open-genmitsu. GPLv3.
*/
#include <stdio.h>
#include <string.h>
#include <stdbool.h>
#include "sd_run.h"

static int g_checks, g_failed;
#define CHECK(cond, msg) do { g_checks++; if (!(cond)) { g_failed++; \
    printf("FAIL: %s  (%s:%d)\n", msg, __FILE__, __LINE__); } } while (0)

/* ---- mocks: RAM "file", captured injections, simulated ring + halt ---- */
static uint8_t  g_file[1024];
static uint32_t g_file_len, g_file_pos;
static int      g_read_rc;                 /* <0 forces a read error        */
static char     g_lines[64][SD_RUN_LINE_MAX];
static int      g_nlines;
static int      g_ring_used;               /* simulated bytes sitting in the ring */
static bool     g_halt;

static int mock_read(void *user, uint8_t *buf, uint32_t len)
{
  (void)user;
  if (g_read_rc) { return g_read_rc; }
  if (g_file_pos >= g_file_len) { return 0; }
  uint32_t n = g_file_len - g_file_pos;
  if (n > len) { n = len; }
  memcpy(buf, g_file + g_file_pos, n);
  g_file_pos += n;
  return (int)n;
}
static void mock_inject(void *user, const char *line)
{
  (void)user;
  if (g_nlines < 64) {
    strncpy(g_lines[g_nlines], line, SD_RUN_LINE_MAX - 1);
    g_lines[g_nlines][SD_RUN_LINE_MAX - 1] = '\0';
  }
  g_nlines++;
  g_ring_used += (int)strlen(line) + 1;    /* the line + its newline occupy the ring */
  if (g_ring_used > 128) { g_ring_used = 128; }
}
static int  mock_rx_free(void *user) { (void)user; return 128 - g_ring_used; }
static bool mock_halt(void *user)    { (void)user; return g_halt; }

/* Mock monotonic millisecond clock (advances only when a test says so). */
static uint32_t g_now_ms;
static uint32_t mock_now_ms(void *user) { (void)user; return g_now_ms; }

static const sd_run_io_t g_io = {
  .read = mock_read, .inject = mock_inject,
  .rx_free = mock_rx_free, .halt = mock_halt, .now_ms = mock_now_ms, .user = NULL,
};

static void ring_drain(void) { g_ring_used = 0; }   /* simulate grbl consuming the ring */

/* Load `s` as the "file", reset all mock state, init+start a runner. */
static sd_run_t *run_start(const char *s)
{
  static sd_run_t r;
  g_file_len = (uint32_t)strlen(s);
  memcpy(g_file, s, g_file_len);
  g_file_pos = 0; g_read_rc = 0; g_nlines = 0; g_ring_used = 0; g_halt = false;
  g_now_ms = 1000u;   /* non-zero clock baseline (0 is the "not paused" sentinel) */
  for (int i = 0; i < 64; i++) { g_lines[i][0] = '\0'; }
  sd_run_init(&r, &g_io, g_file_len);
  sd_run_start(&r);
  return &r;
}

/* ---- tests ---- */

static void test_basic(void)
{
  sd_run_t *r = run_start("G1 X1\nG1 Y2\n");
  sd_run_poll(r);
  CHECK(g_nlines == 2, "basic: 2 lines injected");
  CHECK(strcmp(g_lines[0], "G1 X1") == 0, "basic: line 0 content");
  CHECK(strcmp(g_lines[1], "G1 Y2") == 0, "basic: line 1 content");
  CHECK(sd_run_state(r) == SD_RUN_DONE, "basic: DONE");
  CHECK(sd_run_percent(r) == 100, "basic: 100%");
  CHECK(sd_run_lines_sent(r) == 2, "basic: lines_sent=2");
  CHECK(!sd_run_active(r), "basic: not active when done");
}

static void test_skip_comments_blanks(void)
{
  sd_run_t *r = run_start("; header\n\n   \nG1 X1\n\t; indented comment\nG2\n");
  sd_run_poll(r);
  CHECK(g_nlines == 2, "skip: only the 2 code lines injected");
  CHECK(strcmp(g_lines[0], "G1 X1") == 0, "skip: line 0");
  CHECK(strcmp(g_lines[1], "G2") == 0, "skip: line 1");
}

static void test_inline_comment_kept(void)
{
  sd_run_t *r = run_start("G1 X5 ; move over\n");
  sd_run_poll(r);
  CHECK(g_nlines == 1, "inline: 1 line");
  CHECK(strcmp(g_lines[0], "G1 X5 ; move over") == 0, "inline: comment kept with code");
}

static void test_crlf(void)
{
  sd_run_t *r = run_start("G1 X1\r\nG2\r\n");
  sd_run_poll(r);
  CHECK(g_nlines == 2, "crlf: 2 lines");
  CHECK(strcmp(g_lines[0], "G1 X1") == 0, "crlf: CR stripped from line 0");
  CHECK(strcmp(g_lines[1], "G2") == 0, "crlf: CR stripped from line 1");
}

static void test_no_trailing_newline(void)
{
  sd_run_t *r = run_start("G1 X1\nG1 Y2");
  sd_run_poll(r);
  CHECK(g_nlines == 2, "nonl: 2 lines");
  CHECK(strcmp(g_lines[1], "G1 Y2") == 0, "nonl: final line (no NL) injected");
  CHECK(sd_run_state(r) == SD_RUN_DONE, "nonl: DONE");
}

static void test_long_line_across_chunks(void)
{
  /* 100-char line spans two SD_RUN_CHUNK(64) refills; must assemble intact. */
  char prog[160];
  prog[0] = '\0';
  for (int i = 0; i < 100; i++) { strcat(prog, "A"); }
  strcat(prog, "\nG2\n");
  sd_run_t *r = run_start(prog);
  sd_run_poll(r);
  CHECK(g_nlines == 2, "long: 2 lines");
  CHECK(strlen(g_lines[0]) == 100, "long: 100-char line assembled");
  int allA = 1;
  for (int i = 0; i < 100; i++) { if (g_lines[0][i] != 'A') { allA = 0; break; } }
  CHECK(allA, "long: all chars intact");
  CHECK(strcmp(g_lines[1], "G2") == 0, "long: following line");
}

static void test_flow_control_hold_and_resume(void)
{
  sd_run_t *r = run_start("G1 X1\nG1 Y2\n");
  g_ring_used = 128;                 /* ring full -> nothing fits */
  sd_run_poll(r);
  CHECK(g_nlines == 0, "flow: nothing injected when ring full");
  CHECK(sd_run_state(r) == SD_RUN_RUNNING, "flow: still RUNNING (line held)");
  ring_drain();                      /* grbl consumes the ring */
  sd_run_poll(r);
  CHECK(g_nlines == 2, "flow: both lines injected after drain");
  CHECK(strcmp(g_lines[0], "G1 X1") == 0, "flow: line 0");
  CHECK(strcmp(g_lines[1], "G1 Y2") == 0, "flow: line 1");
  CHECK(sd_run_state(r) == SD_RUN_DONE, "flow: DONE");
}

static void test_flow_control_one_line_at_a_time(void)
{
  /* Leave room for exactly one 5-char line; the second must hold until drained. */
  sd_run_t *r = run_start("G1 X1\nG1 Y2\n");
  g_ring_used = 128 - 6;             /* 6 free: "G1 X1"+NL fits, then full */
  sd_run_poll(r);
  CHECK(g_nlines == 1, "flow1: only the first line fit");
  CHECK(strcmp(g_lines[0], "G1 X1") == 0, "flow1: first line");
  CHECK(sd_run_state(r) == SD_RUN_RUNNING, "flow1: held (ring full)");
  ring_drain();
  sd_run_poll(r);
  CHECK(g_nlines == 2, "flow1: second line after drain");
  CHECK(sd_run_state(r) == SD_RUN_DONE, "flow1: DONE");
}

static void test_stop(void)
{
  sd_run_t *r = run_start("G1 X1\nG1 Y2\n");
  g_ring_used = 128;                 /* hold the first line */
  sd_run_poll(r);
  CHECK(sd_run_state(r) == SD_RUN_RUNNING, "stop: running while held");
  sd_run_stop(r);
  sd_run_poll(r);
  CHECK(sd_run_state(r) == SD_RUN_STOPPED, "stop: STOPPED");
  CHECK(g_nlines == 0, "stop: nothing injected after stop");
}

static void test_halt_alarm(void)
{
  sd_run_t *r = run_start("G1 X1\n");
  g_halt = true;
  sd_run_poll(r);
  CHECK(sd_run_state(r) == SD_RUN_ERROR, "halt: ERROR on alarm/E-stop");
  CHECK(g_nlines == 0, "halt: nothing injected");
}

static void test_read_error(void)
{
  sd_run_t *r = run_start("G1 X1\n");
  g_read_rc = -1;
  sd_run_poll(r);
  CHECK(sd_run_state(r) == SD_RUN_ERROR, "readerr: ERROR");
}

static void test_idle_noop(void)
{
  sd_run_t r;
  run_start("G1 X1\n");              /* resets mocks */
  sd_run_init(&r, &g_io, 0);
  CHECK(sd_run_state(&r) == SD_RUN_IDLE, "idle: starts IDLE");
  sd_run_poll(&r);                   /* polling an idle runner is a no-op */
  CHECK(sd_run_state(&r) == SD_RUN_IDLE, "idle: poll does not start it");
  CHECK(sd_run_percent(&r) == 0, "idle: 0%");
  sd_run_start(&r);
  CHECK(sd_run_state(&r) == SD_RUN_RUNNING, "idle: start -> RUNNING");
  sd_run_start(&r);                  /* second start is a no-op */
  CHECK(sd_run_state(&r) == SD_RUN_RUNNING, "idle: re-start no-op");
}

static void test_pause_resume(void)
{
  /* Ring held full so the first line stays pending; pause/resume the job. */
  sd_run_t *r = run_start("G1 X1\nG1 Y2\n");
  g_ring_used = 128;                 /* nothing fits -> first line held */
  sd_run_poll(r);
  CHECK(sd_run_state(r) == SD_RUN_RUNNING, "pause: running while held");
  sd_run_pause(r);
  CHECK(sd_run_state(r) == SD_RUN_PAUSED, "pause: RUNNING -> PAUSED");
  ring_drain();                      /* free the ring — still paused */
  sd_run_poll(r);
  CHECK(g_nlines == 0, "pause: nothing fed while paused");
  CHECK(sd_run_state(r) == SD_RUN_PAUSED, "pause: stays PAUSED after poll");
  sd_run_resume(r);
  CHECK(sd_run_state(r) == SD_RUN_RUNNING, "resume: PAUSED -> RUNNING");
  sd_run_poll(r);
  CHECK(g_nlines == 2, "resume: feeding resumes after resume");
  CHECK(sd_run_state(r) == SD_RUN_DONE, "resume: DONE");
}

static void test_elapsed(void)
{
  sd_run_t *r = run_start("G1 X1\n");
  g_ring_used = 128;                 /* hold the line so we control time cleanly */
  CHECK(sd_run_elapsed_ms(r) == 0u, "elapsed: 0 at start");
  g_now_ms += 5000u;                 /* 5 s of run time */
  CHECK(sd_run_elapsed_ms(r) == 5000u, "elapsed: counts up with the clock");
  sd_run_pause(r);
  g_now_ms += 3000u;                 /* 3 s paused — must NOT count */
  CHECK(sd_run_elapsed_ms(r) == 5000u, "elapsed: frozen while paused");
  sd_run_resume(r);
  g_now_ms += 2000u;                 /* 2 s more running */
  CHECK(sd_run_elapsed_ms(r) == 7000u, "elapsed: resumes counting (5+2, pause excluded)");
}

static void test_pause_halt_still_errors(void)
{
  sd_run_t *r = run_start("G1 X1\n");
  g_ring_used = 128;
  sd_run_pause(r);
  g_halt = true;                     /* E-stop / alarm during a pause */
  sd_run_poll(r);
  CHECK(sd_run_state(r) == SD_RUN_ERROR, "pause-halt: ERROR even while paused");
}

int main(void)
{
  test_basic();
  test_skip_comments_blanks();
  test_inline_comment_kept();
  test_crlf();
  test_no_trailing_newline();
  test_long_line_across_chunks();
  test_flow_control_hold_and_resume();
  test_flow_control_one_line_at_a_time();
  test_stop();
  test_halt_alarm();
  test_read_error();
  test_idle_noop();
  test_pause_resume();
  test_elapsed();
  test_pause_halt_still_errors();
  printf("-- %d/%d checks passed --\n", g_checks - g_failed, g_checks);
  return g_failed ? 1 : 0;
}