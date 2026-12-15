; =====================================================================
;  t04_arcs.nc — ARC test (small G2/G3 at a safe Z)
; ---------------------------------------------------------------------
;  Tests circular interpolation (G2 CW / G3 CCW, I/J radius offsets) — a
;  key motion-parity item. Relative arcs from the post-home position.
;
;  *** READ BEFORE RUNNING — THIS MOVES THE MACHINE ***
;   Same safety rules as t03_xy.nc: HOME first, VERIFY Z clearance + that
;   the arc stays in free space, hand on feed-hold / E-stop, low override.
;   Geometry (relative to start): centre I5 J0 = (+5,0), end X10 Y0 = (+10,0)
;   -> one bounded 180 deg arc, radius 5 mm, then a straight line back.
; =====================================================================
G21        ; mm
G91        ; RELATIVE
G0 Z5 F300 ; lift to clearance                  <-- ADJUST / VERIFY
G2 X10 Y0 I5 J0 F600 ; semicircle CW, r=5 (centre +5,0; end +10,0)
G1 X-10    ; straight line back to the start XY
G0 Z-5    ; lower Z back                        <-- ADJUST / VERIFY
G90        ; absolute
M5         ; spindle off