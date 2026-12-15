; =====================================================================
;  t02_spindle.nc — SPINDLE test  (NO MOTION)
; ---------------------------------------------------------------------
;  Verifies spindle PWM (M3/M5). On this board M3/M4 ALSO drives the
;  air-assist / laser default output on PA11.
;
;  *** SAFETY ***
;   - Keep hands + hair clear of the bit / collet.
;   - If a laser module is fitted, NEVER look into the beam; the laser
;     fires with the spindle on this board's default air-assist mode.
;   - Adjust S to a speed your mount / bit can safely spin.
;  Nothing moves — the table can be clear.
; =====================================================================
G21        ; mm units
G90        ; absolute
M3 S3000   ; spindle CW @ 3000 RPM  <-- ADJUST S for your setup
G4 P3      ; run for 3 seconds
M5         ; spindle off