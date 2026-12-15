/*
  uitest_main.c — offline-panel UI bench test firmware (GD32F103 3018-ProVer-V2).

  Validates the panel-UI HAL binding (hal/gd32f103/ui_gd32.c) end-to-end on the
  real panel: the live features/ui + ui_panel3018 state machine renders to the
  ST7735S, the analog keypad decodes to events, and every UI action is logged on
  serial so the key -> event -> state -> action chain is observable.

  SAFETY: NO motion. This image links NO grbl and runs NO board-IO power init:
  the stepper/step-dir pins are untouched and the enable rail is never asserted.
  The UI action sink ONLY logs — it never drives hardware. The UI is free to
  emit jog/spindle/gcode intents; nothing consumes them here. The one hardware
  read added in round 4 is the READ-ONLY safety-input monitor (E-stop PB2 +
  limits PB6/7/8, input pins only) that reflects the real pin levels into the
  UI status — safe by construction (no output, no motion path). Drop
  build/uitest/firmware.bin on the SD as firmware.bin (stock bootloader chain).

  Serial log: each key press (decoded name) and each emitted action (kind +
  payload) on change; E-stop/limit transitions; ~1 s heartbeat with the current
  UI mode.

  Part of open-genmitsu. GPLv3.
*/
#include <stdint.h>
#include <stdbool.h>

#include "ui_gd32.h"
#include "ui.h"
#include "keypad.h"
#include "sd_gd32.h"
#include "gpio_gd32f103.h"   /* round-4 safety-input monitor (read-only GPIO) */
#include "board_config.h"

/* Port-layer primitives (defined in uart_gd32f103.c / system_gd32f103.c). */
void uart1_init(uint32_t baud);
void uart1_send_byte(char c);
void uart1_send_string(const char *s);
void delay_ms(uint32_t ms);

/* ---- small serial number formatters (bench-log only) ---- */
static void send_u32(uint32_t v)
{
  char buf[11];
  int i = 10;
  buf[10] = '\0';
  do { buf[--i] = (char)('0' + (v % 10)); v /= 10; } while (v);
  uart1_send_string(&buf[i]);
}

/* Fixed-point float: `decimals` fractional digits (e.g. 12.34 -> "12.34"). */
static void send_float(float v, uint8_t decimals)
{
  if (v < 0.0f) {
    uart1_send_byte('-');
    v = -v;
  }
  uint32_t scale = 1;
  for (uint8_t i = 0; i < decimals; i++) {
    scale *= 10u;
  }
  uint32_t rounded = (uint32_t)(v * (float)scale + 0.5f);
  uint32_t ip = rounded / scale;
  uint32_t fp = rounded % scale;
  send_u32(ip);
  if (decimals > 0) {
    uart1_send_byte('.');
    uint32_t div = scale / 10u;
    for (uint8_t i = 0; i < decimals; i++) {
      uart1_send_byte((char)('0' + (fp / div) % 10u));
      div /= 10u;
    }
  }
}

/* ---- key + action loggers (the observable bench output) ---- */
static const char *key_name(key_id_t k)
{
  switch (k) {
    case KEY_BACK:    return "BACK";
    case KEY_SELECT:  return "SELECT";
    case KEY_STEP:    return "STEP";
    case KEY_Z_MINUS: return "Z-";
    case KEY_Z_PLUS:  return "Z+";
    case KEY_X_PLUS:  return "X+";
    case KEY_X_MINUS: return "X-";
    case KEY_Y_MINUS: return "Y-";
    case KEY_Y_PLUS:  return "Y+";
    case KEY_NONE:    break;
  }
  return "?";
}

static void on_key(void *user, key_id_t key)
{
  (void)user;
  uart1_send_string("[key] ");
  uart1_send_string(key_name(key));
  uart1_send_string("\r\n");
}

static const char *axis_name(ui_axis_t a)
{
  switch (a) {
    case UI_AXIS_X: return "X";
    case UI_AXIS_Y: return "Y";
    case UI_AXIS_Z: return "Z";
    default:        return "?";
  }
}

static const char *setting_name(ui_setting_id_t s)
{
  switch (s) {
    case UI_SETTING_JOG_FEED:           return "jog_feed";
    case UI_SETTING_SPINDLE_RPM:        return "spindle_rpm";
    case UI_SETTING_PROBE_FEED:         return "probe_feed";
    case UI_SETTING_PROBE_TOOL_HEIGHT:  return "probe_height";
    case UI_SETTING_Z_RISE_HEIGHT:      return "z_rise";
    default:                            return "?";
  }
}

/* ---- live UI + status snapshot (the pin monitor + the ack logic own these) -- */
static ui_t g_ui;
static ui_status_t g_st;
static bool    g_estop_last;   /* edge trackers for the serial log */
static uint8_t g_lim_last;

/* ---- real safety-input monitor (round 4: E-stop PB2 + limits PB6/7/8) ----
   READ-ONLY GPIO polling — safe by construction: inputs only, no stepper/
   enable-rail init, no grbl, no motion. Polarities are the bench-verified
   facts: E-stop PB2 active-LOW (owner 2026-12-10: rest HIGH / pressed LOW);
   limits PB6/7/8 active-HIGH (spec 04: normal 0 -> triggered 1, PSU on;
   bit0/1/2 = X/Y/Z per the vendor remap). The full firmware observes these
   through estop_gd32 (EXTI + grbl mc_reset) and grbl's limit ISR; this
   harness just reflects the pin levels into the UI status so the alarm
   triangle / LIM indicators + the ALARM screen are bench-testable without a
   machine. Safety note (owner 2026-12-12 round 4c): dismissing the ALARM
   banner never clears `status.alarm` — while the fault is live the status bar
   keeps warning and the ui_emit_action seam drops all motion intents. */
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

static void pins_monitor_init(void)
{
  gpio_clock_enable((gpio_port_t)BOARD_ESTOP_PORT);
  gpio_configure((gpio_port_t)BOARD_ESTOP_PORT, BOARD_ESTOP_PIN,
                 GPIO_MODE_INPUT_PU);
  gpio_clock_enable((gpio_port_t)BOARD_LIMIT_X_PORT);
  gpio_configure((gpio_port_t)BOARD_LIMIT_X_PORT, BOARD_LIMIT_X_PIN,
                 GPIO_MODE_INPUT_PU);
  gpio_configure((gpio_port_t)BOARD_LIMIT_Y_PORT, BOARD_LIMIT_Y_PIN,
                 GPIO_MODE_INPUT_PU);
  gpio_configure((gpio_port_t)BOARD_LIMIT_Z_PORT, BOARD_LIMIT_Z_PIN,
                 GPIO_MODE_INPUT_PU);
}

static void on_action(void *user, const ui_action_t *a)
{
  (void)user;
  uart1_send_string("[act] ");
  switch (a->kind) {
    case UI_ACTION_JOG:
      uart1_send_string("JOG ");
      uart1_send_string(axis_name(a->axis));
      uart1_send_string(a->sign >= 0 ? "+ " : "- ");
      send_float(a->dist_mm, 2);
      uart1_send_string(" @");
      send_float(a->feed_mm_min, 0);
      break;
    case UI_ACTION_ZERO:
      uart1_send_string("ZERO mask=");
      send_u32(a->zero_axes);
      break;
    case UI_ACTION_ZERO_CLEAR:
      uart1_send_string("ZERO_CLEAR (G92.1)");
      break;
    case UI_ACTION_SPINDLE:
      uart1_send_string("SPINDLE ");
      uart1_send_string(a->spindle_on ? "ON " : "OFF");
      if (a->spindle_on) {
        uart1_send_string(a->spindle_cw ? "CW " : "CCW ");
        send_u32(a->spindle_rpm);
      }
      break;
    case UI_ACTION_GCODE:
      uart1_send_string("GCODE ");
      uart1_send_string(a->gcode ? a->gcode : "(null)");
      break;
    case UI_ACTION_REALTIME:
      uart1_send_string(a->realtime == UI_RT_RESET ? "RT reset" : "RT feed-hold");
      break;
    case UI_ACTION_SETTINGS:
      uart1_send_string("SET ");
      uart1_send_string(setting_name(a->setting_id));
      uart1_send_string("=");
      send_float(a->setting_value, 2);
      break;
    case UI_ACTION_STATUS_REQ:
      uart1_send_string("STATUS_REQ (?)");
      break;
    case UI_ACTION_NONE:
    default:
      uart1_send_string("(none)");
      break;
  }
  uart1_send_string("\r\n");
}

/* ---- main ---- */
int main(void)
{
  uart1_init(115200);
  uart1_send_string("\r\n=== open-genmitsu panel UI bench test ===\r\n");
  uart1_send_string("UI binding (ui_gd32) | ST7735S + 5x7 font | ADC0 keypad\r\n");
  uart1_send_string("NO motion: no grbl, no board-IO; actions are logged only\r\n");

  /* Round 4: read-only safety-input monitor (E-stop + limits). Seeded from
     the live pins so a boot-time E-stop press latches the alarm immediately. */
  pins_monitor_init();
  g_estop_last = p_estop_pressed();
  g_lim_last   = p_limit_mask();
  uart1_send_string("[pins] monitoring E-stop PB2 + limits PB6/7/8 (read-only)\r\n");

  ui_gd32_set_key_logger(on_key, NULL);
  ui_gd32_init(&g_ui, on_action, NULL);
  uart1_send_string("[ui] bound panel3018; boot splash, then the menu "
                    "(SELECT skips ahead)\r\n");

  /* A static status snapshot so the status bar has something to show (no grbl
     here): a feed readout + the REAL SD presence probe (owner 2026-12-12 —
     the SD flag used to be hardcoded true). The probe runs AFTER the LCD is
     up: sd_init() re-inits the shared SPI2 bus (init clock -> data clock) and
     leaves the card deselected, while the LCD's CS (PB12) is a plain GPIO that
     spi2_init never touches — so the panel stays stably deselected and
     undisturbed throughout. A no-card slot fails fast (bounded response
     timeout in sd_gd32.c). */
  uart1_send_string("[sd] probing card...");
  int sdrc = sd_init();
  uart1_send_string("\r\n[sd] ");
  uint8_t i;
  for (i = 0; i < UI_AXIS_COUNT; i++) {
    g_st.mpos[i] = 0.0f; g_st.wpos[i] = 0.0f; g_st.wco[i] = 0.0f;
  }
  g_st.mstate       = UI_MSTATE_IDLE;
  g_st.feed_mm_min  = 1200.0f;
  g_st.spindle_rpm  = 10000;
  g_st.spindle_on   = false;
  g_st.override_pct = 100;
  g_st.alarm        = p_estop_pressed();  /* E-stop held at boot latches at once */
  g_st.estop_pressed = p_estop_pressed(); /* overlay cause: real e-stop, not a guess */
  g_st.limit_pins   = p_limit_mask();
  g_st.sd_inserted  = (sdrc == SD_ERR_NONE);
  if (sdrc == SD_ERR_NONE) {
    const sd_info_t *info = sd_get_info();
    uart1_send_string("card OK: ");
    uart1_send_string(info->sdhc ? "SDHC/SDXC" : "SDSC/MMC");
    uart1_send_string(" type=");
    send_u32(info->type);
    uart1_send_string("\r\n");
  } else if (sdrc == SD_ERR_NOCARD) {
    uart1_send_string("no card\r\n");
  } else {
    uart1_send_string("init error (rc=");
    send_u32((uint32_t)(-sdrc));
    uart1_send_string(")\r\n");
  }
  ui_set_status(&g_ui, &g_st);

  uint32_t beat = 0;
  uint32_t ms   = 0;
  uint32_t last_beat = 0;
  uint32_t last_tick = 0;
  for (;;) {
    ui_gd32_poll_keys(&g_ui);

    /* Real safety inputs (round 4, revised 4b): MIRROR the E-stop + limit pin
       levels into the status snapshot; edge-detected for the serial log
       (~20 ms cadence). The panel owns the screen lifecycle: status.alarm
       rising -> ALARM screen, falling -> auto-clear (owner round 4b: the
       harness must not latch — with the E-stop circuit unpowered on USB-only
       supply the pin reads pressed constantly, and a latching harness made
       the overlay inescapable; the panel's ack-dismiss handles that case). */
    bool estop = p_estop_pressed();
    if (estop != g_estop_last) {
      g_estop_last = estop;
      g_st.alarm = estop;
      g_st.estop_pressed = estop;
      ui_set_status(&g_ui, &g_st);
      uart1_send_string(estop ? "[estop] PRESSED — ALARM screen\r\n"
                              : "[estop] released — alarm clears\r\n");
    }
    uint8_t lim = p_limit_mask();
    if (lim != g_lim_last) {
      g_lim_last = lim;
      g_st.limit_pins = lim;
      ui_set_status(&g_ui, &g_st);
      uart1_send_string("[lim] mask=");
      send_u32(lim);
      uart1_send_string("\r\n");
    }

    if (g_ui.dirty) {
      ui_draw(&g_ui);
    }

    /* UI heartbeat at a fixed 50 ms cadence: the panel's tick handler counts
       the boot-splash beats (UI_PANEL3018_SPLASH_TICKS ~ 1 s). ui_tick never
       forces a redraw (features/ui), so the static splash is not repainted on
       every beat — only the splash->MENU transition dirties the screen. */
    if (ms - last_tick >= 50u) {
      last_tick = ms;
      ui_tick(&g_ui);
    }

    ms += 20u;                       /* the loop paces at ~20 ms */
    if (ms - last_beat >= 1000u) {
      last_beat = ms;

      /* Hot-plug SD re-probe (owner bench 2026-12-12 round 3: boot-only
         detection missed insert/remove while running). sd_present() is
         CMD0-only with a small budget (~1 ms with a card, ~11 ms worst case
         absent) — light enough for the 1 s cadence beside the key scanner.
         On a change: refresh the status-bar flag + log it. */
      int present = sd_present();
      if ((present != 0) != g_st.sd_inserted) {
        g_st.sd_inserted = (present != 0);
        ui_set_status(&g_ui, &g_st);
        uart1_send_string("[sd] ");
        uart1_send_string(g_st.sd_inserted ? "card inserted\r\n"
                                           : "card removed\r\n");
      }

      uart1_send_string("alive ");
      send_u32(beat++);
      uart1_send_string(" mode=");
      send_u32((uint32_t)g_ui.mode);
      uart1_send_string("\r\n");
    }
    delay_ms(20);
  }
  return 0; /* not reached */
}