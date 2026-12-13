/*
  ui.h — panel UI minimal runtime: context + dispatch (spec 19).

  The whole board-agnostic runtime in one place: the ui_t context (current mode
  + latest grbl status + injected seams), a SINGLE board-ops struct, and a few
  null-guarded helpers. This is deliberately thin (owner size constraint,
  2026-12-12): there is NO per-mode function-pointer table and NO board-specific
  state here. The concrete UI for a board lives in a sibling folder
  (features/ui_panel3018/) that implements ui_board_ops_t and owns its own mode
  state machine + state. A future board is a sibling sharing only ui_types.h.

  Pure + host-testable: supply mock render/action callbacks and drive it with no
  hardware.

  Part of open-genmitsu. GPLv3.
*/
#ifndef UI_H
#define UI_H

#include "ui_types.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct ui_s ui_t;   /* forward decl (ops reference it) */

/* Board-supplied handler set — the entire seam. The core forwards each event /
   tick / draw to these; the board's on_event/draw run its own switch(ui->mode).
   A 3-pointer struct, not a per-mode table: the mode logic stays in the board
   where it belongs, and the core carries no generic machinery. */
typedef struct {
  void (*on_event)(ui_t *, const ui_event_t *);
  void (*tick)(ui_t *);
  void (*draw)(ui_t *);
} ui_board_ops_t;

/* The UI context: current mode + latest grbl status + injected seams. Holds NO
   board-specific state, so it stays lean and board-agnostic. */
struct ui_s {
  ui_mode_t   mode;          /* current mode (the board updates it)            */
  ui_status_t status;        /* latest grbl realtime snapshot                  */
  ui_render_t render;        /* injected draw primitives                       */
  ui_action_fn action;       /* injected action sink                           */
  void       *action_user;   /* passed back to action                          */
  const ui_board_ops_t *ops; /* board handler set (ui_bind)                    */
  bool        dirty;         /* a redraw is warranted                          */
};

/* ---- public API ---- */

/* Bind the seams and start in STATUS. `render` may be copied by value. */
void ui_init(ui_t *ui, const ui_render_t *render,
             ui_action_fn action, void *action_user);

/* Attach the board handler set (once, after ui_init — the board's bind does it). */
void ui_bind(ui_t *ui, const ui_board_ops_t *ops);

/* Return to STATUS and mark a redraw. Board-specific state is reset by the
   board itself (its bind / its own back-transitions); the core knows none. */
void ui_reset(ui_t *ui);

/* Dispatch one normalized event to the board's on_event. KEY_NONE is ignored
   (release); UI_EVT_TICK runs the board tick. No-op until ui_bind. */
void ui_push_event(ui_t *ui, const ui_event_t *ev);

/* Periodic heartbeat: runs the board's tick at the caller's cadence. The tick
   sets ui->dirty itself when it changes something; a tick alone never forces a
   redraw. Call from the main loop. */
void ui_tick(ui_t *ui);

/* Draw the current screen (the board's draw includes the persistent status bar). */
void ui_draw(ui_t *ui);

/* Publish a fresh grbl realtime snapshot (HAL -> UI). Marks a redraw. */
void ui_set_status(ui_t *ui, const ui_status_t *status);

/* Current mode (accessor for tests / the HAL). */
ui_mode_t ui_mode(const ui_t *ui);

/* ---- internal helpers (defined in ui.c; used by board handlers) ---- */

/* Emit an action through the injected sink (no-op if unbound). */
void ui_emit_action(ui_t *ui, const ui_action_t *action);

/* Guarded render-primitive wrappers (no-op if the primitive is unbound). */
void ui_draw_rect(ui_t *ui, uint16_t x0, uint16_t y0,
                  uint16_t x1, uint16_t y1, uint16_t color);
void ui_draw_text(ui_t *ui, int16_t x, int16_t y, const char *s);

#ifdef __cplusplus
}
#endif

#endif /* UI_H */