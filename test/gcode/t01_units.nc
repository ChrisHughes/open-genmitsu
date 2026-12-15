; =====================================================================
;  t01_units.nc — NO-MOTION protocol / units test  (START HERE — safest)
; ---------------------------------------------------------------------
;  Proves the wire + parse path end to end with ZERO motion: unit + modal
;  mode setup, a 1 s dwell, spindle off. If this runs without an alarm,
;  the G-code path (serial or SD) is healthy. Nothing moves — safe to run
;  with nothing on the table.
; =====================================================================
G21        ; mm units (G20 = inches)
G90        ; absolute distance mode
G17        ; XY plane selection
G40        ; cancel cutter-radius compensation
G49        ; cancel tool-length offset
G94        ; feed in mm/min
G4 P1      ; dwell 1 second
M5         ; spindle off — leave the machine in a clean state