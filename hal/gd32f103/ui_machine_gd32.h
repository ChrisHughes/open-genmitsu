/*
  ui_machine_gd32.h — panel UI <-> grbl machine glue (panel milestone).

  Binds the board-agnostic panel UI (features/ui + ui_panel3018 + ui_adapter,
  via the ui_gd32 binding) to the live grbl core in the full firmware image.
  Everything runs on the port surface — grbl itself stays unmodified:

    clock:   the serial idle hook (serial_read()'s empty path = grbl's own
             idle spin), throttled by the DWT cycle counter (~20 ms keys,
             50 ms UI tick, 100 ms status refresh).
    output:  ui_adapter maps each ui_action_t to a G-code line injected
             through the RX ring (the host-input path — grbl's alarm lockout
             still applies) or to the EXEC flags grbl's RX ISR sets for
             0x18 / feed-hold / '?'.
    input:   sys.state + limit/E-stop pins + sys_position/sys.wco ->
             ui_status_t (DRO WPos uses grbl's report.c formula).

  SAFETY: this TU never moves the machine itself; it only feeds grbl's
  standard input paths. Alarm-state motion is dropped three times over:
  ui_emit_action (round 4c), the adapter path, and grbl's own STATE_ALARM
  lock. See ui_machine_gd32.c for the known limitations.

  Part of open-genmitsu. GPLv3.
*/
#ifndef UI_MACHINE_GD32_H
#define UI_MACHINE_GD32_H

#ifdef __cplusplus
extern "C" {
#endif

/* Bring up the panel UI against the live grbl core: DWT timebase, ui_gd32
   binding (keypad + render + action sink), and the serial idle hook. Call
   once from main AFTER board_init_io()/estop_init()/serial_init() and the
   settings load (it reads settings + pins for the first status snapshot).
   From then on the UI is driven by grbl's idle spin — no further calls
   needed; protocol_main_loop() needs no changes. */
void ui_machine_gd32_start(void);

#ifdef __cplusplus
}
#endif

#endif /* UI_MACHINE_GD32_H */