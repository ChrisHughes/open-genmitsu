# Bench evidence log

Measurements backing spec/AGENTS claims (hard rule #1: evidence or it didn't happen).
Newest first. Each entry: date, method, raw capture, what it proves.

## 2026-12-07 — banner boot text captured on /dev/cu.usbserial-10 (12:09:30)

**Method:** SD update of `build/banner/firmware.bin` (1,156 B) via the stock
bootloader (Path A, `docs/flashing_runbook.md`), with
`python3 tools/bench/usb_probe.py mon` capturing the initial serial traffic.
The board has no reset button and CH340 DTR/RTS are unpopulated (spec `00` §7),
so the bootloader's jump-to-app right after the write is the capture trigger.

**Capture (owner-run, 2026-12-07 12:09:30, /dev/cu.usbserial-10 @ 115200):**

```
12:09:30 '=== open-genmitsu port-layer test ==='
12:09:30 'GD32F103 @ 72 MHz  |  USART1 115200 8N1'
12:09:30 'app slot 0x08006800  |  banner-test build'
12:09:30 'If you can read this, the SD flash chain works.'
12:09:30 'alive'
```

**Proves:** vendor bootloader (SD) → our app slot @0x08006800 → Reset_Handler →
SystemInit (HSE→PLL **72 MHz** — clean 115200 text rules out the 8 MHz HSI
fallback) → USART1 TX → CH340 → host. Full boot chain + SD onboarding path
validated end-to-end with our own image. (`alive` @ exactly 2.0 Hz separately
confirmed the SysTick/delay path; the image survived a power-cycle reboot.)

**Earlier same day (pre-capture observations):** `alive` heartbeat @ 2.0 Hz on
the already-running banner image; CH340 re-enumeration survived a board
power-cycle (same node name); one monitor crash (ENXIO) during a power-cycle
motivated the `usb_probe.py mon` link-loss hardening (uncommitted pending review).