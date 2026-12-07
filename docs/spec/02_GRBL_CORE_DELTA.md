# 02 — Delta vs Upstream GRBL 1.1f

> Module-by-module comparison of the vendor binary against the pinned upstream clone
> (`genmitsu/grbl/`). Evidence column cites `analysis_output/` artifacts; **[FILL]** items
> are resolved in later passes.

## 1. Summary

The vendor firmware is a **ported + layered** GRBL: the motion-control core follows
upstream 1.1f structure (planner condition flags, status report mask, settings $0–$132),
but the serial report layer, M-code table, and the entire UI/update stack are vendor code.

## 2. Module table

| Upstream module | Vendor status | Notes / evidence |
|---|---|---|
| `gcode.c` | **Modified** | M7 unsupported (error 0x14); parser `FUN_08009584`; modal bytes match `PL_COND_FLAG_*`; program-end group M0/M2/M30. **[FILL: word/bit parsing deltas]** |
| `planner.c/h` | **Ported (stock-like)** | condition flags present; accel/junction math assumed stock. **[FILL]** |
| `motion_control.c` | **Ported** | assumed stock. **[FILL]** |
| `serial.c` / `protocol.c` | **Modified** | realtime set **redefined** vs upstream (ISR `FUN_080124FA` table in `07` §2); RX routed through mode word (`4`=realtime+parser, `1`=`?`-only). |
| `report.c` | **Modified** | vendor status fields per `07` §3 (states + MPos/WPos/Bf/FS/Pn/WCO/Ov; **Pn only when a limit is active** — live-confirmed); `$10=1` default trims fields; reports sent chunked. |
| `settings.c` / `eeprom.c` | **Ported, persistence TBD** | $0–$132 standard set; storage mechanism unknown (Q1). |
| `system.c` / `main.c` | **Vendor** | `FUN_0800BAE4` main: banner, settings load, menu-system init. |
| `jog.c`, `probe.c`, `limits.c` | **Ported** | assumed stock; UI uses `$J` jog + probe cycles. |
| `coolant_control.c` | **Vendor-ified** | flood bit drives PA11 via aux setter; mist (M7) removed. |
| `print.c` | **Modified** | vendor status strings. |
| — (no upstream equivalent) | **Vendor layers** | offline UI engine, SD updater (bootloader), spindle-stop SM, pump/relay driver, event processor `FUN_0800F49A`, state applier `FUN_0800F946`. |

## 3. Behavioral deltas that matter to users (stock → patched → rebuild)

1. **Spindle bits drive the air-assist pin** (stock): M3/M4 energize PA11. Patched v2:
   M3=relay off, M4=relay on, M8/M9 inert. Rebuild: configurable (`10` §4.1).
2. **M7 rejected** (stock) vs upstream supports mist. Rebuild: restore M7, route per config.
3. **Status report** adds vendor fields. Rebuild: keep upstream default; vendor format optional.
4. **Update path** SD-only. Rebuild: SD + `$B` ROM jump + optional host OTA.

## 4. Version/build metadata

- `[VER:ARM32 V3.2.20250319:]`, banners `Grbl 1.1f ['$' for help]` / `Grbl for ARM32` /
  `GRBL Controller V2`.
- `[OPT:VZL,35,254]` = build options (status-report buffer sizes 35/254, matching `$10=3`,
  `$130..` defaults).