# 13 — Offline Controller UX: Current Behavior & Improvement Plan

> Maps the stock panel UI (from firmware strings + live captures) and defines the
> improved UX for open-genmitsu. The stock interface is the differentiator target.

## 1. Current behavior (stock)

See `06` §1/§1b for the evidence. Summary:

- **Status layer:** six fixed indicator fields (ALARM/HOLD/JOG/CHECK/DOOR/SLEEP), no
  numeric position on the banner; numbers appear only inside sub-screens.
- **Navigation:** flat `MENU` with text items; jog requires a `Jog Step:` setting first;
  zeroing is two entries (`Zero>XY`, `Zero>XYZ`); probe is a wizard with editable
  `Probe Feed:`, `Probe Tool Height:`, `Z Rise Height:`.
- **Error handling:** full-screen overlays (`Check Estop!`, `CHECK LIM!`, `Check Door`,
  `Sleeping`, `ALARM:` + `[MSG:*]`); E-stop spam repeats until cleared; unlock requires
  knowing `'$H'|'$X' to unlock` (serial-style hint on a keypad panel).
- **Update flow:** SD-only, text progress, deletes `firmware.bin` after success.
- **Known defects to beat:** vendor typos ("max rata", "aixs", "Initializins"); no
  `Pn:` visibility (limit state invisible); chunked status reports; homing-direction
  mismatch vs installed Z switch (vendor bug); no machine-state context in alarms.

## 2. Improvement plan (open-genmitsu panel)

1. **Persistent status bar:** state + MPos/WPos (toggle) + WCO + feed/spindle + override
   % + limit pins (Pn) always visible; alarm cause shown inline, not just a banner word.
2. **Alarm screen with recovery actions:** cause (E-stop / limit X / door / probe fail),
   what to do (release, `$X`, move off switch), one-key ack; never spam-replace the
   screen with repeated messages.
3. **Jog page:** axis select + live step size (0.1/1/10 mm), direction-aware arrows,
   hold-to-jog, feed readout; auto-suspend when a limit in the jog direction is active.
4. **Zero/probe as wizards with confirmation screens** (stock has no confirm step).
5. **Settings editor** grouped (machine / limits / spindle / safety) with sane vendor
   defaults preloaded (`08` §6) and validation; typo-free labels.
6. **Update screen:** show image version + checksum before write; USB-update status
   (G5) alongside SD; progress + rollback hint on failure.
7. **Host-link messages (G4):** panel renders guided-alignment steps sent by host apps.
8. **Keymap & backlight:** define keypad matrix (panel HW TBD), debounce, and backlight
   idle timeout; accessibility: high-contrast, larger glyphs, no more than 5-item pages.

## 3. Open inputs

## 1d. Display stack (2025-12-06)

- Panel display: **128×160 color TFT, likely ST7735 (SPI)**; six captured screens in
  `genmitsu/screens/` (menu, alarm variant, machine control, settings, SD list, job
  start). Bus: HC245 octal transceiver (PA6 = OE, PA7 = A1; other lines unmapped).
- Library reuse plan: identify the stock driver's traits (init sequence, font pack)
  from the firmware's LCD text driver (bootloader region) or from visual traits, then
  pin a permissive open-source driver (TFT_eSPI / Adafruit ST7735 class) + font pack
  instead of writing a new one.
- Keypad: buttons on the same ribbon; matrix unmapped (probe pending).

- Keypad matrix / display type: needs the physical panel (or a bench session with an LA
  on PB10/11 to capture the 9600-baud protocol live).
- Stock byte protocol: out of scope v1 (we define our own); capture optional for parity.