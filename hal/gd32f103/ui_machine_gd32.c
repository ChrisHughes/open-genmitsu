/*
  ui_machine_gd32.c — panel UI <-> grbl machine glue (panel milestone).

  Connects the board-agnostic panel UI to the live grbl core WITHOUT
  modifying grbl (unmodified submodule). The whole integration rides two
  port-surface seams added this milestone (see serial_gd32.h):

    1. The serial idle hook. protocol_main_loop() spin-calls serial_read()
       while the RX ring is empty — grbl's own idle spin. serial_read()'s
       empty path calls the registered hook, so the UI gets a cooperative
       clock for free: key scan ~20 ms, UI tick 50 ms, status refresh 100 ms
       (all throttled off the DWT cycle counter — free-running, no ISR, no
       impact on the stepper/serial ISRs).

    2. RX-ring injection. UI-generated G-code lines go through
       serial_inject_line() — the exact path host input takes — so grbl's
       own parser, line handling, and STATE_ALARM lockout apply unchanged
       to panel commands. Realtime intents set the same EXEC flags grbl's
       RX ISR sets for 0x18 / feed-hold / '?'.

  Status feed (inbound): sys.state (via ui_adapter's priority mapping,
  OR'd with the physical E-stop pin), limit/E-stop pins read directly
  (board_init owns their input config), and the DRO positions using grbl's
  report.c WPos formula: WPos = machine - (coord_system + coord_offset
  [+ tool_length_offset on the TLO axis]), steps -> mm via $100-$102.

  Redraw policy: ui_set_status() always marks dirty, so the status snapshot
  is change-detected (memcmp) and only pushed on change — an idle panel
  costs zero LCD traffic; during motion the DRO refreshes at the 100 ms
  status cadence.

  KNOWN LIMITATIONS (documented, deliberate for v1):
    - The hook only runs while protocol_main_loop is spinning on an empty RX
      ring. During a planner-full busy-wait (long G-code program with a full
      buffer) the UI briefly pauses; it resumes when grbl drains. Bounded,
      not a hang.
    - A full-screen redraw takes a few ms of polled SPI2; during that window
      incoming host bytes buffer in the RX ring (ISR-driven). At 115200 the
      128-byte ring holds ~11 ms — ample for panel-era traffic (hostlink
      streaming is v2).
    - spindle_on/rpm + feed in the status snapshot are COMMANDED-state
      tracking (what the panel last injected), not grbl runtime reads; a
      reset (mc_reset) clears the spindle tracker, matching grbl's
      kill-spindle-on-reset behavior. Host-side spindle changes are not
      reflected (v1).
    - UI_RT_RESET maps to mc_reset() — exact host-0x18 parity (it does NOT
      auto-unlock a homing-locked alarm; $H/$X remain the recovery paths,
      per the round-4c safety model).
    - sd_inserted is always false here: the v1 firmware image has no SD
      feature (P3); the uitest harness keeps the real probe.

  SAFETY: this TU never moves the machine; it only feeds grbl's standard
  input paths. Alarm-state motion is dropped three times over:
  ui_emit_action (round 4c), the adapter path, and grbl's own STATE_ALARM
  lock. No motion commands are emitted unless the owner presses the keys.

  Part of open-genmitsu. GPLv3.
*/
#include "grbl.h"            /* sys / sys_position / gc_state / settings / mc_reset / EXEC_* */
#include "serial_gd32.h"     /* serial_set_idle_hook / serial_inject_line */
#include "ui_gd32.h"         /* panel UI binding (keypad + render + action sink) */
#include "ui.h"              /* ui_t / ui_tick / ui_draw / ui_set_status */
#include "ui_adapter.h"      /* action <-> grbl mapping (features/ui_adapter) */
#include "keypad.h"          /* key_id_t (log names) */
#include "gpio_gd32f103.h"   /* read-only pin monitor */
#include "board_config.h"    /* BOARD_* pin map */

/* Compile-time axis-count parity (enum constants are not preprocessor
   macros, so this is a type-level assert, not an #if): grbl's N_AXIS and
   the UI's UI_AXIS_COUNT must match for the per-axis loops below. */
typedef char ui_machine_axis_parity_check[(N_AXIS == UI_AXIS_COUNT) ? 1 : -1];

/* Port-layer primitives (defined in uart_gd32f103.c / system_gd32f103.c —
   no uart header; delay_ms comes from grbl's nuts_bolts.h declaration, the
   same one every other firmware TU uses). */
void uart1_send_byte(char c);
void uart1_send_string(const char *s);

/* ---- DWT cycle-counter timebase ----------------------------------------
   Cortex-M3 core debug block: a free-running 32-bit cycle counter (~59.6 s
   wrap at 72 MHz). No ISR, no peripheral, unaffected by anything grbl
   touches. gd32f103.h defines SysTick but not DWT, so the standard CMSIS
   core addresses are defined here. Unsigned delta arithmetic is wrap-safe
   for any gap < 2^32 cycles (the hook is called far more often than that;
   even a long planner-full busy-wait is orders of magnitude below). */
#define DWT_CYCCNT_REG  (*(volatile uint32_t *)0xE0001004UL)
#define DWT_CTRL_REG    (*(volatile uint32_t *)0xE0001000UL)
#define DEMCR_REG       (*(volatile uint32_t *)0xE000EDFCUL)
#define DEMCR_TRCENA        (1UL << 24)
#define DWT_CTRL_CYCCNTENA  (1UL << 0)

#define CYCLES_PER_MS   (F_CPU / 1000UL)   /* 72000 @ 72 MHz */
#define UI_POLL_MS      20u    /* key scan cadence (responsiveness) */
#define UI_TICK_MS      50u    /* UI heartbeat tick (splash beats — matches uitest) */
#define UI_STATUS_MS    100u   /* status refresh / DRO cadence (bounds redraw cost) */
#define UI_BEAT_MS      1000u  /* serial heartbeat (bench observability) */

/* ---- live UI + status (this TU owns them; the binding renders them) ---- */
static ui_t g_ui;
static ui_status_t g_st;
static ui_status_t g_st_prev;   /* change-detection mirror for ui_set_status */

/* Commanded-state tracking for the status snapshot (see header note). */
static bool     g_spindle_on  = false;
static uint16_t g_spindle_rpm = 0;
static float    g_last_feed   = 0.0f;

/* Edge trackers for the serial log (E-stop / limit transitions). */
static bool    g_estop_last = false;
static uint8_t g_lim_last   = 0;

/* Timebase state (DWT deltas accumulated into whole ms). */
static uint32_t g_last_cyc;
static uint32_t g_cyc_frac;    /* sub-ms cycle remainder */
static uint32_t g_ms;
static uint32_t g_last_poll;
static uint32_t g_last_tick;
static uint32_t g_last_status;
static uint32_t g_last_beat;

/* ---- read-only safety-input monitor (same board facts as the uitest
   harness: E-stop PB2 active-LOW, limits PB6/7/8 active-HIGH, bit0/1/2 =
   X/Y/Z). board_init_io() already configured these as pull-up inputs; this
   only reads IDR. In the full firmware grbl also consumes these pins
   (limits.c / estop EXTI) — the UI reads the same levels for display. */
static bool p_estop_pressed(void)
{
  return !gpio_read((gpio_port_t)BOARD_ESTOP_PORT, BOARD_ESTOP_PIN);
}

static uint8_t p_limit_mask(void)
{
  uint8_t m = 0;
  if (gpio_read((gpio_port_t)BOARD_LIMIT_X_PORT, BOARD_LIMIT_X_PIN)) {
    m |= (uint8_t)(1u << UI_AXIS_X);
  }
  if (gpio_read((gpio_port_t)BOARD_LIMIT_Y_PORT, BOARD_LIMIT_Y_PIN)) {
    m |= (uint8_t)(1u << UI_AXIS_Y);
  }
  if (gpio_read((gpio_port_t)BOARD_LIMIT_Z_PORT, BOARD_LIMIT_Z_PIN)) {
    m |= (uint8_t)(1u << UI_AXIS_Z);
  }
  return m;
}

/* ---- inbound: grbl + pins -> ui_status_t (change-detected push) ---- */
static void refresh_status(void)
{
  ui_adapter_machine_t m;
  m.grbl_state    = sys.state;
  m.estop_pressed = p_estop_pressed();
  m.limit_mask    = p_limit_mask();
  m.sd_inserted   = false; /* v1 firmware: no SD feature (P3); uitest keeps the real probe */
  /* Feed override % (sys.f_override is a float multiplier, 1.0 = 100%). */
  {
    float pct = sys.f_override * 100.0f + 0.5f;
    if (!(pct > 0.0f)) { pct = 0.0f; }    /* NaN/negative guard */
    if (pct > 250.0f) { pct = 250.0f; }   /* uint8 headroom; grbl overrides cap at 200% */
    m.override_pct = (uint8_t)pct;
  }
  m.spindle_on  = g_spindle_on;
  m.spindle_rpm = g_spindle_rpm;
  m.feed_mm_min = g_last_feed;

  for (int i = 0; i < UI_AXIS_COUNT; i++) {
    m.machine_steps[i] = sys_position[i];
    /* WPos offset assembly mirrors grbl report.c (WPos section):
       wco = coord_system + coord_offset [+ tool_length_offset on TLO axis]. */
    m.wco_steps[i] = gc_state.coord_system[i] + gc_state.coord_offset[i]
                   + ((i == TOOL_LENGTH_OFFSET_AXIS) ? gc_state.tool_length_offset : 0.0f);
    m.steps_per_mm[i] = settings.steps_per_mm[i];
  }

  ui_adapter_status_update(&g_st, &m);

  /* Edge-log the safety inputs (bench observability, uitest-style). */
  if (m.estop_pressed != g_estop_last) {
    g_estop_last = m.estop_pressed;
    uart1_send_string(m.estop_pressed ? "[estop] PRESSED\r\n"
                                      : "[estop] released\r\n");
  }
  if (m.limit_mask != g_lim_last) {
    g_lim_last = m.limit_mask;
    uart1_send_string("[lim] mask=");
    /* limit mask is 3 bits (0..7) — single digit. */
    uart1_send_byte((char)('0' + (char)m.limit_mask));
    uart1_send_string("\r\n");
  }

  /* Push only on change: ui_set_status() always marks dirty, and an idle
     panel must cost zero LCD traffic. */
  if (memcmp(&g_st, &g_st_prev, sizeof(g_st)) != 0) {
    g_st_prev = g_st;
    ui_set_status(&g_ui, &g_st);
  }
}

/* ---- the cooperative clock: serial idle hook (throttled) ----
   Called from serial_read()'s empty path — i.e. inside grbl's idle spin.
   Must stay bounded: the heaviest work here is one LCD redraw (a few ms of
   polled SPI2), and only when the snapshot changed. */
static void ui_idle_hook(void *user)
{
  (void)user;

  uint32_t now   = DWT_CYCCNT_REG;
  uint32_t delta = now - g_last_cyc;      /* unsigned: wrap-safe for any gap < 2^32 cyc */
  g_last_cyc = now;
  g_cyc_frac += delta;
  while (g_cyc_frac >= CYCLES_PER_MS) {   /* at most a few iterations per call */
    g_cyc_frac -= CYCLES_PER_MS;
    g_ms++;
  }

  if (g_ms - g_last_poll < UI_POLL_MS) { return; }
  g_last_poll = g_ms;

  ui_gd32_poll_keys(&g_ui);               /* ADC keypad -> events (held-repeat suppressed) */

  if (g_ms - g_last_tick >= UI_TICK_MS) {
    g_last_tick = g_ms;
    ui_tick(&g_ui);                       /* splash beats etc. (never forces a redraw) */
  }

  if (g_ms - g_last_status >= UI_STATUS_MS) {
    g_last_status = g_ms;
    refresh_status();                     /* grbl + pins -> status snapshot (change-detected) */
  }

  if (g_ui.dirty) { ui_draw(&g_ui); }     /* event-driven redraw */

  if (g_ms - g_last_beat >= UI_BEAT_MS) {
    g_last_beat = g_ms;
    /* 1 Hz heartbeat: proves the UI clock is alive; mode + grbl state make
       bench diagnosis trivial (same spirit as the uitest 'alive' line). */
    uart1_send_string("[ui] alive mode=");
    {
      char b[4];
      uint8_t v = (uint8_t)g_ui.mode; uint8_t n = 0;
      do { b[n++] = (char)('0' + (v % 10u)); v = (uint8_t)(v / 10u); } while (v);
      while (n) { uart1_send_byte(b[--n]); }
    }
    uart1_send_string(" st=");
    {
      /* grbl state as two hex digits (low nibble first is fine for a log). */
      static const char hx[] = "0123456789ABCDEF";
      uint8_t v = sys.state;
      uart1_send_byte(hx[(v >> 4) & 0x0F]);
      uart1_send_byte(hx[v & 0x0F]);
    }
    uart1_send_string("\r\n");
  }
}

/* ---- key logger (bench observability; same style as uitest) ---- */
static void on_key(void *user, key_id_t key)
{
  static const char *const names[] = {
    [KEY_BACK] = "BACK", [KEY_SELECT] = "SELECT", [KEY_STEP] = "STEP",
    [KEY_Z_MINUS] = "Z-", [KEY_Z_PLUS] = "Z+", [KEY_X_PLUS] = "X+",
    [KEY_X_MINUS] = "X-", [KEY_Y_MINUS] = "Y-", [KEY_Y_PLUS] = "Y+",
  };
  (void)user;
  uart1_send_string("[key] ");
  /* The logger only fires on new-press edges (never KEY_NONE), but guard the
     index anyway: names[KEY_NONE] is NULL. */
  uart1_send_string((key >= KEY_BACK && key <= KEY_Y_PLUS) ? names[key] : "?");
  uart1_send_string("\r\n");
}

/* ---- action sink: every ui_action_t the UI emits lands here ----
   ui_emit_action() has already dropped motion intents during alarm (round
   4c); the adapter maps the rest to grbl input; the RX-ring path keeps
   grbl's own lockout in force. Everything is logged — the serial trace is
   the bench's window into the panel -> grbl chain. */
static void on_action(void *user, const ui_action_t *a)
{
  (void)user;

  /* Commanded-state tracking for the status snapshot (see header note). */
  if (a->kind == UI_ACTION_SPINDLE) {
    g_spindle_on = a->spindle_on;
    if (a->spindle_on) { g_spindle_rpm = a->spindle_rpm; }
  }
  if (a->kind == UI_ACTION_JOG && a->feed_mm_min > 0.0f) {
    g_last_feed = a->feed_mm_min;
  }

  char line[48];
  switch (ui_adapter_format_action(a, line, sizeof(line))) {

  case UI_ADAPTER_EMIT_LINE:
    uart1_send_string("[act] -> ");
    uart1_send_string(line);
    uart1_send_string("\r\n");
    serial_inject_line(line);             /* RX ring + '\n' — grbl parses it like host input */
    break;

  case UI_ADAPTER_EMIT_REALTIME_RESET:
    /* Host-0x18 parity: mc_reset() kills spindle+coolant and re-inits. */
    uart1_send_string("[act] -> RT reset (mc_reset)\r\n");
    g_spindle_on = false;                 /* matches grbl's kill-spindle-on-reset */
    g_spindle_rpm = 0;
    mc_reset();
    break;

  case UI_ADAPTER_EMIT_REALTIME_FEED_HOLD:
    uart1_send_string("[act] -> RT feed-hold\r\n");
    system_set_exec_state_flag(EXEC_FEED_HOLD);   /* same flag the RX ISR sets */
    break;

  case UI_ADAPTER_EMIT_REALTIME_STATUS:
    uart1_send_string("[act] -> RT status report\r\n");
    system_set_exec_state_flag(EXEC_STATUS_REPORT); /* same flag the RX ISR sets for '?' */
    break;

  case UI_ADAPTER_EMIT_NONE:
  default:
    uart1_send_string("[act] (no grbl mapping)\r\n");
    break;
  }
}

/* ---- bring-up (call once from main; see ui_machine_gd32.h) ---- */
void ui_machine_gd32_start(void)
{
  /* DWT cycle-counter timebase: unlock the trace block, enable CYCCNT. */
  DEMCR_REG |= DEMCR_TRCENA;
  DWT_CTRL_REG |= DWT_CTRL_CYCCNTENA;
  g_last_cyc = DWT_CYCCNT_REG;

  /* Self-check: the counter must advance. If it does not (debug block
     locked on some clones), the UI clock would be dead — say so on serial
     at boot instead of failing silently on the bench. */
  {
    uint32_t c0 = DWT_CYCCNT_REG;
    delay_ms(1);
    if (DWT_CYCCNT_REG == c0) {
      uart1_send_string("[ui] WARN: DWT CYCCNT not running - UI clock dead\r\n");
    }
  }

  ui_gd32_set_key_logger(on_key, NULL);
  ui_gd32_init(&g_ui, on_action, NULL);   /* LCD + keypad up; first screen painted */

  /* Seed the status snapshot once so the first draw has live data (state,
     pins, positions, override). refresh_status pushes + marks dirty. */
  refresh_status();

  /* Arm the cooperative clock: from here on grbl's idle spin drives the UI. */
  serial_set_idle_hook(ui_idle_hook, NULL);

  uart1_send_string("[ui] machine glue up: panel -> grbl adapter (alarm-gated; lines via RX-ring inject)\r\n");
}