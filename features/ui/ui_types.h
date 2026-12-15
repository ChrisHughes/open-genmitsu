/*
  ui_types.h — panel UI shared contract: types + injected seams (spec 19).

  This is the ONLY board-agnostic UI header. It is deliberately a *contract*,
  not an engine: plain type declarations + the render/action seam typedefs, so
  it costs essentially no flash. The concrete UI for a given board lives in a
  sibling folder (features/ui_panel3018/ for the 3018-ProVer-V2 / 3020 offline
  panel family) and shares only these types. Keeping the shared surface this
  thin is a deliberate size choice: no generic widget/layout engine, no
  per-board conditionals compiled in but unused (owner constraint, 2026-12-12).

  The UI core never touches ADC/GPIO/LCD/grbl: input arrives as ui_event_t,
  output leaves as ui_action_t through an injected callback, and screens are
  drawn through the injected render seam. The HAL binding wires the real
  keypad / LCD / grbl; the host test supplies mocks.

  Part of open-genmitsu. GPLv3.
*/
#ifndef UI_TYPES_H
#define UI_TYPES_H

#include <stdint.h>
#include <stdbool.h>
#include "keypad.h"   /* key_id_t — the panel's logical keys (single source) */

#ifdef __cplusplus
extern "C" {
#endif

/* ---- axes (X/Y/Z; order matches grbl's planner axes) ---- */
typedef enum { UI_AXIS_X = 0, UI_AXIS_Y, UI_AXIS_Z, UI_AXIS_COUNT } ui_axis_t;

/* ---- machine state (from grbl realtime) for the status bar (spec 19 §4) ---- */
typedef enum {
  UI_MSTATE_IDLE = 0,
  UI_MSTATE_RUN,
  UI_MSTATE_HOLD,
  UI_MSTATE_JOG,
  UI_MSTATE_ALARM,
} ui_machine_state_t;

/* ---- UI modes (spec 19 §3). The board folder's state machine switches on
   these; reserved slots keep transitions stable as P2-P4 land. TOOLS (ATC) is
   a compile-gated add-on (UI_ENABLE_ATC). UI_MODE_COUNT is the slot count. ---- */
typedef enum {
  UI_MODE_STATUS = 0,   /* home: status bar + hints                              */
  UI_MODE_MENU,         /* navigation hub                                        */
  UI_MODE_JOG,          /* Manual/DRO console (spec 19 §3b)                       */
  UI_MODE_PREPARE,      /* spindle / probe / zero / home / start (P2)             */
  UI_MODE_FILE,         /* SD browser (P3)                                        */
  UI_MODE_RUN,          /* SD run: progress / time / coords / status (M5)         */
  UI_MODE_CONFIRM,      /* SD job selected: name / size / start coords (M5)       */
  UI_MODE_DONE,         /* SD job finished: time taken + REPEAT/EXIT (M5)         */
  UI_MODE_SETTINGS,     /* settings editor (P4)                                   */
  UI_MODE_TOOLS,        /* ATC tool-change page (compile-gated, UI_ENABLE_ATC)    */
  UI_MODE_ALARM,        /* modal alarm overlay + recovery (P2)                    */
  UI_MODE_COUNT
} ui_mode_t;

/* ---- normalized input events (spec 19 §2). Every source becomes one of
   these; the UI core never sees raw ADC/GPIO. MPG / HOST extend this later. ---- */
typedef enum {
  UI_EVT_KEY = 0,   /* a panel key (key field = key_id_t)                      */
  UI_EVT_MPG,       /* future: MPG handwheel pulse (ledger A20)                */
  UI_EVT_HOST,      /* future: host-app message                                */
  UI_EVT_TICK,      /* periodic heartbeat (status refresh / hold-to-jog)       */
} ui_event_type_t;

typedef struct {
  ui_event_type_t type;
  key_id_t        key;   /* valid for UI_EVT_KEY */
} ui_event_t;

/* ---- machine settings (stock settings page, spec 19). The five values the
   vendor offline panel exposes; the board UI stores/relays them. ---- */
typedef enum {
  UI_SETTING_JOG_FEED = 0,     /* X/Y/Z jog movement speed (mm/min)  */
  UI_SETTING_SPINDLE_RPM,      /* spindle speed (S)                  */
  UI_SETTING_PROBE_FEED,       /* Z-probe movement speed (mm/min)    */
  UI_SETTING_PROBE_TOOL_HEIGHT,/* post-probe math (owner 2026-12-14):
                                  measured pad Z + this = spoilboard/bed
                                  height. Math offset only — not a motion limit */
  UI_SETTING_Z_RISE_HEIGHT,    /* post-probe math: subtracted for the
                                  clamps/fixtures the work is attached to */
  UI_SETTING_COUNT
} ui_setting_id_t;

typedef struct {
  float    jog_feed_mm_min;
  uint16_t spindle_rpm;
  float    probe_feed_mm_min;
  float    probe_tool_height_mm;
  float    z_rise_height_mm;
} ui_settings_t;

/* ---- actions emitted to the grbl adapter (spec 19 §5). The state machine
   stays grbl-free: it emits intent; a thin adapter maps it to $J= / G-code /
   realtime. KIND discriminates which payload fields are meaningful. ---- */
typedef enum {
  UI_ACTION_NONE = 0,
  UI_ACTION_JOG,         /* axis/sign/dist_mm/feed_mm_min  -> $J=G91 ...       */
  UI_ACTION_ZERO,        /* zero_axes mask               -> G92 (temp, home kept) */
  UI_ACTION_ZERO_CLEAR,  /* (no payload)                 -> G92.1 (back to WCS) */
  UI_ACTION_SPINDLE,     /* spindle_on/cw/rpm             -> M3 / M4 / M5      */
  UI_ACTION_GCODE,       /* gcode                          -> queue a line     */
  UI_ACTION_REALTIME,    /* realtime                       -> feed-hold/reset  */
  UI_ACTION_SETTINGS,    /* setting_id/setting_value       -> store/relay      */
  UI_ACTION_STATUS_REQ,  /* (no payload)                   -> send '?'         */
  UI_ACTION_UNLOCK,      /* (no payload)  RECOVERY: $X — never alarm-gated     */
  UI_ACTION_HOME,        /* (no payload)  RECOVERY/op: $H homing — E-stop-checked in glue */
  UI_ACTION_SD_OPEN,     /* sd_name       -> open + run an SD G-code file (M5)  */
  UI_ACTION_SD_STOP,     /* (no payload)  -> stop the running SD job             */
  UI_ACTION_SD_START,    /* sd_name       -> confirm + start the selected job    */
  UI_ACTION_SD_REPEAT,   /* sd_name       -> restart the same job (DONE screen)  */
  UI_ACTION_SD_EXIT,     /* (no payload)  -> leave the DONE screen               */
} ui_action_kind_t;

typedef enum { UI_RT_RESET = 0, UI_RT_FEED_HOLD } ui_realtime_t;

/* Zero-axis mask bits for UI_ACTION_ZERO (which axes the G92 sets). */
#define UI_ZERO_AXIS_X (1u << UI_AXIS_X)
#define UI_ZERO_AXIS_Y (1u << UI_AXIS_Y)
#define UI_ZERO_AXIS_Z (1u << UI_AXIS_Z)
#define UI_ZERO_ALL    (UI_ZERO_AXIS_X | UI_ZERO_AXIS_Y | UI_ZERO_AXIS_Z)

typedef struct {
  ui_action_kind_t kind;
  ui_axis_t      axis;         /* JOG: which axis                                */
  int            sign;         /* JOG: +1 / -1                                   */
  float          dist_mm;      /* JOG: step distance                             */
  float          feed_mm_min;  /* JOG: feed rate                                 */
  bool           spindle_on;   /* SPINDLE: desired on/off                        */
  bool           spindle_cw;   /* SPINDLE: true = CW (M3), false = CCW (M4)      */
  uint16_t       spindle_rpm;  /* SPINDLE: commanded S                           */
  ui_realtime_t  realtime;     /* REALTIME: which command                        */
  const char    *gcode;        /* GCODE: NUL-terminated line                     */
  uint8_t        zero_axes;    /* ZERO: bitmask of axes to zero                  */
  ui_setting_id_t setting_id;  /* SETTINGS: which setting                        */
  float          setting_value;/* SETTINGS: new value                            */
  const char    *sd_name;      /* SD_OPEN: 8.3 filename to open + run            */
} ui_action_t;

/* ---- status snapshot, filled by the HAL from grbl realtime (spec 19 §4).
   The status bar + the DRO readout render from this. ---- */
typedef struct {
  ui_machine_state_t mstate;
  float   mpos[UI_AXIS_COUNT];   /* machine position (mm)                        */
  float   wpos[UI_AXIS_COUNT];   /* work position = delta from zero (mm) — DRO   */
  float   wco[UI_AXIS_COUNT];    /* work coordinate offset (mm)                  */
  float   feed_mm_min;           /* current commanded feed                       */
  uint16_t spindle_rpm;          /* S                                            */
  bool    spindle_on;            /* M3/M4 active                                 */
  uint8_t override_pct;          /* feed override %                              */
  uint8_t limit_pins;            /* Pn limit-pin bitmask (spec 13 §2.1)          */
  bool    alarm;                 /* alarm latched                                */
  bool    estop_pressed;         /* physical E-stop pin engaged (active-low). The
                                    alarm overlay needs this to name the ACTUAL
                                    cause — a real e-stop vs any other alarm
                                    (probe / limit / hard-check) — instead of
                                    labelling every non-limit alarm "e-stop". */
  bool    sd_inserted;           /* SD card present (stock status-bar field)     */
  bool    homed;                 /* a homing cycle has completed since reset —
                                    drives the dynamic 4th hub tile (spec 19)   */
  bool    sd_mounted;            /* SD card mounted + a file list is live (M5)   */
  uint8_t sd_run_state;          /* sd_run_state_t of the active SD job (M5)     */
  uint8_t sd_run_percent;        /* 0..100 progress of the active SD job         */
  uint32_t sd_file_size;         /* selected/running file size, bytes (M5)       */
  uint32_t sd_elapsed_s;         /* elapsed run seconds (counts up) (M5)         */
  float   sd_start_pos[UI_AXIS_COUNT]; /* machine coords at job start (M5)      */
  float   sd_cur_pos[UI_AXIS_COUNT];   /* live machine coords during a job (M5) */
} ui_status_t;

/* ---- render seam (spec 19 §2): injected draw primitives over drivers/st7735.
   The HAL binds fill_rect -> st7735_fill_rect and text -> the (future) font
   renderer; the host test records them. Coordinates are panel pixels; color is
   RGB565 (the ST7735 COLMOD=0x05 format). ---- */
typedef struct {
  void (*fill_rect)(void *user, uint16_t x0, uint16_t y0,
                    uint16_t x1, uint16_t y1, uint16_t color);
  void (*text)(void *user, int16_t x, int16_t y, const char *s);
  void *user;
} ui_render_t;

/* ---- action seam: the UI calls this to emit an action (spec 19 §2/§5). ---- */
typedef void (*ui_action_fn)(void *user, const ui_action_t *action);

/* RGB565 colors used by the UI screens (status bar / menus / DRO). */
#define UI_COLOR_BLACK  0x0000u
#define UI_COLOR_WHITE  0xFFFFu
#define UI_COLOR_RED    0xF800u
#define UI_COLOR_GREEN  0x07E0u
#define UI_COLOR_BLUE   0x001Fu
#define UI_COLOR_YELLOW 0xFFE0u
#define UI_COLOR_CYAN   0x07FFu
#define UI_COLOR_GREY   0x7BEFu

#ifdef __cplusplus
}
#endif

#endif /* UI_TYPES_H */
