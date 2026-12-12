/*
  uitest_main.c — offline-panel UI bench test firmware (GD32F103 3018-ProVer-V2).

  Validates the panel-UI HAL binding (hal/gd32f103/ui_gd32.c) end-to-end on the
  real panel: the live features/ui + ui_panel3018 state machine renders to the
  ST7735S, the analog keypad decodes to events, and every UI action is logged on
  serial so the key -> event -> state -> action chain is observable.

  SAFETY: NO motion. This image links NO grbl, runs NO board-IO init (the
  stepper/e-stop/step-dir pins are untouched and the enable rail is never
  asserted), and the UI action sink ONLY logs — it never drives hardware. The
  UI is free to emit jog/spindle/gcode intents; nothing consumes them here. Drop
  build/uitest/firmware.bin on the SD as firmware.bin (stock bootloader chain).

  Serial log: each key press (decoded name) and each emitted action (kind +
  payload) on change; ~1 s heartbeat with the current UI mode.

  Part of open-genmitsu. GPLv3.
*/
#include <stdint.h>
#include <stdbool.h>

#include "ui_gd32.h"
#include "ui.h"
#include "keypad.h"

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
static ui_t g_ui;

int main(void)
{
  uart1_init(115200);
  uart1_send_string("\r\n=== open-genmitsu panel UI bench test ===\r\n");
  uart1_send_string("UI binding (ui_gd32) | ST7735S + 5x7 font | ADC0 keypad\r\n");
  uart1_send_string("NO motion: no grbl, no board-IO; actions are logged only\r\n");

  ui_gd32_set_key_logger(on_key, NULL);
  ui_gd32_init(&g_ui, on_action, NULL);
  uart1_send_string("[ui] bound panel3018; press SELECT for the menu\r\n");

  /* A static status snapshot so the status bar has something to show (no grbl
     here): SD present + a feed readout. Purely cosmetic for the bench. */
  ui_status_t st;
  uint8_t i;
  for (i = 0; i < UI_AXIS_COUNT; i++) {
    st.mpos[i] = 0.0f; st.wpos[i] = 0.0f; st.wco[i] = 0.0f;
  }
  st.mstate       = UI_MSTATE_IDLE;
  st.feed_mm_min  = 1200.0f;
  st.spindle_rpm  = 10000;
  st.spindle_on   = false;
  st.override_pct = 100;
  st.sd_inserted  = true;
  st.alarm        = false;
  ui_set_status(&g_ui, &st);
  ui_draw(&g_ui);

  uint32_t beat = 0;
  uint32_t ms   = 0;
  uint32_t last_beat = 0;
  for (;;) {
    ui_gd32_poll_keys(&g_ui);
    if (g_ui.dirty) {
      ui_draw(&g_ui);
    }

    ms += 20u;                       /* the loop paces at ~20 ms */
    if (ms - last_beat >= 1000u) {
      last_beat = ms;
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