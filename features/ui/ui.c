/*
  ui.c — panel UI minimal runtime: context + dispatch (spec 19). See ui.h.

  Forwards each event / tick / draw to the bound board ops and provides the
  null-guarded emit/draw helpers. Pure + host-testable: the render / action seams
  are injected, so a test drives the whole machine with mocks and no hardware.

  Part of open-genmitsu. GPLv3.
*/
#include "ui.h"
#include <string.h>   /* memset */

void ui_init(ui_t *ui, const ui_render_t *render,
             ui_action_fn action, void *action_user)
{
  if (ui == NULL) {
    return;
  }
  memset(ui, 0, sizeof(*ui));
  if (render != NULL) {
    ui->render = *render;
  }
  ui->action      = action;
  ui->action_user = action_user;
  ui->mode        = UI_MODE_STATUS;
  ui->dirty       = true;
}

void ui_bind(ui_t *ui, const ui_board_ops_t *ops)
{
  if (ui == NULL) {
    return;
  }
  ui->ops   = ops;
  ui->dirty = true;
}

void ui_reset(ui_t *ui)
{
  if (ui == NULL) {
    return;
  }
  ui->mode  = UI_MODE_STATUS;
  ui->dirty = true;
}

void ui_emit_action(ui_t *ui, const ui_action_t *action)
{
  if (ui == NULL || ui->action == NULL || action == NULL) {
    return;
  }
  ui->action(ui->action_user, action);
}

void ui_draw_rect(ui_t *ui, uint16_t x0, uint16_t y0,
                  uint16_t x1, uint16_t y1, uint16_t color)
{
  if (ui == NULL || ui->render.fill_rect == NULL) {
    return;
  }
  ui->render.fill_rect(ui->render.user, x0, y0, x1, y1, color);
}

void ui_draw_text(ui_t *ui, int16_t x, int16_t y, const char *s)
{
  if (ui == NULL || ui->render.text == NULL || s == NULL) {
    return;
  }
  ui->render.text(ui->render.user, x, y, s);
}

void ui_set_status(ui_t *ui, const ui_status_t *status)
{
  if (ui == NULL || status == NULL) {
    return;
  }
  ui->status = *status;
  ui->dirty  = true;
}

ui_mode_t ui_mode(const ui_t *ui)
{
  return (ui != NULL) ? ui->mode : UI_MODE_STATUS;
}

void ui_push_event(ui_t *ui, const ui_event_t *ev)
{
  if (ui == NULL || ev == NULL || ui->ops == NULL) {
    return;
  }

  if (ev->type == UI_EVT_TICK) {
    ui_tick(ui);
    return;
  }
  if (ev->type != UI_EVT_KEY) {
    return;                      /* MPG / HOST: future input sources */
  }
  if (ev->key == KEY_NONE) {
    return;                      /* key release: step-jog, ignore (P1) */
  }

  if (ui->ops->on_event != NULL) {
    ui->ops->on_event(ui, ev);
  }
}

void ui_tick(ui_t *ui)
{
  if (ui == NULL || ui->ops == NULL) {
    return;
  }
  if (ui->ops->tick != NULL) {
    ui->ops->tick(ui);
  }
  ui->dirty = true;
}

void ui_draw(ui_t *ui)
{
  if (ui == NULL || ui->ops == NULL) {
    return;
  }
  if (ui->ops->draw != NULL) {
    ui->ops->draw(ui);
  }
  ui->dirty = false;
}