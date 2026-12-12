/*
  test_ui.c — host unit test for the panel UI (spec 19).

  Drives the PURE UI core + the concrete 3018 panel board module with mock
  render + action seams (no hardware): mode transitions, the DRO keymap's
  action emissions (step cycle / Zero / Clear / Spindle / Back), menu + prepare
  navigation, settings adjustment, and status-bar / DRO rendering. Verifies
  behavior (transitions + emitted actions), not internal cursors. Mirrors the
  test_keypad / test_st7735 recording-mock pattern.

  Part of open-genmitsu. GPLv3.
*/
#include <stdio.h>
#include <string.h>
#include "ui.h"
#include "ui_panel3018.h"

/* ---- mock render: counts draws + concatenates every string into a dump ---- */
static int  g_rect_count = 0;
static int  g_text_count = 0;
static char g_text_dump[1024];

static void mock_fill_rect(void *user, uint16_t x0, uint16_t y0,
                           uint16_t x1, uint16_t y1, uint16_t color)
{
  (void)user; (void)x0; (void)y0; (void)x1; (void)y1; (void)color;
  g_rect_count++;
}

static void mock_text(void *user, int16_t x, int16_t y, const char *s)
{
  (void)user; (void)x; (void)y;
  g_text_count++;
  if (s != NULL) {
    strncat(g_text_dump, s, sizeof(g_text_dump) - strlen(g_text_dump) - 1);
    strncat(g_text_dump, "|", sizeof(g_text_dump) - strlen(g_text_dump) - 1);
  }
}

/* ---- mock action: records emitted actions (copies gcode) ---- */
typedef struct {
  ui_action_kind_t kind;
  ui_axis_t axis;
  int sign;
  float dist_mm;
  uint8_t zero_axes;
  ui_setting_id_t setting_id;
  float setting_value;
  bool spindle_on;
  char gcode[48];
} rec_action_t;

static rec_action_t g_recs[32];
static int g_nrec;

static void mock_action(void *user, const ui_action_t *a)
{
  (void)user;
  if (g_nrec >= (int)(sizeof(g_recs) / sizeof(g_recs[0]))) {
    return;
  }
  rec_action_t *r = &g_recs[g_nrec++];
  memset(r, 0, sizeof(*r));
  r->kind          = a->kind;
  r->axis          = a->axis;
  r->sign          = a->sign;
  r->dist_mm       = a->dist_mm;
  r->zero_axes     = a->zero_axes;
  r->setting_id    = a->setting_id;
  r->setting_value = a->setting_value;
  r->spindle_on    = a->spindle_on;
  if (a->gcode != NULL) {
    strncpy(r->gcode, a->gcode, sizeof(r->gcode) - 1);
  }
}

/* ---- helpers ---- */
static int g_checks = 0, g_fail = 0;
static void check(bool ok, const char *what)
{
  g_checks++;
  if (ok) {
    printf("  ok:   %s\n", what);
  } else {
    printf("  FAIL: %s\n", what);
    g_fail++;
  }
}

static void press(ui_t *ui, key_id_t k)
{
  ui_event_t ev;
  ev.type = UI_EVT_KEY;
  ev.key  = k;
  ui_push_event(ui, &ev);
}

static ui_t g_ui;

/* Fresh UI: init the core, bind the 3018 panel board module, reset mocks. */
static void fresh_ui(void)
{
  ui_render_t render;
  render.fill_rect = mock_fill_rect;
  render.text      = mock_text;
  render.user      = NULL;
  ui_init(&g_ui, &render, mock_action, NULL);
  ui_panel3018_bind(&g_ui);
  g_rect_count = 0;
  g_text_count = 0;
  g_text_dump[0] = '\0';
  g_nrec = 0;
  memset(g_recs, 0, sizeof(g_recs));
}

int main(void)
{
  printf("== panel UI state machine (host) ==\n");

  /* ---- STATUS -> MENU ---- */
  fresh_ui();
  check(ui_mode(&g_ui) == UI_MODE_STATUS, "init -> STATUS");
  press(&g_ui, KEY_SELECT);
  check(ui_mode(&g_ui) == UI_MODE_MENU, "STATUS + SELECT -> MENU");

  /* ---- MENU: cursor starts on Jog(0); SELECT -> Prepare(1); ENTER -> PREPARE ---- */
  press(&g_ui, KEY_SELECT);            /* Jog -> Prepare */
  press(&g_ui, KEY_BACK);              /* ENTER on Prepare -> PREPARE */
  check(ui_mode(&g_ui) == UI_MODE_PREPARE, "MENU SELECT+ENTER(Prepare) -> PREPARE");

  /* ---- PREPARE: cursor on Spindle(0); to Home(2) then activate -> GCODE $H ---- */
  press(&g_ui, KEY_SELECT);            /* Spindle -> Probe */
  press(&g_ui, KEY_SELECT);            /* Probe -> Home */
  press(&g_ui, KEY_BACK);              /* ENTER on Home */
  check(g_nrec >= 1 && g_recs[g_nrec-1].kind == UI_ACTION_GCODE &&
        strcmp(g_recs[g_nrec-1].gcode, "$H") == 0,
        "PREPARE Home -> GCODE $H");

  /* ---- PREPARE: Zero>XY(3) -> ZERO with XY mask only ---- */
  press(&g_ui, KEY_SELECT);            /* Home -> Zero>XY */
  press(&g_ui, KEY_BACK);              /* ENTER */
  check(g_nrec >= 1 && g_recs[g_nrec-1].kind == UI_ACTION_ZERO &&
        g_recs[g_nrec-1].zero_axes == (UI_ZERO_AXIS_X | UI_ZERO_AXIS_Y),
        "PREPARE Zero>XY -> ZERO (XY mask)");

  /* ---- PREPARE Back(7) -> MENU (from Zero>XY(3): 4 SELECTs reach Back) ---- */
  press(&g_ui, KEY_SELECT); press(&g_ui, KEY_SELECT);
  press(&g_ui, KEY_SELECT); press(&g_ui, KEY_SELECT);
  press(&g_ui, KEY_BACK);              /* ENTER on Back -> MENU */
  check(ui_mode(&g_ui) == UI_MODE_MENU, "PREPARE Back -> MENU");

  /* ---- MENU: cursor on Prepare(1); wrap to Jog(0) then ENTER -> JOG ---- */
  press(&g_ui, KEY_SELECT);            /* Prepare -> Settings */
  press(&g_ui, KEY_SELECT);            /* Settings -> Back */
  press(&g_ui, KEY_SELECT);            /* Back -> Jog (wrap) */
  press(&g_ui, KEY_BACK);              /* ENTER on Jog -> JOG */
  check(ui_mode(&g_ui) == UI_MODE_JOG, "MENU wrap to Jog + ENTER -> JOG");

  /* ---- JOG: key release (KEY_NONE) is ignored — no spurious action ---- */
  int nrec_before = g_nrec;
  press(&g_ui, KEY_NONE);
  check(g_nrec == nrec_before, "JOG: KEY_NONE release emits no action");

  /* ---- JOG: axis key jogs with the default step (1.0 mm) ---- */
  press(&g_ui, KEY_X_PLUS);
  check(g_nrec >= 1 && g_recs[g_nrec-1].kind == UI_ACTION_JOG &&
        g_recs[g_nrec-1].axis == UI_AXIS_X && g_recs[g_nrec-1].sign == +1 &&
        g_recs[g_nrec-1].dist_mm == 1.0f,
        "JOG X+ -> JOG (X, +1, 1.0mm default step)");

  /* ---- JOG: STEP cycles the step size (1.0 -> 10.0) ---- */
  press(&g_ui, KEY_STEP);              /* step_idx 1 -> 2 (10 mm) */
  press(&g_ui, KEY_X_PLUS);
  check(g_nrec >= 1 && g_recs[g_nrec-1].kind == UI_ACTION_JOG &&
        g_recs[g_nrec-1].dist_mm == 10.0f,
        "JOG STEP then X+ -> dist 10.0mm");

  /* ---- JOG DRO: cursor on Zero(0); ENTER -> ZERO (all axes) ---- */
  press(&g_ui, KEY_BACK);              /* ENTER on Zero */
  check(g_nrec >= 1 && g_recs[g_nrec-1].kind == UI_ACTION_ZERO &&
        g_recs[g_nrec-1].zero_axes == UI_ZERO_ALL,
        "JOG ENTER(Zero) -> ZERO (all axes)");

  /* ---- SELECT now lands on Clear (available); ENTER -> ZERO_CLEAR ---- */
  press(&g_ui, KEY_SELECT);            /* Zero -> Clear */
  press(&g_ui, KEY_BACK);              /* ENTER on Clear */
  check(g_nrec >= 1 && g_recs[g_nrec-1].kind == UI_ACTION_ZERO_CLEAR,
        "JOG SELECT+ENTER(Clear) -> ZERO_CLEAR");

  /* ---- SELECT skips Clear (gone) -> Spindle; ENTER -> SPINDLE on ---- */
  press(&g_ui, KEY_SELECT);            /* -> Spindle (Clear skipped) */
  press(&g_ui, KEY_BACK);              /* ENTER */
  check(g_nrec >= 1 && g_recs[g_nrec-1].kind == UI_ACTION_SPINDLE &&
        g_recs[g_nrec-1].spindle_on == true,
        "JOG SELECT+ENTER(Spindle) -> SPINDLE on");

  /* ---- SELECT -> Back; ENTER -> MENU ---- */
  press(&g_ui, KEY_SELECT);            /* Spindle -> Back */
  press(&g_ui, KEY_BACK);              /* ENTER on Back */
  check(ui_mode(&g_ui) == UI_MODE_MENU, "JOG SELECT+ENTER(Back) -> MENU");

  /* ---- MENU: cursor on Jog(0); to Settings(2) then ENTER -> SETTINGS ---- */
  press(&g_ui, KEY_SELECT);            /* Jog -> Prepare */
  press(&g_ui, KEY_SELECT);            /* Prepare -> Settings */
  press(&g_ui, KEY_BACK);              /* ENTER on Settings -> SETTINGS */
  check(ui_mode(&g_ui) == UI_MODE_SETTINGS, "MENU SELECT+ENTER(Settings) -> SETTINGS");

  /* ---- SETTINGS: cursor on Jog Feed(0); X+ -> SETTINGS 1100 (1000+100) ---- */
  press(&g_ui, KEY_X_PLUS);
  check(g_nrec >= 1 && g_recs[g_nrec-1].kind == UI_ACTION_SETTINGS &&
        g_recs[g_nrec-1].setting_id == UI_SETTING_JOG_FEED &&
        g_recs[g_nrec-1].setting_value == 1100.0f,
        "SETTINGS X+ (Jog Feed) -> SETTINGS 1100");

  /* ---- Rendering: DRO shows axes; status bar shows page + SD ---- */
  fresh_ui();
  press(&g_ui, KEY_SELECT);            /* STATUS -> MENU */
  press(&g_ui, KEY_BACK);              /* MENU ENTER on Jog -> JOG */
  ui_status_t st;
  memset(&st, 0, sizeof(st));
  st.mstate = UI_MSTATE_JOG;
  st.wpos[UI_AXIS_X] = 1.5f;
  st.wpos[UI_AXIS_Y] = 2.5f;
  st.wpos[UI_AXIS_Z] = 3.5f;
  st.sd_inserted = true;
  ui_set_status(&g_ui, &st);
  g_rect_count = 0; g_text_count = 0; g_text_dump[0] = '\0';
  ui_draw(&g_ui);
  check(g_text_count > 0, "draw emits text");
  check(g_rect_count > 0, "draw emits rects (bg + status bar)");
  check(strstr(g_text_dump, "X") != NULL && strstr(g_text_dump, "Y") != NULL &&
        strstr(g_text_dump, "Z") != NULL,
        "DRO shows all three axes");
  check(strstr(g_text_dump, "+1.50") != NULL, "DRO shows the X delta value");
  check(strstr(g_text_dump, "Jog") != NULL, "status bar shows page (Jog)");
  check(strstr(g_text_dump, "SD") != NULL, "status bar shows SD inserted");

  printf("-- %d/%d checks passed --\n", g_checks - g_fail, g_checks);
  return g_fail ? 1 : 0;
}
