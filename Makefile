# Root Makefile — open-genmitsu lean firmware (GD32F103CBT6, 128 KB / 20 KB).
#
# Targets:
#   make test      build + run host unit tests (mocked HAL — no hardware)
#   make size      compile the grbl core for Cortex-M3 (-Os) and report flash
#                  usage vs the 96,256 B vendor-bootloader app slot
#   make banner    minimal boot+UART test firmware -> build/banner/firmware.bin
#                  (the artifact a user drops on the SD card as firmware.bin)
#   make firmware  full target build (requires the GD32 port layer — WIP;
#                  see docs/spec/10_REBUILD_ARCHITECTURE.md)
#   make clean
#
# Decision D-2 (docs/spec/12): grbl/ is a git submodule of gnea/grbl pinned at
# bfb67f0 (GRBL 1.1h+3) — an UNMODIFIED library; library sources live at
# grbl/grbl/ (upstream nests the library in its own grbl/ subdirectory). The
# MCU port surface (main/serial/stepper/eeprom) is replaced by hal/ + drivers/
# + features/ and the vendored AVR originals are excluded from the build.
# See docs/PROVENANCE_grbl.md.

# --- toolchains ---
# Project-local Arm GNU Toolchain (tools/setup-toolchain.sh -> toolchain/) takes
# precedence; fall back to PATH. The PATH fallback only works with a complete
# toolchain (newlib required) — homebrew's arm-none-eabi-gcc lacks newlib.
ARM_TC_DIR := $(firstword $(wildcard toolchain/arm-gnu-toolchain-*))
CC_HOST ?= cc
ifeq ($(ARM_TC_DIR),)
  CC_ARM ?= arm-none-eabi-gcc
  SZ_ARM ?= arm-none-eabi-size
  OBJCOPY_ARM ?= arm-none-eabi-objcopy
else
  CC_ARM ?= $(ARM_TC_DIR)/bin/arm-none-eabi-gcc
  SZ_ARM ?= $(ARM_TC_DIR)/bin/arm-none-eabi-size
  OBJCOPY_ARM ?= $(ARM_TC_DIR)/bin/arm-none-eabi-objcopy
endif

SLOT_BYTES := 96256          # app slot 0x08006800..0x0801DFFF (spec 00 §3)

# MCU-agnostic grbl core files that compile for ARM as-is (D-2: kept verbatim).
# The port surface (main/serial/stepper/eeprom) is excluded — we replace it.
# GRBL_CORE_GPIO_COMPAT are the pure-GPIO files that compile via the
# cpu_map_gd32.h compat layer (ledger A18). spindle_control is EXCLUDED — it is
# replaced by a native GD32 driver (ledger A19: its VARIABLE_SPINDLE path drives
# AVR timer registers that don't map to GD32 TIM1). system is EXCLUDED too — it
# is replaced by hal/gd32f103/system_gd32.c, a verbatim fork whose 8
# system_set/clear_exec_* critical-section handlers use a true Cortex-M3 PRIMASK
# save/restore (grbl's `SREG = sreg` byte store cannot write PRIMASK and would
# strand interrupts; see the fork header + avr_compat/avr/interrupt.h).
GRBL_CORE_PORTABLE := gcode jog motion_control nuts_bolts planner print \
                      protocol report settings
GRBL_CORE_GPIO_COMPAT := coolant_control limits probe
GRBL_CORE_OBJS := $(addprefix build/size/,$(addsuffix .o,$(GRBL_CORE_PORTABLE) $(GRBL_CORE_GPIO_COMPAT)))

# Board selection: the MCU port surface reads hal/board/<board>/board_config.h;
# the build picks the board via -I (v1 = 3018_prover_v2). cpu_map_gd32.h is
# force-included into every grbl TU so grbl's AVR cpu_map.h (hard-wired to
# CPU_MAP_ATMEGA328P in the unmodifiable config.h) is suppressed (ledger A18).
BOARD_DIR := hal/board/3018_prover_v2

# Board-variant defines — the build-permutation knob (see
# .github/workflows/firmware.yml). Injected into EVERY firmware compile so
# board_config.h sees one consistent value across all TUs; empty = the stock
# build. Example (the relay-board air-assist mod):
#   make firmware FW_BUILD=build/relay \
#     FW_VARIANT_FLAGS=-DBOARD_AIR_ASSIST_RELAY_REVERSE=1
FW_VARIANT_FLAGS ?=

# Base compile flags. The compile-only probes (size/stepper/spindle/serial/eeprom)
# use the *_PROBE variants below: they run `size` on their .o, which needs real
# machine text — LTO objects carry GIMPLE IR and `size` would misreport them (~0).
ARM_FLAGS_PROBE := -mcpu=cortex-m3 -mthumb -Os -std=gnu11 \
             -Ihal/gd32f103/avr_compat -Ihal/gd32f103 -I$(BOARD_DIR) -Igrbl/grbl \
             -include cpu_map_gd32.h $(FW_VARIANT_FLAGS)
# Size optimizations for linked images (owner 2026-12-15): LTO + per-function /
# per-data sections, so --gc-sections + LTO dead-code elimination reclaim unused
# code across translation units. Firmware image only — never the compile-only probes.
FW_SIZE_FLAGS := -flto -ffunction-sections -fdata-sections
ARM_FLAGS := $(ARM_FLAGS_PROBE) $(FW_SIZE_FLAGS)

# Diagnostic build flags — empty in release, so release objects are byte-identical.
#   FW_RT_FLAG : -DDBG_RATE_TRACE for the port surface (serial/stepper) — the
#                `firmware_rt` on-wire step-rate trace image (docs/spec/16).
#   FW_DBG_FLAG: -DDBG_RESET_TRACE for main_gd32.o only — the `firmware_dbg`
#                reset-trace image (defined down with that target).
FW_RT_FLAG :=

# Header dependencies so header-only changes trigger rebuilds. The elf rules
# compile several sources in ONE gcc invocation, so -MMD .d generation would
# scatter .d files into the source tree — use explicit wildcard deps instead.
HAL_HDRS   := $(wildcard hal/gd32f103/*.h) \
              $(wildcard hal/gd32f103/avr_compat/*.h) \
              $(wildcard hal/gd32f103/avr_compat/*/*.h)
BOARD_HDRS := $(wildcard hal/board/*/*.h)
GRBL_HDRS  := $(wildcard grbl/grbl/*.h)

.PHONY: all test size stepper spindle eeprom banner iotest spindletest paneltest firmware firmware_rt clean
all: test

# ---- host unit tests (mocked HAL) ----
build/test_air_assist: features/air_assist.c features/air_assist.h test/host/test_air_assist.c
	@mkdir -p build
	$(CC_HOST) -std=c11 -Wall -Wextra -Werror -O2 -g -Ifeatures \
	  -o $@ features/air_assist.c test/host/test_air_assist.c

build/test_gpio_pure: hal/gd32f103/gpio_gd32f103.c hal/gd32f103/gpio_gd32f103.h \
                     hal/gd32f103/gd32f103.h test/host/test_gpio_pure.c
	@mkdir -p build
	$(CC_HOST) -std=c11 -Wall -Wextra -Werror -O2 -g -Ihal/gd32f103 \
	  -o $@ hal/gd32f103/gpio_gd32f103.c test/host/test_gpio_pure.c

# cpu_map GPIO-compat pin-mapping logic (M2(a), ledger A18). Compiles the header
# for the host (board_config + gd32f103 are pure-macro, register-free) and checks
# the derived masks/bit positions against the resolved pin map.
build/test_cpu_map: hal/gd32f103/cpu_map_gd32.h hal/gd32f103/gd32f103.h \
                    hal/board/3018_prover_v2/board_config.h test/host/test_cpu_map.c
	@mkdir -p build
	$(CC_HOST) -std=c11 -Wall -Wextra -Werror -O2 -g \
	  -Ihal/gd32f103 -Ihal/board/3018_prover_v2 \
	  -o $@ test/host/test_cpu_map.c

# GD32 native stepper engine timing math (M2(b)). Dependency-free header —
# host-only, no grbl/AVR deps; the engine's hardware layer is bench-verified
# separately in M2(b)/(c).
build/test_stepper_gd32: hal/gd32f103/stepper_gd32.h test/host/test_stepper_gd32.c
	@mkdir -p build
	$(CC_HOST) -std=c11 -Wall -Wextra -Werror -O2 -g -Ihal/gd32f103 \
	  -o $@ test/host/test_stepper_gd32.c

# GD32 native spindle driver pure math (M2(c), ledger A19). Dependency-free
# header (grbl PWM model + TIM1 geometry); host-only, no grbl/AVR deps. Uses
# floor() -> link libm (-lm).
build/test_spindle_gd32: hal/gd32f103/spindle_gd32.h test/host/test_spindle_gd32.c
	@mkdir -p build
	$(CC_HOST) -std=c11 -Wall -Wextra -Werror -O2 -g -Ihal/gd32f103 \
	  -o $@ test/host/test_spindle_gd32.c -lm

# GD32 host-serial port (M2(c)). Compiles the REAL serial_gd32.c (grbl serial.c
# ring buffer + GD32 USART1 ISRs) against the avr_compat shims + a RAM-backed
# register stub; exercises ring buffer + realtime dispatch + TX streaming.
build/test_serial_gd32: hal/gd32f103/serial_gd32.c hal/gd32f103/serial_gd32.h \
                        hal/gd32f103/gd32f103.h test/host/test_serial_gd32.c
	@mkdir -p build
	$(CC_HOST) -std=c11 -Wall -Wextra -O2 -g \
	  -DOG_TEST_REGISTER_BASE_RELOCATE \
	  -Ihal/gd32f103/avr_compat -Ihal/gd32f103 -Ihal/board/3018_prover_v2 -Igrbl/grbl \
	  -include hal/gd32f103/cpu_map_gd32.h \
	  -o $@ test/host/test_serial_gd32.c hal/gd32f103/serial_gd32.c -lm

# GD32 E-stop path (EXTI line 2 on PB2). Compiles the REAL estop_gd32.c
# (estop_init + the EXTI2 vector) against the avr_compat shims + a RAM-backed
# EXTI/AFIO/NVIC register stub (register relocation); verifies the E-stop
# arming: port select, rising edge, interrupt enable, stale-pending clear, NVIC.
build/test_estop_gd32: test/host/test_estop_gd32.c hal/gd32f103/estop_gd32.c \
                       hal/gd32f103/estop_gd32.h hal/gd32f103/gd32f103.h
	@mkdir -p build
	$(CC_HOST) -std=c11 -Wall -Wextra -O2 -g \
	  -DOG_TEST_REGISTER_BASE_RELOCATE \
	  -Ihal/gd32f103/avr_compat -Ihal/gd32f103 -Ihal/board/3018_prover_v2 -Igrbl/grbl \
	  -include hal/gd32f103/cpu_map_gd32.h \
	  -o $@ test/host/test_estop_gd32.c hal/gd32f103/estop_gd32.c -lm

# MPG pendant decode core (features/mpg) — pure quadrature + selection-dial
# decode; host-testable with no hardware/register stubs (MPG discovery,
# 2026-12-12). The GD32 glue (mpg_gd32.c) is NOT host-compiled here: its ISR
# body is Cortex-M-gated and its register programming mirrors the already-
# tested estop pattern; the decode logic it calls lives in features/mpg.
build/test_mpg: test/host/test_mpg.c features/mpg/mpg.c features/mpg/mpg.h
	@mkdir -p build
	$(CC_HOST) -std=c11 -Wall -Wextra -Werror -O2 -g -Ifeatures/mpg \
	  -o $@ test/host/test_mpg.c features/mpg/mpg.c

# GD32 settings/EEPROM persistence (M2(c), spec 08 §4). Compiles the REAL
# eeprom_gd32.c (grbl eeprom byte API over a page-buffered flash mirror) against
# stubbed flash_gd32 functions backed by a RAM model of the 1 KB settings page;
# exercises byte access, verbatim checksum blocks, commit/erase/program, and
# round-trip. No register relocation (uses the real 0x0801E000 page address).
build/test_eeprom_gd32: hal/gd32f103/eeprom_gd32.c hal/gd32f103/eeprom_gd32.h hal/gd32f103/flash_gd32.h test/host/test_eeprom_gd32.c
	@mkdir -p build
	$(CC_HOST) -std=c11 -Wall -Wextra -O2 -g -Ihal/gd32f103 -Igrbl/grbl -o $@ test/host/test_eeprom_gd32.c hal/gd32f103/eeprom_gd32.c

# 3018-ProVer-V2 machine default block (M2(c), spec 08 §5/§6). Compiles the
# REAL board_defaults.c against stubbed grbl settings globals (settings,
# GENERIC defaults, write_global_settings counter); verifies generic-detect,
# seed correctness, idempotence, user-tweak immunity, $RST=* re-seed.
build/test_board_defaults: hal/board/3018_prover_v2/board_defaults.c \
                           hal/board/3018_prover_v2/board_defaults.h \
                           test/host/test_board_defaults.c
	@mkdir -p build
	$(CC_HOST) -std=gnu11 -Wall -Wextra -O2 -g \
	  -Ihal/gd32f103/avr_compat -Ihal/gd32f103 -Ihal/board/3018_prover_v2 -Igrbl/grbl \
	  -include hal/gd32f103/cpu_map_gd32.h \
	  -o $@ test/host/test_board_defaults.c hal/board/3018_prover_v2/board_defaults.c

# sd_gd32.c CRC helpers (pure arithmetic). The only external deps of sd_gd32.c
# are the spi2_* API, stubbed in the test so it links on the host (the
# test_eeprom_gd32 pattern). Regression-guards the CRC-7 feedback bit (crc>>6).
build/test_sd_crc: hal/gd32f103/sd_gd32.c hal/gd32f103/sd_gd32.h test/host/test_sd_crc.c
	@mkdir -p build
	$(CC_HOST) -std=c11 -Wall -Wextra -O2 -g -Ihal/gd32f103 -o $@ test/host/test_sd_crc.c hal/gd32f103/sd_gd32.c

# Read-only FAT layer (offline-controller SD milestone). sd_fat.c is PURE (no
# register/GPIO/board deps; the disk is an injected read callback), so it runs on
# the host against malloc'd RAM-disk images: FAT12/16/32 mount + root enumerate
# + case-insensitive open + multi-cluster chain read + bad-image rejection.
build/test_sd_fat: drivers/sd_fat/sd_fat.c drivers/sd_fat/sd_fat.h test/host/test_sd_fat.c
	@mkdir -p build
	$(CC_HOST) -std=gnu11 -Wall -Wextra -O2 -g -Idrivers/sd_fat \
	  -o $@ test/host/test_sd_fat.c drivers/sd_fat/sd_fat.c

# ST7735S pure LCD driver (offline-panel milestone). st7735.c is PURE (no
# register/GPIO/board deps; the SPI bus + CS/DC are injected callbacks), so it
# runs on the host against a recording mock: init command stream, CASET/RASET
# window addressing, RAMWR fill streaming + chunking, RGB565 encoding.
build/test_st7735: drivers/st7735/st7735.c drivers/st7735/st7735.h test/host/test_st7735.c
	@mkdir -p build
	$(CC_HOST) -std=c11 -Wall -Wextra -O2 -g -Idrivers/st7735 \
	  -o $@ test/host/test_st7735.c drivers/st7735/st7735.c

# ST7735S text renderer (5x7 font + draw_text). Pure + host-testable: pixels
# leave through an injected fill_rect callback (recording mock), no HW deps.
build/test_st7735_text: drivers/st7735/st7735_text.c drivers/st7735/st7735_text.h \
               drivers/st7735/st7735.h test/host/test_st7735_text.c
	@mkdir -p build
	$(CC_HOST) -std=c11 -Wall -Wextra -Werror -O2 -g -Idrivers/st7735 \
	  -o $@ test/host/test_st7735_text.c drivers/st7735/st7735_text.c

# Panel analog keypad ladder decode (offline-panel milestone). keypad.c is PURE
# (no register/GPIO/board deps; the ladder table is injected), so it runs on the
# host against the board's measured tap table (board_panel.h): each tap decodes
# to its key, and mid-gap / out-of-range readings decode to KEY_NONE.
build/test_keypad: features/keypad.c features/keypad.h \
                   hal/board/3018_prover_v2/board_panel.h test/host/test_keypad.c
	@mkdir -p build
	$(CC_HOST) -std=c11 -Wall -Wextra -O2 -g -Ifeatures -Ihal/board/3018_prover_v2 \
	  -o $@ test/host/test_keypad.c features/keypad.c

# Panel UI state machine (spec 19). Thin board-agnostic core (features/ui/) +
# the concrete 3018 panel board module (features/ui_panel3018/). Both are PURE
# (no register/GPIO/board/grbl deps; the render + action seams are injected), so
# they run on the host against recording mocks: mode transitions, the DRO
# keymap's action emissions, menu/prepare/settings navigation, status-bar/DRO.
build/test_ui: features/ui/ui_types.h features/ui/ui.h features/ui/ui.c \
               features/motion_gate/motion_gate.h features/motion_gate/motion_gate.c \
               features/ui_panel3018/ui_panel3018.h features/ui_panel3018/ui_panel3018.c \
               test/host/test_ui.c
	@mkdir -p build
	$(CC_HOST) -std=c11 -Wall -Wextra -Werror -O2 -g -Ifeatures -Ifeatures/ui -Ifeatures/ui_panel3018 -Ifeatures/motion_gate \
	  -o $@ test/host/test_ui.c features/ui/ui.c features/motion_gate/motion_gate.c features/ui_panel3018/ui_panel3018.c

# Panel UI <-> grbl adapter (panel milestone). Pure functions by design: the
# REAL ui_adapter.c compiles standalone (no grbl, no hardware); covers every
# action mapping, the integer-only formatter, the state priority mapping, and
# the status assembly (WPos formula + E-stop override + NaN guards).
build/test_ui_adapter: features/ui_adapter/ui_adapter.h features/ui_adapter/ui_adapter.c \
                       test/host/test_ui_adapter.c
	@mkdir -p build
	$(CC_HOST) -std=c11 -Wall -Wextra -Werror -O2 -g -Ifeatures -Ifeatures/ui -Ifeatures/ui_adapter \
	  -o $@ test/host/test_ui_adapter.c features/ui_adapter/ui_adapter.c

# Motion-permission gate (architectural seam fix, owner 2026-12-14). Pure
# functions: the REAL motion_gate.c compiles standalone (no grbl, no hardware);
# covers the alarm-lockout policy (motion intents dropped while the lockout is
# up, recovery/non-motion pass), the gated emit, and null safety - the single
# source of truth shared by ui_emit_action + the MPG.
build/test_motion_gate: features/motion_gate/motion_gate.h features/motion_gate/motion_gate.c \
                        test/host/test_motion_gate.c
	@mkdir -p build
	$(CC_HOST) -std=c11 -Wall -Wextra -Werror -O2 -g -Ifeatures -Ifeatures/ui -Ifeatures/motion_gate \
	  -o $@ test/host/test_motion_gate.c features/motion_gate/motion_gate.c
# SD job-run engine (M5 increment 1, owner 2026-12-14). Pure + host-testable:
# the REAL sd_run.c compiles standalone (no grbl, no hardware, no sd_fat — every
# I/O op is injected), so it runs against a RAM "file" with a simulated RX ring:
# line splitting (LF/CRLF/no-trailing-newline/long line), comment + blank skip,
# ring flow control (hold when full, resume on drain), and the state machine
# (RUNNING/DONE/STOPPED/ERROR).
build/test_sd_run: features/sd_run/sd_run.h features/sd_run/sd_run.c \
                   test/host/test_sd_run.c
	@mkdir -p build
	$(CC_HOST) -std=c11 -Wall -Wextra -Werror -O2 -g -Ifeatures/sd_run \
	  -o $@ test/host/test_sd_run.c features/sd_run/sd_run.c
test: build/test_air_assist build/test_gpio_pure build/test_cpu_map build/test_stepper_gd32 build/test_spindle_gd32 build/test_serial_gd32 build/test_eeprom_gd32 build/test_board_defaults build/test_estop_gd32 build/test_mpg build/test_sd_fat build/test_sd_crc build/test_st7735 build/test_st7735_text build/test_keypad build/test_ui build/test_ui_adapter build/test_motion_gate build/test_sd_run
	@echo "== running host unit tests =="
	@./build/test_air_assist
	@./build/test_gpio_pure
	@./build/test_cpu_map
	@./build/test_stepper_gd32
	@./build/test_spindle_gd32
	@./build/test_serial_gd32
	@./build/test_eeprom_gd32
	@./build/test_board_defaults
	@./build/test_estop_gd32
	@./build/test_mpg
	@./build/test_sd_fat
	@./build/test_sd_crc
	@./build/test_st7735
	@./build/test_st7735_text
	@./build/test_keypad
	@./build/test_ui
	@./build/test_ui_adapter
	@./build/test_motion_gate
	@./build/test_sd_run

# ---- ARM core size probe (compile-only; validates the lean budget) ----
build/size/%.o: grbl/grbl/%.c $(GRBL_HDRS) $(HAL_HDRS)
	@mkdir -p build/size
	$(CC_ARM) $(ARM_FLAGS_PROBE) -c $< -o $@

size: $(GRBL_CORE_OBJS)
	@echo "== grbl 1.1h core compiled for Cortex-M3 (-Os) =="
	@$(SZ_ARM) $(GRBL_CORE_OBJS) | awk 'NR>1 && $$1~/^[0-9]+$$/{t+=$$1;d+=$$2;b+=$$3} END{print "  portable core text+data: " (t+d) " B  (+" b " B .bss RAM)"}'
	@echo "  = 10 portable + 3 GPIO files via cpu_map_gd32.h compat (A18)."
	@echo "  spindle_control REPLACED natively (A19); system FORKED to system_gd32.c (critical-section PRIMASK fix); port surface (main/serial/"
	@echo "  stepper/eeprom) replaced in M2(b/c)."
	@echo "  app-slot budget: $(SLOT_BYTES) B  (core only; + port layer + features)"

# ---- Native stepper engine compile probe (M2(b)) ----
# Compiles hal/gd32f103/stepper_gd32.c for Cortex-M3 (grbl headers + the
# cpu_map_gd32.h force-include) to validate the motion-critical port against the
# real toolchain. COMPILE-ONLY: the symbols it references that live outside this
# TU (spindle_set_speed / spindle_compute_pwm_value [native spindle, A19], delay_ms,
# planner/system/settings globals) link in M2(c) with the full port surface.
build/size/stepper_gd32.o: hal/gd32f103/stepper_gd32.c $(GRBL_HDRS) $(HAL_HDRS) $(BOARD_HDRS)
	@mkdir -p build/size
	$(CC_ARM) $(ARM_FLAGS_PROBE) -c $< -o $@

stepper: build/size/stepper_gd32.o
	@echo "== native stepper engine (M2(b)) compiled for Cortex-M3 (-Os) =="
	@$(SZ_ARM) build/size/stepper_gd32.o
	@echo "  compile-only; links with the port surface + native spindle (A19) in M2(c)."

# ---- Native spindle driver compile probe (M2(c), ledger A19) ----
# Compiles the native spindle port against the real toolchain. spindle_gd32.c is
# the grbl-facing driver (grbl headers + the cpu_map_gd32.h force-include);
# spindle_hw_gd32.c is the grbl-free TIM1/PA8 hardware layer (compiled with the
# port-layer flags — no grbl — it links into BOTH the bench image and firmware).
# COMPILE-ONLY: spindle_init is called by main (M2(c)); the grbl spindle_control.h
# API it implements links with the stepper + port surface.
build/size/spindle_gd32.o: hal/gd32f103/spindle_gd32.c $(GRBL_HDRS) $(HAL_HDRS) $(BOARD_HDRS)
	@mkdir -p build/size
	$(CC_ARM) $(ARM_FLAGS_PROBE) -c $< -o $@

# grbl-free hardware layer: port-layer flags only (no grbl force-include).
SPINDLE_HW_FLAGS_PROBE := -mcpu=cortex-m3 -mthumb -Os -std=gnu11 -g \
                    -Ihal/gd32f103 -I$(BOARD_DIR)
SPINDLE_HW_FLAGS := $(SPINDLE_HW_FLAGS_PROBE) $(FW_SIZE_FLAGS)
build/size/spindle_hw_gd32.o: hal/gd32f103/spindle_hw_gd32.c $(HAL_HDRS) $(BOARD_HDRS)
	@mkdir -p build/size
	$(CC_ARM) $(SPINDLE_HW_FLAGS_PROBE) -c $< -o $@

spindle: build/size/spindle_gd32.o build/size/spindle_hw_gd32.o
	@echo "== native spindle driver (M2(c)/A19) compiled for Cortex-M3 (-Os) =="
	@$(SZ_ARM) build/size/spindle_gd32.o build/size/spindle_hw_gd32.o
	@echo "  compile-only; spindle_init is wired by main in M2(c)."
	@echo "  spindle_hw_gd32.o = grbl-free TIM1/PA8 layer (shared with spindletest)."

# ---- Host-serial port compile probe (M2(c)) ----
# serial_gd32.c = grbl serial.c ring buffer + GD32 USART1 RX/TX ISRs (grbl
# headers + cpu_map_gd32.h force-include). COMPILE-ONLY: serial_init/serial_*
# link with the port surface; avr_isr_SERIAL_RX/UDRE are wired by the startup
# vector table. uart1_init (reused) lives in uart_gd32f103.c (port-layer flags).
build/size/serial_gd32.o: hal/gd32f103/serial_gd32.c $(GRBL_HDRS) $(HAL_HDRS) $(BOARD_HDRS)
	@mkdir -p build/size
	$(CC_ARM) $(ARM_FLAGS_PROBE) -c $< -o $@

serial: build/size/serial_gd32.o
	@echo "== host-serial port (M2(c)) compiled for Cortex-M3 (-Os) =="
	@$(SZ_ARM) build/size/serial_gd32.o
	@echo "  compile-only; avr_isr_SERIAL_RX/UDRE wired by startup vector table."

# ---- Settings/EEPROM persistence compile probe (M2(c), spec 08 §4) ----
# eeprom_gd32.c = grbl eeprom byte API over a page-buffered flash mirror (needs
# grbl's eeprom.h); flash_gd32.c = FMC driver (port-layer, no grbl). Compiled
# with port-layer flags + -Igrbl/grbl, NOT the cpu_map_gd32.h force-include
# (neither file uses the pin map). COMPILE-ONLY: eeprom_gd32_init/commit are
# wired by main in task_0006.
EEPROM_FLAGS_PROBE := -mcpu=cortex-m3 -mthumb -Os -std=gnu11 -g -Ihal/gd32f103 -I$(BOARD_DIR) -Igrbl/grbl
EEPROM_FLAGS := $(EEPROM_FLAGS_PROBE) $(FW_SIZE_FLAGS)
build/size/eeprom_gd32.o: hal/gd32f103/eeprom_gd32.c $(GRBL_HDRS) $(HAL_HDRS) $(BOARD_HDRS)
	@mkdir -p build/size
	$(CC_ARM) $(EEPROM_FLAGS_PROBE) -c $< -o $@

build/size/flash_gd32.o: hal/gd32f103/flash_gd32.c $(HAL_HDRS) $(BOARD_HDRS)
	@mkdir -p build/size
	$(CC_ARM) $(EEPROM_FLAGS_PROBE) -c $< -o $@

eeprom: build/size/eeprom_gd32.o build/size/flash_gd32.o
	@echo "== settings/EEPROM persistence (M2(c), spec 08 §4) compiled for Cortex-M3 (-Os) =="
	@$(SZ_ARM) build/size/eeprom_gd32.o build/size/flash_gd32.o
	@echo "  compile-only; eeprom_gd32_init/commit wired by main (task_0006)."

# ---- banner test firmware (minimal boot+UART; proves the SD flash chain) ----
BANNER_LDS   := hal/gd32f103/gd32f103_app.ld
BANNER_BUILD := build/banner
BANNER_SRCS  := hal/gd32f103/startup_gd32f103.s \
                hal/gd32f103/system_gd32f103.c \
                hal/gd32f103/uart_gd32f103.c \
                test/banner_main.c
BANNER_FLAGS := -mcpu=cortex-m3 -mthumb -Os -std=gnu11 -g -Ihal/gd32f103

$(BANNER_BUILD)/firmware.elf: $(BANNER_SRCS) $(BANNER_LDS) $(HAL_HDRS)
	@mkdir -p $(BANNER_BUILD)
	$(CC_ARM) $(BANNER_FLAGS) -T$(BANNER_LDS) $(BANNER_SRCS) \
	  --specs=nano.specs -Wl,--gc-sections -Wl,-Map,$(BANNER_BUILD)/firmware.map \
	  -Wl,--print-memory-usage -o $@
	$(OBJCOPY_ARM) -O binary $@ $(BANNER_BUILD)/firmware.bin
	$(SZ_ARM) $@

banner: $(BANNER_BUILD)/firmware.elf
	@echo "== banner test firmware =="
	@echo "  artifact: $(BANNER_BUILD)/firmware.bin  (drop on SD as firmware.bin)"
	@sz=$$(stat -f%z $(BANNER_BUILD)/firmware.bin 2>/dev/null || echo 0); \
	echo "  size: $$sz B / $(SLOT_BYTES) B slot"; \
	if [ "$$sz" -le "$(SLOT_BYTES)" ]; then echo "  FITS app slot"; else echo "  OVER BUDGET"; fi

# ---- IO test firmware (M1: GPIO layer + pin-map validation; bench T3 partial) ----
IOTEST_BUILD  := build/iotest
IOTEST_SRCS   := hal/gd32f103/startup_gd32f103.s \
                 hal/gd32f103/system_gd32f103.c \
                 hal/gd32f103/uart_gd32f103.c \
                 hal/gd32f103/gpio_gd32f103.c \
                 hal/board/3018_prover_v2/board_init.c \
                 test/iotest_main.c
IOTEST_FLAGS  := -mcpu=cortex-m3 -mthumb -Os -std=gnu11 -g \
                 -Ihal/gd32f103 -Ihal/board/3018_prover_v2

$(IOTEST_BUILD)/firmware.elf: $(IOTEST_SRCS) $(BANNER_LDS) $(HAL_HDRS) $(BOARD_HDRS)
	@mkdir -p $(IOTEST_BUILD)
	$(CC_ARM) $(IOTEST_FLAGS) -T$(BANNER_LDS) $(IOTEST_SRCS) \
	  --specs=nano.specs -Wl,--gc-sections -Wl,-Map,$(IOTEST_BUILD)/firmware.map \
	  -Wl,--print-memory-usage -o $@
	$(OBJCOPY_ARM) -O binary $@ $(IOTEST_BUILD)/firmware.bin
	$(SZ_ARM) $@

iotest: $(IOTEST_BUILD)/firmware.elf
	@echo "== IO test firmware (M1) =="
	@echo "  artifact: $(IOTEST_BUILD)/firmware.bin  (drop on SD as firmware.bin)"
	@sz=$$(stat -f%z $(IOTEST_BUILD)/firmware.bin 2>/dev/null || echo 0); \
	echo "  size: $$sz B / $(SLOT_BYTES) B slot"; \
	if [ "$$sz" -le "$(SLOT_BYTES)" ]; then echo "  FITS app slot"; else echo "  OVER BUDGET"; fi

# ---- Spindle/laser PWM bench test firmware (M2(c): TIM1 hardware validation) ----
# Minimal bootable image: safe pin bring-up + the REAL spindle hardware init
# (spindle_gd32_hw_init) + serial duty control. No grbl, no motion. Validates the
# 1 kHz carrier / MOE / polarity on the bench (owner 2026-12-08: real-hardware
# test, not a scope). Drop build/spindletest/firmware.bin on the SD as firmware.bin.
SPINDLETEST_BUILD  := build/spindletest
SPINDLETEST_FLAGS  := -mcpu=cortex-m3 -mthumb -Os -std=gnu11 -g \
                      -Ihal/gd32f103 -I$(BOARD_DIR)
SPINDLETEST_SRCS   := hal/gd32f103/startup_gd32f103.s \
                     hal/gd32f103/system_gd32f103.c \
                     hal/gd32f103/uart_gd32f103.c \
                     hal/gd32f103/gpio_gd32f103.c \
                     hal/gd32f103/spindle_hw_gd32.c \
                     hal/board/3018_prover_v2/board_init.c \
                     test/spindletest_main.c

$(SPINDLETEST_BUILD)/firmware.elf: $(SPINDLETEST_SRCS) $(BANNER_LDS) $(HAL_HDRS) $(BOARD_HDRS)
	@mkdir -p $(SPINDLETEST_BUILD)
	$(CC_ARM) $(SPINDLETEST_FLAGS) -T$(BANNER_LDS) $(SPINDLETEST_SRCS) \
	  --specs=nano.specs -Wl,--gc-sections -Wl,-Map,$(SPINDLETEST_BUILD)/firmware.map \
	  -Wl,--print-memory-usage -o $@
	$(OBJCOPY_ARM) -O binary $@ $(SPINDLETEST_BUILD)/firmware.bin
	$(SZ_ARM) $@

spindletest: $(SPINDLETEST_BUILD)/firmware.elf
	@echo "== spindle/laser PWM bench test firmware (M2(c)) =="
	@echo "  artifact: $(SPINDLETEST_BUILD)/firmware.bin  (drop on SD as firmware.bin)"
	@sz=$$(stat -f%z $(SPINDLETEST_BUILD)/firmware.bin 2>/dev/null || echo 0); \
	echo "  size: $$sz B / $(SLOT_BYTES) B slot"; \
	if [ "$$sz" -le "$(SLOT_BYTES)" ]; then echo "  FITS app slot"; else echo "  OVER BUDGET"; fi

# ---- Stepper step-path bench test firmware (M2(b): step-chain isolation) ----
# Minimal bootable image: safe pin bring-up + a DIRECT TIM2 step-rate / TIM3
# pulse-width one-shot + serial axis/rate/dir/enable control. No grbl, no
# planner, no settings. Isolates the step signal chain (opto+NE555) + TB67S109A
# driver + enable rail from grbl motion logic to localize the "inverse-feed /
# ~30 Hz jitter, steppers barely move" symptom (spec 16 clean-room review). Drop
# build/steptest/firmware.bin on the SD as firmware.bin.
STEPPLETEST_BUILD  := build/steptest
STEPPLETEST_FLAGS  := -mcpu=cortex-m3 -mthumb -Os -std=gnu11 -g \
                      -Ihal/gd32f103 -I$(BOARD_DIR)
STEPPLETEST_SRCS   := hal/gd32f103/startup_gd32f103.s \
                     hal/gd32f103/system_gd32f103.c \
                     hal/gd32f103/uart_gd32f103.c \
                     hal/gd32f103/gpio_gd32f103.c \
                     hal/board/3018_prover_v2/board_init.c \
                     test/steptest_main.c

$(STEPPLETEST_BUILD)/firmware.elf: $(STEPPLETEST_SRCS) $(BANNER_LDS) $(HAL_HDRS) $(BOARD_HDRS)
	@mkdir -p $(STEPPLETEST_BUILD)
	$(CC_ARM) $(STEPPLETEST_FLAGS) -T$(BANNER_LDS) $(STEPPLETEST_SRCS) \
	  --specs=nano.specs -Wl,--gc-sections -Wl,-Map,$(STEPPLETEST_BUILD)/firmware.map \
	  -Wl,--print-memory-usage -o $@
	$(OBJCOPY_ARM) -O binary $@ $(STEPPLETEST_BUILD)/firmware.bin
	$(SZ_ARM) $@

steptest: $(STEPPLETEST_BUILD)/firmware.elf
	@echo "== stepper step-path bench test firmware =="
	@echo "  artifact: $(STEPPLETEST_BUILD)/firmware.bin  (drop on SD as firmware.bin)"
	@sz=$$(stat -f%z $(STEPPLETEST_BUILD)/firmware.bin 2>/dev/null || echo 0); \
	echo "  size: $$sz B / $(SLOT_BYTES) B slot"; \
	if [ "$$sz" -le "$(SLOT_BYTES)" ]; then echo "  FITS app slot"; else echo "  OVER BUDGET"; fi

# ---- SD-read bench test firmware (offline-controller milestone) ----
# Minimal bootable image: UART + SPI2 + sd_gd32 (read-only) + the pure read-only
# FAT layer; enumerates the card's root directory to serial. No grbl, no motion,
# no board IO init, no SD write path. Validates the SD-read half before the LCD /
# key work (blocked on the panel pin-map, ledger A13). Drop
# build/sdtest/firmware.bin on the SD as firmware.bin.
SDTEST_BUILD  := build/sdtest
SDTEST_FLAGS  := -mcpu=cortex-m3 -mthumb -Os -std=gnu11 -g \
                 -Ihal/gd32f103 -I$(BOARD_DIR) -Idrivers/sd_fat
SDTEST_SRCS   := hal/gd32f103/startup_gd32f103.s \
                 hal/gd32f103/system_gd32f103.c \
                 hal/gd32f103/uart_gd32f103.c \
                 hal/gd32f103/gpio_gd32f103.c \
                 hal/gd32f103/spi_gd32.c \
                 hal/gd32f103/sd_gd32.c \
                 drivers/sd_fat/sd_fat.c \
                 test/sdtest_main.c

$(SDTEST_BUILD)/firmware.elf: $(SDTEST_SRCS) $(BANNER_LDS) $(HAL_HDRS)
	@mkdir -p $(SDTEST_BUILD)
	$(CC_ARM) $(SDTEST_FLAGS) -T$(BANNER_LDS) $(SDTEST_SRCS) \
	  --specs=nano.specs -Wl,--gc-sections -Wl,-Map,$(SDTEST_BUILD)/firmware.map \
	  -Wl,--print-memory-usage -o $@
	$(OBJCOPY_ARM) -O binary $@ $(SDTEST_BUILD)/firmware.bin
	$(SZ_ARM) $@

sdtest: $(SDTEST_BUILD)/firmware.elf
	@echo "== SD-read bench test firmware =="
	@echo "  artifact: $(SDTEST_BUILD)/firmware.bin  (drop on SD as firmware.bin)"
	@sz=$$(stat -f%z $(SDTEST_BUILD)/firmware.bin 2>/dev/null || echo 0); \
	echo "  size: $$sz B / $(SLOT_BYTES) B slot"; \
	if [ "$$sz" -le "$(SLOT_BYTES)" ]; then echo "  FITS app slot"; else echo "  OVER BUDGET"; fi

# ---- Offline-panel LCD + keypad bench test firmware (M5 panel milestone) ----
# Minimal bootable image: UART + shared SPI2 + ST7735S LCD + ADC0 keypad. Draws
# a color-bar test pattern and reports the key-divider ADC on serial. No grbl,
# no motion, no SD access, no board-IO init (stepper/e-stop untouched). Drop
# build/paneltest/firmware.bin on the SD as firmware.bin.
PANELTEST_BUILD := build/paneltest
PANELTEST_FLAGS := -mcpu=cortex-m3 -mthumb -Os -std=gnu11 -g \
                   -Ihal/gd32f103 -I$(BOARD_DIR) -Idrivers/st7735 -Ifeatures
PANELTEST_SRCS  := hal/gd32f103/startup_gd32f103.s \
                   hal/gd32f103/system_gd32f103.c \
                   hal/gd32f103/uart_gd32f103.c \
                   hal/gd32f103/gpio_gd32f103.c \
                   hal/gd32f103/spi_gd32.c \
                   hal/gd32f103/lcd_gd32.c \
                   hal/gd32f103/adc_gd32.c \
                   drivers/st7735/st7735.c \
                   features/keypad.c \
                   test/paneltest_main.c

$(PANELTEST_BUILD)/firmware.elf: $(PANELTEST_SRCS) $(BANNER_LDS) $(HAL_HDRS) $(BOARD_HDRS)
	@mkdir -p $(PANELTEST_BUILD)
	$(CC_ARM) $(PANELTEST_FLAGS) -T$(BANNER_LDS) $(PANELTEST_SRCS) \
	  --specs=nano.specs -Wl,--gc-sections -Wl,-Map,$(PANELTEST_BUILD)/firmware.map \
	  -Wl,--print-memory-usage -o $@
	$(OBJCOPY_ARM) -O binary $@ $(PANELTEST_BUILD)/firmware.bin
	$(SZ_ARM) $@

paneltest: $(PANELTEST_BUILD)/firmware.elf
	@echo "== offline-panel LCD + keypad bench test firmware =="
	@echo "  artifact: $(PANELTEST_BUILD)/firmware.bin  (drop on SD as firmware.bin)"
	@sz=$$(stat -f%z $(PANELTEST_BUILD)/firmware.bin 2>/dev/null || echo 0); \
	echo "  size: $$sz B / $(SLOT_BYTES) B slot"; \
	if [ "$$sz" -le "$(SLOT_BYTES)" ]; then echo "  FITS app slot"; else echo "  OVER BUDGET"; fi

# ---- Offline-panel UI bench test firmware (panel milestone: HAL binding) ----
# Renders the live features/ui + ui_panel3018 state machine on the ST7735S via
# the ui_gd32 binding (keypad -> events, render -> ST7735 + 5x7 font) and logs
# every key + action on serial. Also probes SD presence at boot (the real
# status-bar SD flag; probe runs after the LCD is up on the shared SPI2 bus).
# NO motion: no grbl, no board-IO init, the action sink only logs. Drop
# build/uitest/firmware.bin on the SD as firmware.bin.
UITEST_BUILD := build/uitest
UITEST_FLAGS := -mcpu=cortex-m3 -mthumb -Os -std=gnu11 -g \
                -Ihal/gd32f103 -I$(BOARD_DIR) -Idrivers/st7735 \
                -Ifeatures -Ifeatures/ui -Ifeatures/ui_panel3018 -Ifeatures/motion_gate
UITEST_SRCS  := hal/gd32f103/startup_gd32f103.s \
                hal/gd32f103/system_gd32f103.c \
                hal/gd32f103/uart_gd32f103.c \
                hal/gd32f103/gpio_gd32f103.c \
                hal/gd32f103/spi_gd32.c \
                hal/gd32f103/sd_gd32.c \
                hal/gd32f103/lcd_gd32.c \
                hal/gd32f103/adc_gd32.c \
                hal/gd32f103/ui_gd32.c \
                hal/gd32f103/syscalls_gd32.c \
                drivers/st7735/st7735.c \
                drivers/st7735/st7735_text.c \
                features/keypad.c \
                features/ui/ui.c \
                features/motion_gate/motion_gate.c \
                features/ui_panel3018/ui_panel3018.c \
                test/uitest_main.c

$(UITEST_BUILD)/firmware.elf: $(UITEST_SRCS) $(BANNER_LDS) $(HAL_HDRS) $(BOARD_HDRS)
	@mkdir -p $(UITEST_BUILD)
	$(CC_ARM) $(UITEST_FLAGS) -T$(BANNER_LDS) $(UITEST_SRCS) \
	  --specs=nano.specs -Wl,--gc-sections -Wl,-Map,$(UITEST_BUILD)/firmware.map \
	  -Wl,--print-memory-usage -o $@
	$(OBJCOPY_ARM) -O binary $@ $(UITEST_BUILD)/firmware.bin
	$(SZ_ARM) $@

uitest: $(UITEST_BUILD)/firmware.elf
	@echo "== offline-panel UI bench test firmware =="
	@echo "  artifact: $(UITEST_BUILD)/firmware.bin  (drop on SD as firmware.bin)"
	@sz=$$(stat -f%z $(UITEST_BUILD)/firmware.bin 2>/dev/null || echo 0); \
	echo "  size: $$sz B / $(SLOT_BYTES) B slot"; \
	if [ "$$sz" -le "$(SLOT_BYTES)" ]; then echo "  FITS app slot"; else echo "  OVER BUDGET"; fi

# ---- MPG pendant pin-spike bench image (MPG discovery, 2026-12-12) ----
# Observes BOTH pendant-dial hypotheses at once on the real board: a digital
# scan of the six "mystery" masks of the stock jog scanner FUN_080121D6
# (PC13/PC14/PC15 + PB4/PB5/PA12 — spec 04 §2, dirty-agent Q24) plus PA0/PA1
# quadrature, and an ADC scan of every ADC-capable pin not needed elsewhere
# (ch2..ch9 = PA2..PA7 step/dir, PB0 key ladder, PB1). Turn the pendant dials
# and watch which lines move; combine with the owner's DB-15 continuity matrix
# for the complete wiring map (no PCB tracing). NO motion: inputs/analog only,
# no grbl, no stepper/enable init. Drop build/mpgtest/firmware.bin on the SD
# as firmware.bin.
.PHONY: mpgtest
MPGTEST_BUILD := build/mpgtest
MPGTEST_FLAGS := -mcpu=cortex-m3 -mthumb -Os -std=gnu11 -g \
                -Ihal/gd32f103 -I$(BOARD_DIR)
MPGTEST_SRCS  := hal/gd32f103/startup_gd32f103.s \
                hal/gd32f103/system_gd32f103.c \
                hal/gd32f103/uart_gd32f103.c \
                hal/gd32f103/gpio_gd32f103.c \
                hal/gd32f103/adc_gd32.c \
                hal/gd32f103/syscalls_gd32.c \
                test/mpgtest_main.c

$(MPGTEST_BUILD)/firmware.elf: $(MPGTEST_SRCS) $(BANNER_LDS) $(HAL_HDRS) $(BOARD_HDRS)
	@mkdir -p $(MPGTEST_BUILD)
	$(CC_ARM) $(MPGTEST_FLAGS) -T$(BANNER_LDS) $(MPGTEST_SRCS) \
	  --specs=nano.specs -Wl,--gc-sections -Wl,-Map,$(MPGTEST_BUILD)/firmware.map \
	  -Wl,--print-memory-usage -o $@
	$(OBJCOPY_ARM) -O binary $@ $(MPGTEST_BUILD)/firmware.bin
	$(SZ_ARM) $@

mpgtest: $(MPGTEST_BUILD)/firmware.elf
	@echo "== MPG pendant pin-spike bench image =="
	@echo "  artifact: $(MPGTEST_BUILD)/firmware.bin  (drop on SD as firmware.bin)"
	@sz=$$(stat -f%z $(MPGTEST_BUILD)/firmware.bin 2>/dev/null || echo 0); \
	echo "  size: $$sz B / $(SLOT_BYTES) B slot"; \
	if [ "$$sz" -le "$(SLOT_BYTES)" ]; then echo "  FITS app slot"; else echo "  OVER BUDGET"; fi

# ---- Full firmware (M2(c) integration: grbl core + GD32 port surface) ----
# Links @0x08006800 (app slot behind the vendor bootloader; gd32f103_app.ld).
# Three flag groups, matching the per-file compile probes above:
#   - grbl core (GRBL_CORE_*): ARM_FLAGS (grbl headers + cpu_map_gd32.h force-include)
#   - port surface (main/serial/stepper/spindle + eeprom): ARM_FLAGS / EEPROM_FLAGS
#   - port layer (boot/clk/uart/gpio/board/spindle_hw/flash): no grbl, no force-include
# Air-assist runtime wiring (features/air_assist.c) is a follow-up: the pure
# mapping is host-tested; the spindle-state hook lands after first bench boot.
FW_BUILD := build/firmware
FW_LDS   := $(BANNER_LDS)

GRBL_FW_OBJS := $(patsubst grbl/grbl/%.c,$(FW_BUILD)/%.o,$(addprefix grbl/grbl/,$(addsuffix .c,$(GRBL_CORE_PORTABLE) $(GRBL_CORE_GPIO_COMPAT))))
# system_gd32.o = the forked system.c (critical-section PRIMASK fix). Needs grbl
# headers + cpu_map_gd32.h force-include (CONTROL_*/PCICR macros), so it rides the
# SURFACE pattern rule (ARM_FLAGS), not the port-layer rule.
SURFACE_FW_OBJS := $(FW_BUILD)/serial_gd32.o \
                   $(FW_BUILD)/stepper_gd32.o $(FW_BUILD)/spindle_gd32.o \
                   $(FW_BUILD)/system_gd32.o $(FW_BUILD)/estop_gd32.o
PORT_FW_OBJS := $(FW_BUILD)/startup_gd32f103.o $(FW_BUILD)/system_gd32f103.o \
                $(FW_BUILD)/uart_gd32f103.o $(FW_BUILD)/gpio_gd32f103.o \
                $(FW_BUILD)/cpu_map_gd32.o \
                $(FW_BUILD)/spindle_hw_gd32.o $(FW_BUILD)/flash_gd32.o \
                $(FW_BUILD)/board_init.o $(FW_BUILD)/syscalls_gd32.o
# Panel UI objects (panel milestone) — defined here because FW_OBJS expands
# immediately (:=); the compile rules live down with the firmware section.
UI_FW_OBJS := $(FW_BUILD)/ui.o $(FW_BUILD)/ui_panel3018.o $(FW_BUILD)/keypad.o \
              $(FW_BUILD)/ui_adapter.o $(FW_BUILD)/motion_gate.o \
              $(FW_BUILD)/ui_gd32.o $(FW_BUILD)/lcd_gd32.o $(FW_BUILD)/adc_gd32.o \
              $(FW_BUILD)/spi_gd32.o $(FW_BUILD)/st7735.o $(FW_BUILD)/st7735_text.o \
              $(FW_BUILD)/ui_machine_gd32.o
# SD-run (M5 increment 1, owner 2026-12-14): the pure job-run engine + the
# read-only FAT layer + the SD/SPI2 card driver. sd_run + sd_fat are pure
# (no grbl / no registers); sd_gd32 touches only gd32f103.h + spi_gd32 (the
# shared SPI2 bus, CS = PB1 — lcd_gd32 already shares it). ui_machine_gd32
# (ARM_FLAGS + the features includes) wires them to grbl's RX ring.
SD_FW_OBJS := $(FW_BUILD)/sd_run.o $(FW_BUILD)/sd_fat.o $(FW_BUILD)/sd_gd32.o
# MPG pendant (MPG discovery, 2026-12-12): the pure decode core
# (features/mpg — pin-free, no grbl, same discipline as features/ui_adapter)
# + the GD32 EXTI1 glue (port-layer flags, no grbl force-include: it touches
# only gd32f103.h registers + gpio + the core; every board fact comes from
# board_config.h — spec 10 §4c HAL strategy, owner 2026-12-12).
MPG_FW_OBJS := $(FW_BUILD)/mpg.o $(FW_BUILD)/mpg_gd32.o
FW_OBJS := $(PORT_FW_OBJS) $(SURFACE_FW_OBJS) $(FW_BUILD)/main_gd32.o \
           $(FW_BUILD)/eeprom_gd32.o \
           $(FW_BUILD)/board_defaults.o $(FW_BUILD)/air_assist.o $(FW_BUILD)/air_assist_gd32.o \
           $(GRBL_FW_OBJS) $(UI_FW_OBJS) $(MPG_FW_OBJS) $(SD_FW_OBJS)

# MPG compile rules (port-layer flags: no grbl, no cpu_map force-include —
# same group as the boot/uart/gpio layer).
$(FW_BUILD)/mpg.o: features/mpg/mpg.c features/mpg/mpg.h
	@mkdir -p $(FW_BUILD)
	$(CC_ARM) -mcpu=cortex-m3 -mthumb -Os -std=gnu11 -g -Ifeatures/mpg $(FW_SIZE_FLAGS) -c $< -o $@

$(FW_BUILD)/mpg_gd32.o: hal/gd32f103/mpg_gd32.c hal/gd32f103/mpg_gd32.h \
                        features/mpg/mpg.h $(HAL_HDRS) $(BOARD_HDRS)
	@mkdir -p $(FW_BUILD)
	$(CC_ARM) -mcpu=cortex-m3 -mthumb -Os -std=gnu11 -g \
	  -Ihal/gd32f103 -I$(BOARD_DIR) -Ifeatures/mpg $(FW_SIZE_FLAGS) -c $< -o $@

# grbl core: grbl headers + cpu_map_gd32.h force-include (as the `size` probe).
$(GRBL_FW_OBJS): $(FW_BUILD)/%.o: grbl/grbl/%.c $(GRBL_HDRS) $(HAL_HDRS) $(BOARD_HDRS)
	@mkdir -p $(FW_BUILD)
	$(CC_ARM) $(ARM_FLAGS) -c $< -o $@

# Port surface (main/serial/stepper/spindle): same flags as their compile probes,
# plus FW_RT_FLAG (empty in release; -DDBG_RATE_TRACE for `make firmware_rt`).
$(SURFACE_FW_OBJS): $(FW_BUILD)/%.o: hal/gd32f103/%.c $(GRBL_HDRS) $(HAL_HDRS) $(BOARD_HDRS)
	@mkdir -p $(FW_BUILD)
	$(CC_ARM) $(ARM_FLAGS) $(FW_RT_FLAG) -c $< -o $@

# eeprom: no cpu_map force-include (matches the `eeprom` probe).
$(FW_BUILD)/eeprom_gd32.o: hal/gd32f103/eeprom_gd32.c $(GRBL_HDRS) $(HAL_HDRS)
	@mkdir -p $(FW_BUILD)
	$(CC_ARM) $(EEPROM_FLAGS) -c $< -o $@

# Port layer: no grbl headers, no force-include (matches banner/iotest flags).
# syscalls_gd32: the _sbrk bump-allocator shim — the panel UI's integer-only
# snprintf pulls newlib's stdio/malloc machinery, whose _sbrk reference must
# resolve (same reason the uitest/paneltest/sdtest images link it).
$(FW_BUILD)/system_gd32f103.o $(FW_BUILD)/uart_gd32f103.o $(FW_BUILD)/gpio_gd32f103.o \
$(FW_BUILD)/syscalls_gd32.o: $(FW_BUILD)/%.o: hal/gd32f103/%.c $(HAL_HDRS)
	@mkdir -p $(FW_BUILD)
	$(CC_ARM) $(SPINDLE_HW_FLAGS) -c $< -o $@

$(FW_BUILD)/spindle_hw_gd32.o: hal/gd32f103/spindle_hw_gd32.c $(HAL_HDRS) $(BOARD_HDRS)
	@mkdir -p $(FW_BUILD)
	$(CC_ARM) $(SPINDLE_HW_FLAGS) -c $< -o $@

$(FW_BUILD)/flash_gd32.o: hal/gd32f103/flash_gd32.c $(HAL_HDRS)
	@mkdir -p $(FW_BUILD)
	$(CC_ARM) $(EEPROM_FLAGS) -c $< -o $@

$(FW_BUILD)/board_init.o: $(BOARD_DIR)/board_init.c $(HAL_HDRS) $(BOARD_HDRS)
	@mkdir -p $(FW_BUILD)
	$(CC_ARM) $(SPINDLE_HW_FLAGS) -c $< -o $@

# cpu_map_gd32.c: defines the og_compat_* shadow variables (SREG/DDR/PCINT sinks
# for grbl's AVR-coupled critical sections + system_init; A18). Pure data.
$(FW_BUILD)/cpu_map_gd32.o: hal/gd32f103/cpu_map_gd32.c $(HAL_HDRS)
	@mkdir -p $(FW_BUILD)
	$(CC_ARM) $(SPINDLE_HW_FLAGS) -c $< -o $@

# board_defaults.c: machine default block (spec 08 §6) — needs grbl settings.h
# (grbl headers + cpu_map force-include, same flags as the port surface).
$(FW_BUILD)/board_defaults.o: $(BOARD_DIR)/board_defaults.c $(GRBL_HDRS) $(HAL_HDRS) $(BOARD_HDRS)
	@mkdir -p $(FW_BUILD)
	$(CC_ARM) $(ARM_FLAGS) -c $< -o $@

# air_assist_gd32.c: binds the hardware-agnostic air_assist feature matrix to the
# board's PA11 output (default = LASER / air-assist; RELAY_FWD_REV opt-in). Needs
# grbl headers (spindle_get_state / coolant_get_state / SPINDLE_STATE_* /
# COOLANT_STATE_*, via the cpu_map force-include) + features/ (air_assist.h).
$(FW_BUILD)/air_assist_gd32.o: hal/gd32f103/air_assist_gd32.c hal/gd32f103/air_assist_gd32.h \
                               features/air_assist.h $(GRBL_HDRS) $(HAL_HDRS) $(BOARD_HDRS)
	@mkdir -p $(FW_BUILD)
	$(CC_ARM) $(ARM_FLAGS) -Ifeatures -c $< -o $@

# features/air_assist.c: the hardware-agnostic air-assist output matrix (pure
# compute + injected write fn; host-tested by test_air_assist). No grbl, no board
# pins — port-layer flags, same discipline as features/mpg. Linked so
# air_assist_gd32 (the PA11 binding) can call air_assist_apply.
$(FW_BUILD)/air_assist.o: features/air_assist.c features/air_assist.h
	@mkdir -p $(FW_BUILD)
	$(CC_ARM) -mcpu=cortex-m3 -mthumb -Os -std=gnu11 -g -Ifeatures $(FW_SIZE_FLAGS) -c $< -o $@

# ---- panel UI objects (panel milestone: the firmware image IS the panel console) ----
# Two flag groups, mirroring the per-image compile probes:
#   - UI core + board panel + keypad + LCD/SPI/ADC drivers + st7735 + the
#     ui_adapter: UITEST_FLAGS (NO grbl — the UI is grbl-free by contract,
#     spec 19 §2, and the adapter is pure mapping by design).
#   - ui_machine_gd32: ARM_FLAGS (grbl headers + cpu_map force-include) plus
#     the features includes — this is the one UI TU that links against grbl
#     globals (sys / sys_position / gc_state / settings / mc_reset / EXEC_*).
# SD is deliberately NOT linked: the v1 firmware has no SD feature (P3); the
# glue reports sd_inserted = false (the uitest harness keeps the real probe).
UI_FLAGS := -mcpu=cortex-m3 -mthumb -Os -std=gnu11 -g \
            -Ihal/gd32f103 -I$(BOARD_DIR) -Idrivers/st7735 \
            -Ifeatures -Ifeatures/ui -Ifeatures/ui_panel3018 -Ifeatures/ui_adapter -Ifeatures/motion_gate \
            $(FW_SIZE_FLAGS)
UI_MACHINE_FLAGS := $(ARM_FLAGS) -Ifeatures -Ifeatures/ui -Ifeatures/ui_adapter -Ifeatures/ui_panel3018 -Ifeatures/mpg -Ifeatures/motion_gate -Ifeatures/sd_run -Idrivers/sd_fat
# (UI_FW_OBJS is defined up with the other FW object lists — FW_OBJS expands
#  immediately, so the list must exist before it.)

UI_CORE_SRCS := features/ui/ui.c features/ui_panel3018/ui_panel3018.c features/keypad.c \
                features/ui_adapter/ui_adapter.c hal/gd32f103/ui_gd32.c \
                hal/gd32f103/lcd_gd32.c hal/gd32f103/adc_gd32.c hal/gd32f103/spi_gd32.c \
                drivers/st7735/st7735.c drivers/st7735/st7735_text.c
UI_DEPS := $(UI_CORE_SRCS) $(HAL_HDRS) $(BOARD_HDRS) features/motion_gate/motion_gate.h

# One explicit rule per object (house style; no vpath trickery). All share
# UI_FLAGS; only ui_machine_gd32.o below uses the grbl flag group.
$(FW_BUILD)/ui.o: features/ui/ui.c $(UI_DEPS)
	@mkdir -p $(FW_BUILD)
	$(CC_ARM) $(UI_FLAGS) -c $< -o $@

$(FW_BUILD)/ui_panel3018.o: features/ui_panel3018/ui_panel3018.c $(UI_DEPS)
	@mkdir -p $(FW_BUILD)
	$(CC_ARM) $(UI_FLAGS) -c $< -o $@

$(FW_BUILD)/keypad.o: features/keypad.c $(UI_DEPS)
	@mkdir -p $(FW_BUILD)
	$(CC_ARM) $(UI_FLAGS) -c $< -o $@

$(FW_BUILD)/ui_adapter.o: features/ui_adapter/ui_adapter.c $(UI_DEPS)
	@mkdir -p $(FW_BUILD)
	$(CC_ARM) $(UI_FLAGS) -c $< -o $@

$(FW_BUILD)/motion_gate.o: features/motion_gate/motion_gate.c features/motion_gate/motion_gate.h \
                           features/ui/ui_types.h
	@mkdir -p $(FW_BUILD)
	$(CC_ARM) $(UI_FLAGS) -c $< -o $@

$(FW_BUILD)/ui_gd32.o: hal/gd32f103/ui_gd32.c $(UI_DEPS)
	@mkdir -p $(FW_BUILD)
	$(CC_ARM) $(UI_FLAGS) -c $< -o $@

$(FW_BUILD)/lcd_gd32.o: hal/gd32f103/lcd_gd32.c $(UI_DEPS)
	@mkdir -p $(FW_BUILD)
	$(CC_ARM) $(UI_FLAGS) -c $< -o $@

$(FW_BUILD)/adc_gd32.o: hal/gd32f103/adc_gd32.c $(UI_DEPS)
	@mkdir -p $(FW_BUILD)
	$(CC_ARM) $(UI_FLAGS) -c $< -o $@

$(FW_BUILD)/spi_gd32.o: hal/gd32f103/spi_gd32.c $(UI_DEPS)
	@mkdir -p $(FW_BUILD)
	$(CC_ARM) $(UI_FLAGS) -c $< -o $@

$(FW_BUILD)/st7735.o: drivers/st7735/st7735.c $(UI_DEPS)
	@mkdir -p $(FW_BUILD)
	$(CC_ARM) $(UI_FLAGS) -c $< -o $@

$(FW_BUILD)/st7735_text.o: drivers/st7735/st7735_text.c $(UI_DEPS)
	@mkdir -p $(FW_BUILD)
	$(CC_ARM) $(UI_FLAGS) -c $< -o $@

$(FW_BUILD)/ui_machine_gd32.o: hal/gd32f103/ui_machine_gd32.c $(GRBL_HDRS) $(HAL_HDRS) $(BOARD_HDRS) \
                               features/ui/ui.h features/ui_adapter/ui_adapter.h \
                               features/motion_gate/motion_gate.h \
                               features/ui_panel3018/ui_panel3018.h features/sd_run/sd_run.h \
                               drivers/sd_fat/sd_fat.h hal/gd32f103/sd_gd32.h
	@mkdir -p $(FW_BUILD)
	$(CC_ARM) $(UI_MACHINE_FLAGS) -c $< -o $@

# SD-run objects (M5 increment 1). sd_run + sd_fat are PURE (no grbl / no
# registers — every I/O op injected), so they build with plain flags; sd_gd32
# touches gd32f103.h + spi_gd32 (the shared SPI2 bus). Mirrors the sdtest image
# flags (-Ihal/gd32f103 -I$(BOARD_DIR) -Idrivers/sd_fat).
$(FW_BUILD)/sd_run.o: features/sd_run/sd_run.c features/sd_run/sd_run.h
	@mkdir -p $(FW_BUILD)
	$(CC_ARM) -mcpu=cortex-m3 -mthumb -Os -std=gnu11 -g -Ifeatures/sd_run $(FW_SIZE_FLAGS) -c $< -o $@

$(FW_BUILD)/sd_fat.o: drivers/sd_fat/sd_fat.c drivers/sd_fat/sd_fat.h
	@mkdir -p $(FW_BUILD)
	$(CC_ARM) -mcpu=cortex-m3 -mthumb -Os -std=gnu11 -g -Idrivers/sd_fat $(FW_SIZE_FLAGS) -c $< -o $@

$(FW_BUILD)/sd_gd32.o: hal/gd32f103/sd_gd32.c hal/gd32f103/sd_gd32.h hal/gd32f103/spi_gd32.h \
                       $(HAL_HDRS) $(BOARD_HDRS)
	@mkdir -p $(FW_BUILD)
	$(CC_ARM) -mcpu=cortex-m3 -mthumb -Os -std=gnu11 -g -Ihal/gd32f103 -I$(BOARD_DIR) $(FW_SIZE_FLAGS) -c $< -o $@

$(FW_BUILD)/startup_gd32f103.o: hal/gd32f103/startup_gd32f103.s
	@mkdir -p $(FW_BUILD)
	$(CC_ARM) $(SPINDLE_HW_FLAGS_PROBE) -c $< -o $@

$(FW_BUILD)/firmware.elf: $(FW_OBJS) $(FW_LDS)
	@mkdir -p $(FW_BUILD)
	$(CC_ARM) -mcpu=cortex-m3 -mthumb -T$(FW_LDS) $(FW_OBJS) --specs=nano.specs -lm -flto \
	  -Wl,--gc-sections -Wl,-Map,$(FW_BUILD)/firmware.map -Wl,--print-memory-usage -o $@
	$(OBJCOPY_ARM) -O binary $@ $(FW_BUILD)/firmware.bin
	$(SZ_ARM) $@
	@sz=$$(wc -c < $(FW_BUILD)/firmware.bin 2>/dev/null | tr -dc '0-9'); \
	echo "  size: $$sz B / $(SLOT_BYTES) B slot"; \
	if [ "$$sz" -le "$(SLOT_BYTES)" ]; then echo "  FITS app slot"; else echo "  OVER BUDGET"; exit 1; fi
	@python3 -c "import struct,sys; d=open('$(FW_BUILD)/firmware.bin','rb').read(); sp,r=struct.unpack_from('<II',d,0); ok=(0x20000000<=sp<=0x20005000) and (sp&0x2FFE0000)==0x20000000 and (r>>24)==0x08 and (r&1)==1 and 0x08006800<=(r&~1)<0x08006800+len(d) and len(d)<=$(SLOT_BYTES) and 0x08006800+len(d)<=0x0801E000; print('  vendor-bootloader constraints (SP in SRAM, reset 0x08+thumb, in-slot, <= slot, clear of settings page):', 'OK' if ok else 'FAIL'); sys.exit(0 if ok else 1)"

firmware: $(FW_BUILD)/firmware.elf
	@echo "== open-genmitsu firmware (grbl 1.1h + GD32F103 port, @0x08006800) =="
	@echo "  artifact: $(FW_BUILD)/firmware.bin  (drop on SD as firmware.bin)"

# ---- Reset-trace diagnostic build (`make firmware_dbg`) ---------------------
# Same as `firmware`, but main_gd32.c is compiled with -DDBG_RESET_TRACE: it
# emits a one-byte marker at each reset re-init loop stage (polled TX, bypassing
# the ring) + streams 'F' on a hard fault. Use it to localize a silent hang (e.g.
# the Candle2 soft-reset dead-end). Release `firmware` is untouched (FW_DBG_FLAG
# empty -> byte-identical object). Output lands in build/firmware_dbg/.
FW_DBG_FLAG :=
FWDBG_BUILD := build/firmware_dbg

# Dedicated rule so the trace flag applies to main_gd32.o only. An explicit rule
# overrides the SURFACE pattern rule; identical to it when FW_DBG_FLAG is empty.
$(FW_BUILD)/main_gd32.o: hal/gd32f103/main_gd32.c $(GRBL_HDRS) $(HAL_HDRS) $(BOARD_HDRS)
	@mkdir -p $(FW_BUILD)
	$(CC_ARM) $(ARM_FLAGS) $(FW_DBG_FLAG) -Ifeatures/mpg -c $< -o $@

.PHONY: firmware_dbg
firmware_dbg:
	@echo "== reset-trace diagnostic firmware (DBG_RESET_TRACE) =="
	@$(MAKE) --no-print-directory FW_BUILD=$(FWDBG_BUILD) FW_DBG_FLAG=-DDBG_RESET_TRACE $(FWDBG_BUILD)/firmware.elf
	@echo "  artifact: $(FWDBG_BUILD)/firmware.bin  (drop on SD as firmware.bin)"
	@echo "  boot trace: L E G S C M P R T b [banner]  |  on soft-reset: X L ... (last mark = hang site; F's = hard fault)"

# ---- Rate-trace diagnostic build (`make firmware_rt`) ------------------------
# Same as `firmware`, but the port surface (serial_gd32.c / stepper_gd32.c) is
# compiled with -DDBG_RATE_TRACE: the TIM2 step ISR latches each segment's on-wire
# timing, and a lone backtick from the host makes the firmware reply
#   RT cpt=<..> arr=<..> psc=<..> am=<..> hz=<..>
# where hz = F_CPU/((arr+1)*(psc+1)*2^am) is the ACTUAL microstep rate on the wire.
# Ground truth for wire-rate vs commanded F (docs/spec/16): localizes the
# full-firmware slow/jitter symptom to the grbl rate path vs. the hardware (which
# steptest already proved healthy). Release `firmware` is untouched (FW_RT_FLAG
# empty -> byte-identical objects). Output lands in build/firmware_rt/.
FWRT_BUILD := build/firmware_rt

.PHONY: firmware_rt
firmware_rt:
	@echo "== rate-trace diagnostic firmware (DBG_RATE_TRACE) =="
	@$(MAKE) --no-print-directory FW_BUILD=$(FWRT_BUILD) FW_RT_FLAG=-DDBG_RATE_TRACE $(FWRT_BUILD)/firmware.elf
	@echo "  artifact: $(FWRT_BUILD)/firmware.bin  (drop on SD as firmware.bin)"
	@echo "  usage: jog an axis, then send a single backtick character while it runs;"
	@echo "         reply 'RT cpt=.. arr=.. psc=.. am=.. hz=..' = the real microstep rate."
	@echo "         compare hz to F/60*steps_per_mm (e.g. F600 @ 800 steps/mm => expect hz ~ 8000)."

clean:
	rm -rf build