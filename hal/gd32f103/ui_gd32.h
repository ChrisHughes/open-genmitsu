/*
  ui_gd32.h — GD32F103 binding for the offline-panel UI (panel milestone).

  Thin, target-only glue (same tier as lcd_gd32 / adc_gd32): it wires the three
  real seams the board-agnostic UI core (features/ui/) needs and nothing else:
    - input:  ADC0 keypad (adc_gd32) + the board key ladder (board_panel.h)
              -> keypad_decode -> ui_push_event(UI_EVT_KEY).
    - render: the ui_render_t seam -> st7735_fill_rect + st7735_draw_text on the
              ST7735S panel (lcd_gd32 / st7735_text).
    - action: every ui_action_t the UI emits is forwarded verbatim to an
              injected sink. The binding NEVER acts on it itself — the bench
              image logs it to serial; the full firmware maps it to grbl. So
              this TU carries no grbl dependency and cannot drive motion.

  Board coupling note: like adc_gd32 (which already assumes PB0 = ADC0 ch8, the
  vendor's own key scan), this binding references the board key ladder from
  board_panel.h. Machine-specific data stays in hal/board/; this file only uses
  it, it never hardcodes tap values or pins.

  Part of open-genmitsu. GPLv3.
*/
#ifndef UI_GD32_H
#define UI_GD32_H

#include "ui.h"
#include "keypad.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Action sink: called for each ui_action_t the UI emits (user passed back).
   The bench image logs it; the full firmware maps it to grbl. */
typedef void (*ui_gd32_action_fn)(void *user, const ui_action_t *action);

/* Optional key observer: called for each NEW key press (rising edge) as it is
   decoded, before the event is dispatched. The bench image logs it so a key can
   be confirmed independent of the UI state that consumes it. Pass NULL to skip. */
typedef void (*ui_gd32_key_fn)(void *user, key_id_t key);

/* Bring up the panel UI on GD32: shared SPI2 bus + ST7735S LCD (lcd_gd32),
   ADC0 keypad, the render seam (fill_rect/text -> ST7735 + 5x7 font), and the
   panel3018 board ops; clears the panel to black and paints the first screen.
   The caller must have already brought up the system clock + USART1. `action`
   receives every emitted ui_action_t (user passed back); pass NULL to discard. */
void ui_gd32_init(ui_t *ui, ui_gd32_action_fn action, void *action_user);

/* Install the optional key observer (see ui_gd32_key_fn). Call before polling. */
void ui_gd32_set_key_logger(ui_gd32_key_fn fn, void *user);

/* Poll the keypad once: read the ADC, decode to a logical key, and on a new
   press edge (key up -> key down) push a UI_EVT_KEY event. Repeats while held
   are suppressed; release (KEY_NONE) re-arms. Call from the main loop. */
void ui_gd32_poll_keys(ui_t *ui);

#ifdef __cplusplus
}
#endif

#endif /* UI_GD32_H */