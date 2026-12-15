; =====================================================================
;  t03_xy.nc — XY MOTION test (small relative square at a safe Z)
; ---------------------------------------------------------------------
;  Tests XY interpolation + limit switches. Uses RELATIVE moves (G91) from
;  the post-home position so the distances are predictable.
;
;  *** READ BEFORE RUNNING — THIS MOVES THE MACHINE ***
;   1. HOME first (panel Home tile, or send $H). The moves are relative to
;      wherever homing leaves the axes.
;   2. VERIFY the Z lift (below, Z5) clears everything in the work area.
;   3. VERIFY a 10 mm X / Y excursion is clear of clamps, work, and travel
;      limits. ADJUST the distances if your setup is tighter.
;   4. Keep a hand on feed-hold / E-stop. Start with a LOW feed override.
;   5. Run t01 first to confirm the G-code path is healthy.
; =====================================================================
G21        ; mm
G91        ; RELATIVE moves (predictable from the home position)
G0 Z5 F300 ; lift Z +5 mm to a safe clearance   <-- ADJUST / VERIFY
G1 X10 F600; +10 mm X  at clearance             <-- ADJUST / VERIFY
G1 Y10     ; +10 mm Y
G1 X-10    ; -10 mm X  (back)
G1 Y-10    ; -10 mm Y  (back to start XY)
G0 Z-5     ; lower Z back to the start height   <-- ADJUST / VERIFY
G90        ; back to absolute distance mode
M5         ; spindle off