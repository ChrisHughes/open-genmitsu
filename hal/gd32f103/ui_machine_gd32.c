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
    - A FULL-screen redraw costs ~80-100 ms of polled SPI2 (spec 19 §10a — the
      old "few ms" note understated it: the JOG body fill alone is ~65 ms).
      During that window incoming host bytes buffer in the RX ring (ISR-driven);
      at 115200 the 128-byte ring holds ~11 ms. The dirty-rect DRO fast path
      (ui_panel3018 p_draw, spec 19 §10b-1) keeps the common motion case to a
      ~1-3 ms axis-field repaint, so jogging never saturates the hook; full
      repaints are mode-change / setup-only and rare.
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
#include "motion_gate.h"     /* motion-permission gate (features/motion_gate) */
#include "keypad.h"          /* key_id_t (log names) */
#include "gpio_gd32f103.h"   /* read-only pin monitor */
#include "board_config.h"    /* BOARD_* pin map */
#include "mpg_gd32.h"        /* MPG pendant: wheel counter + selection dials */
#include "air_assist_gd32.h" /* PA11 air-assist / relay refresh (idle safety net) */
#include "sd_gd32.h"         /* SD / SDHC card over SPI2 (read-only) — M5 SD-run */
#include "sd_fat.h"          /* read-only FAT12/16/32 (mount + root + linear read) */
#include "sd_run.h"          /* minimal SD job-run engine (features/sd_run) */
#include "ui_panel3018.h"    /* UI_PANEL_SD_MAX + ui_panel3018_set_files (file browser) */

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

/* Shared hex digit table for the serial logs (state / alarm flags). */
static const char k_hex[] = "0123456789ABCDEF";

#if BOARD_KEY_BEEP
/* Key-press audio beep (defined after ui_idle_hook; forward-declared here —
   ui_idle_hook services the pulse, on_key triggers it). */
static void beep_trigger(void);
static void beep_service(void);
#endif

/* ---- live UI + status (this TU owns them; the binding renders them) ---- */
static ui_t g_ui;
/* Motion-permission gate (features/motion_gate): the MPG's direct emit path.
   The panel's keys still ride ui_emit_action, which applies the SAME
   motion_gate_allows predicate — single source of truth, so the two paths can
   never diverge. refresh_status() keeps g_gate.alarm in lockstep with the
   alarm shown to the operator. */
static motion_gate_t g_gate;
static ui_status_t g_st;
static ui_status_t g_st_prev;   /* change-detection mirror for ui_set_status */

/* Commanded-state tracking for the status snapshot (see header note). */
static bool     g_spindle_on  = false;
static uint16_t g_spindle_rpm = 0;
static float    g_last_feed   = 0.0f;

/* Homed tracking (best-effort, v1): grbl exposes no "homed" flag, so the glue
   watches the homing cycle — a STATE_HOMING edge latches g_homing_seen; when
   the state leaves HOMING without ALARM, the cycle completed and g_homed
   latches. A reset mid-homing is indistinguishable from a completed cycle
   here; harmless in v1 because the Start-Project hub tile also needs
   sd_inserted (always false in v1), so g_homed never changes what the hub
   shows today. Refine with the P3 SD/homing parity. */
static bool g_homed       = false;
static bool g_homing_seen = false;

/* Edge trackers for the serial log (E-stop / limit / probe transitions). */
static bool    g_estop_last = false;
static uint8_t g_lim_last   = 0;
static bool    g_probe_last = false;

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

/* Probe input level (board: PB3) — raw read for the boot diagnostic only.
   grbl's probe_state_monitor() owns the runtime probe read during G38.x. This
   board's probe is an inverted NC opto (rests LOW=0, actuates HIGH=1; bench
   2026-12-07), so PB3=1 at rest means the input is open/disconnected. */
static bool p_probe_level(void)
{
  return gpio_read((gpio_port_t)BOARD_PROBE_PORT, BOARD_PROBE_PIN);
}
/* ================= SD-run (M5 increment 1, owner 2026-12-14) =================
   The SD job-run path: mount a card, enumerate its root into the panel's file
   browser, and feed a chosen G-code file into grbl's RX ring (the same
   host-input path the panel keys use — serial_inject_line), with flow control.
   features/sd_run is PURE (all I/O injected); this TU supplies the machine
   callbacks (sd_gd32 + sd_fat + the serial RX ring + the alarm predicate).

   SAFETY: the run engine never moves the machine — it only injects completed
   lines. grbl's parser + STATE_ALARM lockout apply unchanged. The injected halt
   predicate (grbl alarm OR physical E-stop) stops feeding immediately, and the
   panel's browser already refuses to START a job while an alarm is up.

   RAM (20 KB budget): the file list is UI_PANEL_SD_MAX x 12 B (~96 B); the
   runner's buffers (~224 B) are transient; sd_fat_t (~48 B) persists. */
#define SD_NAME_MAX      12            /* 8.3 name + NUL (matches the panel browser) */

static sdfat_t       g_fs;             /* mounted FAT volume (persist after mount)  */
static int           g_sd_mounted;     /* 1 = mounted + enumerated                   */
static char          g_sd_names[UI_PANEL_SD_MAX][SD_NAME_MAX]; /* root file list     */
static uint8_t       g_sd_count;
static sdfat_file_t  g_fh;             /* the open job file (valid while running)    */
static sd_run_t      g_run;            /* the job-run engine                         */
static bool          g_run_active;     /* a job is feeding (RUNNING/PAUSED)          */
static uint32_t      g_sd_file_size;   /* selected/running file size (status field)  */
static char          g_sd_sel_name[SD_NAME_MAX]; /* selected file name (for CONFIRM) */
static float         g_sd_start_pos[3];/* machine coords captured at job start       */
static uint32_t      g_sd_last_elapsed;/* last elapsed_s published (change detection)*/
static bool          g_sd_done_seen;   /* DONE edge already routed to the DONE screen*/
static bool          g_sd_error_seen;  /* ERROR edge already routed (stop -> browser)*/

/* SD MOUNT WATCHDOG (boot-lockup fix, owner bench 2026-12-14). A DWT cycle
   deadline, armed ONLY for the duration of sd_mount_and_list()'s FAT phase.
   sd_disk_read() is the single I/O chokepoint for the whole mount + root
   enumeration, so checking the deadline there bounds the ENTIRE mount no matter
   which loop is walking: a corrupt/circular FAT32 cluster chain (sdfat_walk_root
   has no cycle guard), a wedged card, anything. On expiry sd_disk_read() returns
   an error, fat_get() then yields 0xFFFFFFFF, fat_is_end() is true, and every
   read-driven walk exits cleanly. 0 = inactive (job file reads are NOT bounded
   by this). Wrap-safe via signed difference. The boot must never be able to hang
   on a removable card. */
static volatile uint32_t g_mount_deadline_cyc;
#define SD_MOUNT_DEADLINE_MS  2000u   /* legit mount ~100 ms; 20x headroom */

/* Deferred boot SD mount (owner bench 2026-12-14: card-present boot lockup).
   The inline sd_mount_and_list() ran BEFORE grbl's reset loop, so any fault or
   stall in the card-only FAT path froze the MCU with the splash up and no serial
   (Default_Handler is a silent `b .`). Setting this flag lets the boot return,
   the reset loop + idle hook come alive, and the idle hook run the mount ONCE on
   its first poll — the panel is live regardless of the card. */
static bool g_sd_mount_pending;

/* sd_fat disk-read callback: read `count` consecutive 512-B sectors via sd_gd32. */
static int sd_disk_read(uint32_t sector, uint8_t *buf, uint32_t count)
{
  /* Mount-watchdog chokepoint: while a mount deadline is armed, abort the read
     once it expires so a non-terminating FAT walk (circular cluster chain, etc.)
     can never hang the boot. Inactive (0) during normal job file reads. */
  if (g_mount_deadline_cyc != 0u &&
      (int32_t)(DWT_CYCCNT_REG - g_mount_deadline_cyc) >= 0) {
    return SD_ERR_CMD;
  }
  return sd_read_blocks(sector, buf, count);
}

/* ---- Hard-fault observability (owner bench 2026-12-14: card-present boot
   lockup, totally silent). The startup's weak HardFault_Handler aliases
   Default_Handler — a `b .` infinite loop — so ANY fault looked like a dead
   panel: no serial, no buttons, the mount watchdog irrelevant. This strong
   override (the same weak-alias pattern the stepper/USART/EXTI ISRs use) prints
   the ARMv7-M fault-status registers + the stacked PC/LR over the polled
   (fault-safe) UART, then halts. CFSR decodes the fault type (instruction/place
   bus error, usage, mem-manage); BFAR is the faulting data address; PC is the
   faulting instruction — one bench capture pinpoints a bad access. ---- */
#define SCB_CFSR  (*(volatile uint32_t *)0xE000ED28UL)  /* Config Fault Status   */
#define SCB_HFSR  (*(volatile uint32_t *)0xE000ED2CUL)  /* Hard Fault Status      */
#define SCB_MMAR  (*(volatile uint32_t *)0xE000ED34UL)  /* Mem Manage Addr Reg    */
#define SCB_BFAR  (*(volatile uint32_t *)0xE000ED38UL)  /* Bus Fault Addr Reg     */

static void fault_put_hex32(uint32_t v)
{
  for (int i = 7; i >= 0; i--) {
    uart1_send_byte(k_hex[(v >> (uint32_t)(i * 4)) & 0xFu]);
  }
}

/* Stacked exception frame layout: R0,R1,R2,R3,R12,LR,PC,xPSR -> PC = frame[6]. */
__attribute__((used))
static void hard_fault_report(const uint32_t *frame)
{
  uart1_send_string("\r\n[FAULT] HARDFAULT\r\n");
  uart1_send_string(" CFSR="); fault_put_hex32(SCB_CFSR);
  uart1_send_string(" HFSR="); fault_put_hex32(SCB_HFSR);
  uart1_send_string(" BFAR="); fault_put_hex32(SCB_BFAR);
  uart1_send_string(" MMAR="); fault_put_hex32(SCB_MMAR);
  uart1_send_string("\r\n PC="); fault_put_hex32(frame ? frame[6] : 0u);
  uart1_send_string(" LR=");  fault_put_hex32(frame ? frame[5] : 0u);
  uart1_send_string("\r\n[FAULT] halted\r\n");
  while (1) { __asm volatile ("wfi"); }
}

__attribute__((naked)) void HardFault_Handler(void)
{
  /* EXC_RETURN bit2: 0 -> fault frame on MSP (thread mode), 1 -> on PSP. */
  __asm volatile (
    "tst   lr, #4\n"
    "ite   eq\n"
    "mrseq r0, msp\n"
    "mrsne r0, psp\n"
    "b     hard_fault_report\n"
  );
}

/* Decimal printer for the [sd] geometry markers (newlib-nano has no %u). */
static void sd_send_u32(uint32_t v)
{
  char b[10];
  uint8_t n = 0;
  if (v == 0u) { uart1_send_byte('0'); return; }
  while (v != 0u && n < (uint8_t)sizeof(b)) { b[n++] = (char)('0' + (v % 10u)); v /= 10u; }
  while (n != 0u) { uart1_send_byte(b[--n]); }
}

/* sd_run engine callbacks (features/sd_run injects these). */
static int  sd_run_read_cb(void *user, uint8_t *buf, uint32_t len)
{ (void)user; return sdfat_read(&g_fs, &g_fh, buf, len); }
static void sd_run_inject_cb(void *user, const char *line)
{ (void)user; serial_inject_line(line); }
static int  sd_run_rxfree_cb(void *user)
{ (void)user; return (int)serial_get_rx_buffer_available(); }
static bool sd_run_halt_cb(void *user)
{ (void)user; return (g_st.alarm || p_estop_pressed()); }

/* Monotonic ms clock for the run engine's elapsed time. The DWT cycle counter
   (already running for the UI timebase) is the cheapest monotonic source:
   ms = cycles / (CPU_MHz * 1000). Core runs at 72 MHz (SystemInit HSE->PLL). */
static uint32_t sd_now_ms_cb(void *user)
{
  (void)user;
  return (uint32_t)(DWT_CYCCNT_REG / 72000u);
}

/* Machine position in mm (report.c formula: steps / steps_per_mm), for the
   CONFIRM "starting coordinates" + RUN "current coordinates" readouts. */
static void sd_machine_pos_mm(float out[3])
{
  for (int i = 0; i < 3; i++) {
    float spm = settings.steps_per_mm[i];
    out[i] = (spm > 0.0f) ? ((float)sys_position[i] / spm) : 0.0f;
  }
}

/* Root-dir enumeration callback: copy each visible file's 8.3 name into the list. */
static int sd_enum_cb(const char *name, uint32_t size, void *user)
{
  (void)size; (void)user;
  if (g_sd_count >= UI_PANEL_SD_MAX) { return 0; }   /* list full; keep scanning */
  strncpy(g_sd_names[g_sd_count], name, SD_NAME_MAX - 1);
  g_sd_names[g_sd_count][SD_NAME_MAX - 1] = '\0';
  g_sd_count++;
  return 0;                                          /* keep enumerating */
}

/* Mount the card + enumerate its root into the panel browser. Returns true on
   success. Called once at boot (best-effort) and re-runs on a hot-plug insert. */
static bool sd_mount_and_list(void)
{
  g_sd_mounted = 0;
  g_sd_count   = 0;
  uart1_send_string("[sd] mount begin\r\n");
  if (sd_init() != SD_ERR_NONE) {
    uart1_send_string("[sd] no card (init failed)\r\n");
    return false;
  }
  /* Arm the mount watchdog for the FAT phase only (sd_init is bounded by its own
     response budgets + the spi2_xfer timeout). sd_disk_read() checks this
     deadline, so mount + root enumeration cannot hang the boot even on a
     corrupt/circular FAT or a wedged card. */
  g_mount_deadline_cyc = DWT_CYCCNT_REG + (SD_MOUNT_DEADLINE_MS * CYCLES_PER_MS);
  uart1_send_string("[sd] fat mount begin\r\n");
  bool ok = true;
  if (sdfat_mount(&g_fs, sd_disk_read) != 0) {
    uart1_send_string("[sd] card present but no FAT (mount failed)\r\n");
    ok = false;
  } else {
    /* Geometry markers: if the root walk still misbehaves, these show the parsed
       BPB (FAT type, root cluster, sectors/cluster, sector size) so a capture
       distinguishes a bogus-FAT walk from a driver fault. */
    uart1_send_string("[sd] fat ok: type="); sd_send_u32(g_fs.fat_type);
    uart1_send_string(" root=");            sd_send_u32(g_fs.root_cluster);
    uart1_send_string(" spc=");             sd_send_u32(g_fs.sectors_per_cluster);
    uart1_send_string(" ss=");              sd_send_u32(g_fs.sector_size);
    uart1_send_string("\r\n[sd] root list begin\r\n");
    if (sdfat_list_root(&g_fs, sd_enum_cb, NULL) != 0) {
      uart1_send_string("[sd] root enumeration failed\r\n");
      ok = false;
    }
  }
  g_mount_deadline_cyc = 0;   /* disarm the watchdog (job reads are unbounded) */
  if (!ok) { return false; }
  g_sd_mounted = 1;
  /* set_files() takes an array of string POINTERS, but g_sd_names is a 2-D char
     array (inline 8.3 storage filled by sd_enum_cb), NOT an array of pointers.
     Casting it to (const char *const *) made names[i] read 4 bytes of filename
     TEXT as an address, which strncpy then dereferenced -> hard fault (owner bench
     2026-12-15, card inserted: BFAR=0x4D4E4547 = "GENM", the first name's bytes).
     Build the pointer array explicitly so names[i] is a real &g_sd_names[i]. */
  {
    const char *name_ptrs[UI_PANEL_SD_MAX];
    uint8_t n = g_sd_count;
    if (n > UI_PANEL_SD_MAX) { n = UI_PANEL_SD_MAX; }
    for (uint8_t i = 0; i < n; i++) { name_ptrs[i] = g_sd_names[i]; }
    ui_panel3018_set_files(&g_ui, name_ptrs, n);
  }
  uart1_send_string("[sd] mounted, ");
  {
    char b[4]; uint8_t v = g_sd_count; uint8_t n = 0;
    do { b[n++] = (char)('0' + (v % 10u)); v = (uint8_t)(v / 10u); } while (v);
    while (n) { uart1_send_byte(b[--n]); }
  }
  uart1_send_string(" files\r\n");
  return true;
}

/* Open + start a job (UI_ACTION_SD_START / SD_REPEAT). Captures the file size
   (RUN/CONFIRM screens) + the machine's starting coordinates (CONFIRM readout)
   and wires the DWT clock for the elapsed-time counter. */
static void sd_open_start(const char *name)
{
  if (!g_sd_mounted || name == NULL) {
    uart1_send_string("[sd] open refused (not mounted)\r\n");
    return;
  }
  if (sdfat_open(&g_fs, name, &g_fh) != 0) {
    uart1_send_string("[sd] open failed (not found)\r\n");
    return;
  }
  sd_run_io_t io = {
    .read = sd_run_read_cb, .inject = sd_run_inject_cb,
    .rx_free = sd_run_rxfree_cb, .halt = sd_run_halt_cb,
    .now_ms = sd_now_ms_cb, .user = NULL,
  };
  sd_run_init(&g_run, &io, g_fh.size);
  sd_run_start(&g_run);
  g_run_active   = true;
  g_sd_file_size = g_fh.size;
  g_sd_done_seen = false;
  g_sd_error_seen = false;
  sd_machine_pos_mm(g_sd_start_pos);   /* starting coordinates (CONFIRM) */
  strncpy(g_sd_sel_name, name, SD_NAME_MAX - 1);
  g_sd_sel_name[SD_NAME_MAX - 1] = '\0';
  uart1_send_string("[sd] run: ");
  uart1_send_string(name);
  uart1_send_string(" (");
  {
    char b[8]; uint32_t v = g_fh.size; uint8_t n = 0;
    do { b[n++] = (char)('0' + (v % 10u)); v = (uint8_t)(v / 10u); } while (v);
    while (n) { uart1_send_byte(b[--n]); }
  }
  uart1_send_string(" bytes)\r\n");
}

/* Stop the running job (UI_ACTION_SD_STOP). */
static void sd_stop_req(void)
{
  if (g_run_active) { sd_run_stop(&g_run); }
}

/* Advance the job + publish progress. Called from the idle hook; when the job
   finishes (DONE/STOPPED/ERROR) the active flag clears and the state is logged
   once. refresh_status reads g_run for the progress fields. */
static void sd_run_service(void)
{
  if (!g_run_active) { return; }
  sd_run_poll(&g_run);
  sd_run_state_t st = sd_run_state(&g_run);
  /* PAUSED keeps the job active (the operator may resume); only a terminal
     state (DONE / STOPPED / ERROR) ends it. */
  if (st != SD_RUN_RUNNING && st != SD_RUN_PAUSED) {
    g_run_active = false;
    uart1_send_string("[sd] run ended: ");
    uart1_send_string(st == SD_RUN_DONE    ? "done"   :
                      st == SD_RUN_STOPPED ? "stopped" : "error");
    uart1_send_string("\r\n");
    /* Route the panel to the right screen on the terminal edge (once):
       DONE -> the completed screen (time taken + REPEAT/EXIT);
       STOPPED/ERROR -> back to the browser (the operator stopped / faulted). */
    if (st == SD_RUN_DONE && !g_sd_done_seen) {
      g_sd_done_seen = true;
      g_ui.mode  = UI_MODE_DONE;
      g_ui.dirty = true;
    } else if ((st == SD_RUN_STOPPED || st == SD_RUN_ERROR) && !g_sd_error_seen) {
      g_sd_error_seen = true;
      if (g_ui.mode == UI_MODE_RUN) {
        g_ui.mode  = UI_MODE_FILE;
        g_ui.dirty = true;
      }
    }
  }
}

/* ---- inbound: grbl + pins -> ui_status_t (change-detected push) ---- */
static void refresh_status(void)
{
  ui_adapter_machine_t m;
  m.grbl_state    = sys.state;
  m.estop_pressed = p_estop_pressed();
  m.limit_mask    = p_limit_mask();
  m.sd_inserted   = g_sd_mounted; /* real card state (M5 SD-run; was hardcoded false) */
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

  /* Homed tracking (see comment above): latch on the HOMING edge, complete on
     a non-alarm exit. m.grbl_state is sys.state, read at the top of this fn. */
  {
    const bool homing = (m.grbl_state & ADAPTER_STATE_HOMING) != 0;
    if (homing) {
      g_homing_seen = true;
    } else if (g_homing_seen) {
      g_homing_seen = false;
      g_homed = (m.grbl_state & ADAPTER_STATE_ALARM) == 0;
    }
  }
  m.homed = g_homed;

  ui_adapter_status_update(&g_st, &m);

  /* SD-run status (M5): the adapter copies sd_inserted/homed but knows nothing
     of the SD-run fields — set them here so the panel's file browser (sd_mounted)
     and run/confirm/done screens (size / elapsed / coords / progress / state)
     see live state. The memcmp change-detect below still catches any change, so
     the screen refreshes (the elapsed clock ticks ~1/s -> the RUN screen's
     counting time repaints). */
  g_st.sd_mounted     = (uint8_t)g_sd_mounted;
  g_st.sd_run_state   = (uint8_t)(g_run_active ? sd_run_state(&g_run) : SD_RUN_IDLE);
  g_st.sd_run_percent = (uint8_t)(g_run_active ? sd_run_percent(&g_run) : 0u);
  g_st.sd_file_size   = g_sd_file_size;
  g_st.sd_elapsed_s   = (uint32_t)(sd_run_elapsed_ms(&g_run) / 1000u);
  for (int i = 0; i < 3; i++) { g_st.sd_start_pos[i] = g_sd_start_pos[i]; }
  sd_machine_pos_mm(g_st.sd_cur_pos);   /* live machine coords (RUN readout) */

  /* Keep the motion gate's lockout in lockstep with the alarm we show the
     operator (grbl STATE_ALARM OR physical E-stop, computed above). The panel
     path gates on ui->status.alarm (pushed below via ui_set_status); the MPG
     path gates on g_gate.alarm — same value, so the paths never diverge. */
  motion_gate_set_alarm(&g_gate, g_st.alarm);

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

  /* Probe-pin edge log (bench diagnostic — owner probe fault, 2026-12-14):
     lets the owner watch PB3 toggle on the serial console during a G38.x
     cycle, decisive for whether the probe opto actually actuates. This board's
     probe is an inverted NC opto: rests LOW (0), contact drives it HIGH (1).
     A "TRIG" line during a probe = the opto IS seeing contact (so the fault is
     elsewhere, e.g. travel/height or the retreat); NO TRIG line = the probe
     never contacts (opto / wiring / plate / travel). Mirrors [estop]/[lim]. */
  {
    bool pr = p_probe_level();
    if (pr != g_probe_last) {
      g_probe_last = pr;
      uart1_send_string(pr ? "[probe] PB3=1 (TRIG)\r\n"
                           : "[probe] PB3=0 (rest)\r\n");
    }
  }

  /* Push only on change: ui_set_status() always marks dirty, and an idle
     panel must cost zero LCD traffic. */
  if (memcmp(&g_st, &g_st_prev, sizeof(g_st)) != 0) {
    g_st_prev = g_st;
    ui_set_status(&g_ui, &g_st);
  }
}

/* ---- MPG pendant: jog emission + observability (MPG, 2026-12-12) ----
   Drains the EXTI wheel counter, samples the selection dials, emits a jog,
   and logs on change. EMISSION (owner 2026-12-12): distance = |counts| x
   multiplier x 0.01 mm — the dial's x1/x10/x100 are "unlikely to be a multiple
   of the stock 'step' value", so the base is a flat 0.01 mm/count (x1=0.01,
   x10=0.1, x100=1.0 mm per count). Routed through the motion gate
   (motion_gate_emit, features/motion_gate) as a JOG intent — the SAME
   motion_gate_allows lockout the panel's ui_emit_action shim applies, so the
   two paths never diverge. The gate drops JOG while its alarm is up, and that
   alarm ORs the physical E-stop
   pin ("physical E-stop wins") — so NO MPG motion during an alarm or against a
   held E-stop (owner invariant). Then adapter -> $J=G91 -> RX-ring inject.
   Feed = last commanded jog feed, fallback the panel's 1000 mm/min. Requires a
   selected axis AND a non-zero multiplier (else the counts drop — no target).
   NO PILE-UP (owner bench 2026-12-13, finding 6): each burst is clamped to
   what the machine can travel in one poll period at the current feed and the
   excess is DROPPED (mpg_throttle) — stock parity: wheel faster than the
   steppers never banks counts, and the axes stop almost immediately when the
   wheel stops. NO page gate (owner 2026-12-14, report #5 item 4): the pendant
   is an independent input — live on every UI page, even with no offline
   controller fitted. (The old JOG-only gate masked a draw-layer bug — non-JOG
   pages full-repainted per wheel step — fixed in ui_panel3018 p_draw.) Hook
   order per spec 19 §10 phase 3: keys -> MPG -> status -> draw. Integer-only
   formatting (round-5
   rule). */
/* Owner's literal (2026-12-12): the flat mm-per-count base for the pendant's
   x1/x10/x100 dials. NOT a board_config knob — the owner called it a literal
   (the dial values are pendant markings, not board wiring). */
#define MPG_MM_PER_COUNT 0.01f
#define UI_MPG_MS 100u   /* MPG poll cadence — the selection lines are slow
                            mechanical contacts; the wheel counter is cumulative
                            (take_delta never loses an edge), but the no-pile-up
                            throttle (finding 6) scales with this period, so the
                            cadence sets the follow rate, not just the log rate */
static uint32_t g_last_mpg;
static int g_mpg_axis_last = -99;   /* change-detection mirrors (-99: force
                                       the first log, showing boot state) */
static int g_mpg_mult_last = -99;

static void mpg_send_dec(uint32_t v)
{
  char b[10];
  uint8_t n = 0;
  do { b[n++] = (char)('0' + (v % 10u)); v /= 10u; } while (v);
  while (n) { uart1_send_byte(b[--n]); }
}

static void mpg_poll(void)
{
  const int32_t d = mpg_gd32_take_delta();
  int axis = MPG_AXIS_NONE;
  int mult = 0;
  mpg_gd32_sample_selection(&axis, &mult);

  /* Emit a jog when there is a real target (axis + multiplier) and motion.
     NO page gate (owner 2026-12-14, report #5 item 4): the MPG is an
     independent input and must work on EVERY page — and with no offline
     controller fitted at all (the UI mode then stays at its boot value). The
     old JOG-only gate existed because a jog from a non-JOG page full-repainted
     that page on every WPos change (~80-100 ms of polled SPI blocking the idle
     hook, >90% of counts lost); that root cause is now fixed at the draw layer
     (ui_panel3018 p_draw skips the repaint when only WPos moved on a page that
     does not render position). The delta is drained above regardless, so
     counts never bank into a burst. */
  if (d != 0 && (axis == MPG_AXIS_NONE || mult == 0)) {
    /* No-target log: the wheel turned but no axis and/or multiplier is
       selected, so there is no jog target to emit — say so on serial (bench
       diagnosis). (The old "not JOG page" gate is gone — the MPG is live on
       every page, owner 2026-12-14.) */
    uart1_send_string("[mpg] gated: d=");
    { uint32_t mag = (d < 0) ? (uint32_t)(0 - d) : (uint32_t)d; mpg_send_dec(mag); }
    uart1_send_string(axis == MPG_AXIS_NONE ? " (no axis selected)" :
                      " (no multiplier)");
    uart1_send_string("\r\n");
  }
  if (d != 0 && axis != MPG_AXIS_NONE && mult != 0) {
    /* NO PILE-UP (owner bench 2026-12-13, finding 6): the stock pendant drops
       wheel counts that outrun the machine, so the axes stop almost immediately
       when the wheel stops. Parity: clamp the burst to what the machine can
       travel in one poll period at the current feed, and DROP the excess (the
       delta was already drained above — never bank it). While the wheel turns
       slower than the cap every count is emitted (exact follow); faster, the
       machine tracks at the cap and the surplus is discarded — the DRO stays
       honest (it shows grbl's real WPos) and at most one capped jog is in
       flight when the wheel stops. */
    float feed = (g_last_feed > 0.0f) ? g_last_feed : 1000.0f;
    float cap_mm = (feed / 60.0f) * ((float)UI_MPG_MS / 1000.0f);
    int32_t emitted = mpg_throttle(d, (float)mult * MPG_MM_PER_COUNT, cap_mm);
    if (emitted != d) {
      int32_t dropped = d - emitted;              /* same sign as d */
      uint32_t mag   = (dropped < 0) ? (uint32_t)(0 - dropped) : (uint32_t)dropped;
      uart1_send_string("[mpg] throttle: dropped ");
      mpg_send_dec(mag);
      uart1_send_string(" counts (machine behind)\r\n");
    }
    if (emitted != 0) {
      ui_action_t a;
      memset(&a, 0, sizeof(a));
      a.kind = UI_ACTION_JOG;
      a.axis = (ui_axis_t)axis;        /* MPG_AXIS_X/Y/Z == UI_AXIS_X/Y/Z */
      a.sign = (emitted > 0) ? 1 : -1;
      {
        int32_t mag = (emitted < 0) ? -emitted : emitted;
        a.dist_mm = (float)mag * (float)mult * MPG_MM_PER_COUNT;
      }
      a.feed_mm_min = feed;
      /* Direct gate emit — the MPG does NOT touch ui_t (architectural seam fix,
         owner 2026-12-14). motion_gate_emit applies the SAME motion_gate_allows
         lockout the panel's ui_emit_action shim uses (g_gate.alarm is kept in
         sync with the status alarm by refresh_status), then forwards to
         on_action — the identical adapter -> RX-ring inject path panel jog takes. */
      motion_gate_emit(&g_gate, &a);
    }
  }

  if (d == 0 && axis == g_mpg_axis_last && mult == g_mpg_mult_last) { return; }
  g_mpg_axis_last = axis;
  g_mpg_mult_last = mult;

  uart1_send_string("[mpg] d=");
  {
    uint32_t mag;
    if (d < 0) { uart1_send_byte('-'); mag = (uint32_t)(0U - (uint32_t)d); }
    else       { uart1_send_byte('+'); mag = (uint32_t)d; }
    mpg_send_dec(mag);
  }
  uart1_send_string(" raw=");
  mpg_send_dec(mpg_gd32_raw_count());
  uart1_send_string(" axis=");
  uart1_send_byte((axis >= MPG_AXIS_X && axis <= MPG_AXIS_Z) ? (char)('X' + axis) : '-');
  uart1_send_string(" mult=x");
  if (mult == 1)        { uart1_send_byte('1'); }
  else if (mult == 10)  { uart1_send_string("10"); }
  else if (mult == 100) { uart1_send_string("100"); }
  else                  { uart1_send_byte('-'); }
  uart1_send_string("\r\n");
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

  /* Keep PA11 (air-assist / relay) tracking the live spindle + coolant state.
     spindle_set_state already updates it on M3/M4/M5; this periodic refresh is
     the safety net for abort/reset (mc_reset -> spindle_stop) + coolant changes. */
  air_assist_gd32_update();

#if BOARD_KEY_BEEP
  beep_service();                         /* key-press audio pulse (non-blocking) */
#endif

  ui_gd32_poll_keys(&g_ui);               /* ADC keypad -> events (held-repeat suppressed) */

  if (g_ms - g_last_tick >= UI_TICK_MS) {
    g_last_tick = g_ms;
    ui_tick(&g_ui);                       /* splash beats etc. (never forces a redraw) */
  }

  /* MPG pendant (jog emission + observability — see mpg_poll). Phase 3 order
     (spec 19 §10): keys -> MPG -> status -> draw. */
  if (g_ms - g_last_mpg >= UI_MPG_MS) {
    g_last_mpg = g_ms;
    mpg_poll();
  }

  /* SD-run engine (M5): feed the active job a few lines per poll (flow-controlled
     by the RX ring). Runs before refresh_status so the progress fields it writes
     (sd_run_percent / sd_run_state) are picked up by the status push below. */
  sd_run_service();

  if (g_ms - g_last_status >= UI_STATUS_MS) {
    g_last_status = g_ms;
    refresh_status();                     /* grbl + pins -> status snapshot (change-detected) */
  }

  if (g_ui.dirty) { ui_draw(&g_ui); }     /* event-driven redraw */

  /* Deferred boot SD mount — run ONCE now that the panel is live (first draw
     done). A fault/stall in the card-only FAT path can then no longer freeze the
     boot (the reset loop + UI are already up). See g_sd_mount_pending. */
  if (g_sd_mount_pending) {
    g_sd_mount_pending = false;
    uart1_send_string("[sd] deferred boot mount\r\n");
    sd_mount_and_list();
    refresh_status();   /* reflect sd_mounted + the file list in the next draw */
  }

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
    uart1_send_byte(k_hex[(sys.state >> 4) & 0x0F]);
    uart1_send_byte(k_hex[sys.state & 0x0F]);
    /* Alarm forensics (owner bench 2026-12-13, finding 4): es = physical E-stop
       pin (1 = held/pressed), lim = limit pins (bit0/1/2 = X/Y/Z), alm = pending
       grbl alarm flags. The UI alarm = (st has STATE_ALARM) OR (es=1); with these
       three fields the 1 Hz line alone decides which side holds an alarm. */
    uart1_send_string(" es=");
    uart1_send_byte(p_estop_pressed() ? '1' : '0');
    uart1_send_string(" lim=");
    uart1_send_byte((char)('0' + (char)p_limit_mask()));
    uart1_send_string(" alm=");
    uart1_send_byte(k_hex[(sys_rt_exec_alarm >> 4) & 0x0F]);
    uart1_send_byte(k_hex[sys_rt_exec_alarm & 0x0F]);
    uart1_send_string("\r\n");
  }
}

#if BOARD_KEY_BEEP
/* ---- Key-press audio beep (owner note 2026-12-12) — spec 19 §11 ----
   The stock firmware beeps ~600 ms on every keypress. The panel speaker is
   PA13 (transistor-gated, spec 18 §1.1), driven as a plain GPIO level pulse.
   NON-BLOCKING: on_key() only raises g_beep_until_ms; the idle hook (which
   runs at the UI_POLL_MS cadence) drives the speaker level from the g_ms
   clock. No busy-wait, so the UI / motion loop never stalls. Polarity is
   active-high (the speaker transistor's base drive); flip BEEP_ACTIVE if the
   bench shows a resting-low speaker. */
static uint32_t g_beep_until_ms;

static void beep_trigger(void) { g_beep_until_ms = g_ms + BOARD_KEY_BEEP_MS; }

static void beep_service(void)
{
  static bool beep_init_done;
  if (!beep_init_done) {
    beep_init_done = true;
    gpio_clock_enable((gpio_port_t)BOARD_BEEP_PORT);
    gpio_write((gpio_port_t)BOARD_BEEP_PORT, (uint32_t)BOARD_BEEP_PIN, false); /* idle low before the mode switch (no glitch) */
    gpio_configure((gpio_port_t)BOARD_BEEP_PORT, (uint32_t)BOARD_BEEP_PIN, GPIO_MODE_OUTPUT_PP);
  }
  gpio_write((gpio_port_t)BOARD_BEEP_PORT, (uint32_t)BOARD_BEEP_PIN,
             (g_ms < g_beep_until_ms));
}
#endif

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

#if BOARD_KEY_BEEP
  /* Key-press audio beep (owner note 2026-12-12; stock fw beeps ~600 ms per
     keypress). Trigger the non-blocking pulse here — on_key runs on the poll
     edge, and the idle hook drives the speaker level from g_ms. */
  beep_trigger();
#endif

  /* Alarm-gating hint (bench observability, 2026-12-12): axis jog keys pressed
     while status.alarm is up are dropped by ui_emit_action (round-4c safety
     model) — in the serial trace that shows up as a [key] line with NO
     following [act] line. Say so explicitly so the trace is self-explanatory:
     the machine starts UNLOCKED (BOARD_UNLOCK_ON_BOOT, owner 2026-12-12), so on
     a fresh boot this branch only fires if an E-stop / limit / homing fault puts
     the machine into STATE_ALARM — it is no longer the normal post-boot state.
     KEY_Z_MINUS..KEY_Y_PLUS is the contiguous axis-key block (same enum-range
     pattern as the names[] guard above). */
  if (g_ui.status.alarm && key >= KEY_Z_MINUS && key <= KEY_Y_PLUS) {
    uart1_send_string("[act] jog dropped: alarm up - clear first (panel Unlock/Home, or host $X/$H)\r\n");
  }
}

/* ---- action sink: every ui_action_t the UI emits lands here ----
   ui_emit_action() has already dropped motion intents during alarm (round
   4c); the adapter maps the rest to grbl input; the RX-ring path keeps
   grbl's own lockout in force. Everything is logged — the serial trace is
   the bench's window into the panel -> grbl chain. */
static void on_action(void *user, const ui_action_t *a)
{
  (void)user;

  /* Home ($H) drives the axes to their limits — REAL motion. Physical E-stop
     wins (owner invariant, 2026-12-12): with the E-stop pin held, drop it — no
     motion against a depressed E-stop. HOME is NOT alarm-gated in ui.c (it IS
     the homing-lock recovery), so this explicit pin check is its gate. */
  if (a->kind == UI_ACTION_HOME && p_estop_pressed()) {
    uart1_send_string("[act] home dropped: E-stop held\r\n");
    return;
  }
  /* Latch "homing commanded" at command time (owner bench 2026-12-15: the Home
     tile never flipped to SD after $H). refresh_status's HOMING-edge detector
     can NOT see STATE_HOMING: the UI idle hook only runs from grbl's serial_read
     idle spin (serial_gd32.c, ring-empty branch), and $H blocks synchronously in
     mc_homing_cycle (system.c), so the edge is never sampled and g_homed never
     latched. Marking it here — before the $H line is injected — lets the next
     refresh_status (once $H ends and the idle hook resumes) complete the latch.
     E-stop-dropped HOME returns above, so this only arms for a $H that will run. */
  if (a->kind == UI_ACTION_HOME) {
    g_homing_seen = true;
  }

  /* Unlock diagnostics (owner bench 2026-12-13, finding 4): the alarm banner's
     OK now maps to UNLOCK ($X — grbl 1.1h's real alarm-lock release, system.c
     case 'X': ALARM -> IDLE; RT reset provably cannot clear it — the reset loop
     preserves sys.state across aborts and protocol_main_loop re-latches). Log
     the full alarm picture at unlock time so the bench trace is decisive about
     why an alarm was — or was not — up: the UI alarm is (grbl STATE_ALARM) OR
     (physical E-stop pin); if $X "does nothing", one of those two holds it. */
  if (a->kind == UI_ACTION_UNLOCK) {
    uart1_send_string("[act] unlock: st=");
    uart1_send_byte(k_hex[(sys.state >> 4) & 0x0F]);
    uart1_send_byte(k_hex[sys.state & 0x0F]);
    uart1_send_string(" alm=");
    uart1_send_byte(k_hex[(sys_rt_exec_alarm >> 4) & 0x0F]);
    uart1_send_byte(k_hex[sys_rt_exec_alarm & 0x0F]);
    uart1_send_string(" es=");
    uart1_send_byte(p_estop_pressed() ? '1' : '0');
    uart1_send_string(" lim=");
    uart1_send_byte((char)('0' + (char)p_limit_mask()));
    uart1_send_string("\r\n");
  }

  /* Homing snapshot (owner bench 2026-12-13, finding 2 — the Y limit never
     triggered during $H and the platform crashed): log $23 + the live limit
     mask + grbl state the moment $H is commanded. The idle hook does NOT run
     during grbl's synchronous homing loop, so this pre-injection snapshot
     plus the post-homing [lim] edge log bracket the event: if the Y bit never
     changes across a $H, the Y switch/signal never fired — and $23 says which
     way Y was told to seek. */
  if (a->kind == UI_ACTION_GCODE && a->gcode != NULL &&
      strcmp(a->gcode, "$H") == 0) {
    uart1_send_string("[home] $23=");
    uart1_send_byte((char)('0' + (char)(settings.homing_dir_mask & 0x07u)));
    uart1_send_string(" lim=");
    uart1_send_byte((char)('0' + (char)p_limit_mask()));
    uart1_send_string(" st=");
    uart1_send_byte(k_hex[(sys.state >> 4) & 0x0F]);
    uart1_send_byte(k_hex[sys.state & 0x0F]);
    uart1_send_string("\r\n");
  }

  /* Commanded-state tracking for the status snapshot (see header note). */
  if (a->kind == UI_ACTION_SPINDLE) {
    g_spindle_on = a->spindle_on;
    if (a->spindle_on) { g_spindle_rpm = a->spindle_rpm; }
  }
  if (a->kind == UI_ACTION_JOG && a->feed_mm_min > 0.0f) {
    g_last_feed = a->feed_mm_min;
  }

  /* SD-run actions (M5): handled here, not via the adapter (the adapter maps
     grbl G-code/realtime; SD start/stop/repeat drive the sd_run engine). The
     panel CONFIRM screen already gated START on sd_mounted + !alarm. */
  if (a->kind == UI_ACTION_SD_START || a->kind == UI_ACTION_SD_REPEAT) {
    sd_open_start(a->sd_name);
    return;
  }
  if (a->kind == UI_ACTION_SD_STOP) {
    sd_stop_req();
    return;
  }
  if (a->kind == UI_ACTION_SD_EXIT) {
    /* Leave the DONE screen: clear the job so the next START is a fresh open. */
    g_run_active = false;
    return;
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
  uart1_send_string("[boot] ui glue start\r\n");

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
  uart1_send_string("[boot] splash painted\r\n");

  /* Motion gate (features/motion_gate): the MPG's direct emit path. Same sink
     the UI uses (on_action), so pendant jog and panel jog land on the identical
     adapter -> RX-ring inject path under the identical alarm lockout. alarm is
     synced by refresh_status() below (and every status poll after). */
  motion_gate_init(&g_gate, on_action, NULL);

#if BOARD_KEY_BEEP
  /* Init the speaker GPIO + idle it low (beep_service sets the level each poll). */
  beep_service();
#endif

  /* Seed the status snapshot once so the first draw has live data (state,
     pins, positions, override). refresh_status pushes + marks dirty. */
  refresh_status();

  /* Arm the cooperative clock: from here on grbl's idle spin drives the UI. */
  serial_set_idle_hook(ui_idle_hook, NULL);

  uart1_send_string("[ui] machine glue up: panel -> grbl adapter (alarm-gated; lines via RX-ring inject)\r\n");

  /* SD card mount + file enumeration (M5 SD-run, best-effort at boot). If a card
     is present + FAT-formatted, its root files populate the panel's file browser;
     if not, the browser shows "No SD card" and the rest of the UI is unaffected.
     Placed after the idle hook is armed so a hot-plug re-mount can ride the hook
     later. The boot mount itself is DEFERRED to the idle hook (g_sd_mount_pending):
     running it inline here froze the MCU before grbl's reset loop on any fault in
     the card-only FAT path (owner bench 2026-12-14: card-present splash lockup).
     Deferring lets the panel come up first; the idle hook mounts once, live. */
  g_sd_mount_pending = true;

  /* Probe-pin + invert-flag boot diagnostic (report #5 follow-up, 2026-12-14):
     board_heal_probe_invert() forces $6=1 for this board's resting-LOW probe
     opto; this line proves it took and shows the raw rest level, so a bench
     capture is decisive. Expect "$6=1 PB3=0". PB3=1 at rest = probe input open
     /disconnected (hardware), not a settings fault; $6=0 = the heal did not run. */
  uart1_send_string("[probe] PB3=");
  uart1_send_byte(p_probe_level() ? '1' : '0');
  uart1_send_string(" $6=");
  uart1_send_byte((settings.flags & BITFLAG_INVERT_PROBE_PIN) ? '1' : '0');
  uart1_send_string(" (expect $6=1; PB3=0 at rest)\r\n");
}