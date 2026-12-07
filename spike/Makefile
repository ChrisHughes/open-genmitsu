# =============================================================================
# Spike build — grblHAL STM32F1xx driver for a GD32F103 (STM32F103xB, 128 KB)
# linked into the vendor-bootloader app slot 0x08006800..0x0801DFFF.
#
#   make                 # V=core OPT=-Os LTO=0 SIZEOPT=1
#   make V=sd            # + SD-card plugin + FatFs
#   make V=panel         # + SD + serial keypad + odometer
#   make OPT=-O2 LTO=1   # compare optimisation regimes
#   make SIZEOPT=0       # disable -ffunction/-fdata-sections + --gc-sections
#   make matrix          # core/sd/panel x {-O2,-Os} x {LTO 0,1}, prints sizes
#
# Toolchain: Arm GNU Toolchain 14.3 (spike/toolchain/, gitignored).
# Board stand-in for the spike: BOARD_CNC3040 (pin map replaced by our own
# board profile later; this measures size, not pin behaviour).
# =============================================================================

TOOLCHAIN ?= toolchain/arm-gnu-toolchain-14.3.rel1-darwin-arm64-arm-none-eabi
CROSS   := $(TOOLCHAIN)/bin/arm-none-eabi-
CC      := $(CROSS)gcc
OBJCOPY := $(CROSS)objcopy
SIZE    := $(CROSS)size

D      := STM32F1xx
LDS    ?= open3018_spike.ld
BUDGET := 96256          # app slot 0x17800 bytes (0x08006800..0x0801DFFF)

V       ?= core
OPT     ?= -Os
LTO     ?= 0
SIZEOPT ?= 1

BUILD := build/$(V)-$(subst -,,$(OPT))-lto$(LTO)-sz$(SIZEOPT)-trim$(TRIM)

MCUFLAGS := -mcpu=cortex-m3 -mthumb

DEFS := -DUSE_HAL_DRIVER -DSTM32F103xB -DOVERRIDE_MY_MACHINE \
        -DBOARD_CNC3040 -DUSB_SERIAL_CDC=0 \
        -DRX_BUFFER_SIZE=512 -DNVS_SIZE=1536 \
        -DHSE_VALUE=8000000U -DVECT_TAB_OFFSET=0x6800

ifeq ($(V),sd)
  DEFS += -DSDCARD_ENABLE=1
endif
ifeq ($(V),panel)
  DEFS += -DSDCARD_ENABLE=1 -DKEYPAD_ENABLE=2 -DOMETER_ENABLE=1
endif

INCLUDES := -I$(D) -I$(D)/Inc -I$(D)/boards -I$(D)/grbl \
  -I$(D)/Drivers/CMSIS/Include \
  -I$(D)/Drivers/CMSIS/Device/ST/STM32F1xx/Include \
  -I$(D)/Drivers/STM32F1xx_HAL_Driver/Inc \
  -I$(D)/FatFs -I$(D)/sdcard -I$(D)/keypad -I$(D)/plugins -I$(D)/odometer

CFLAGS := $(MCUFLAGS) $(OPT) -std=gnu11 -g $(DEFS) $(INCLUDES)
ifeq ($(SIZEOPT),1)
  CFLAGS += -ffunction-sections -fdata-sections
endif
ifneq ($(LTO),0)
  CFLAGS += -flto
endif

LDFLAGS := $(MCUFLAGS) -T$(LDS) --specs=nano.specs
LDFLAGS += -Wl,-Map,$(BUILD)/firmware.map -Wl,--print-memory-usage
ifeq ($(SIZEOPT),1)
  LDFLAGS += -Wl,--gc-sections
endif
ifneq ($(LTO),0)
  LDFLAGS += -flto
endif

SRC_HAL    := $(wildcard $(D)/Drivers/STM32F1xx_HAL_Driver/Src/*.c)
SRC_CORE   := $(wildcard $(D)/grbl/*.c)
SRC_BOARDS := $(wildcard $(D)/boards/*.c)
SRC_DRIVER := $(addprefix $(D)/Src/,$(addsuffix .c,driver main serial flash i2c ioports diskio stm32f1xx_hal_msp stm32f1xx_it syscalls sysmem system_stm32f1xx usb_serial))
SRC_ASM    := $(D)/Startup/startup_stm32f103c8tx.s
SRC_SD     := $(D)/sdcard/sdcard.c $(D)/sdcard/fs_fatfs.c $(D)/sdcard/fs_stream.c \
              $(D)/sdcard/macros.c $(D)/sdcard/ymodem.c \
              $(D)/FatFs/ff.c $(D)/FatFs/ffunicode.c $(D)/FatFs/ffsystem.c
SRC_KEYPAD := $(D)/keypad/keypad.c $(D)/keypad/macros.c
SRC_ODO    := $(D)/odometer/odometer.c

SRCS := $(SRC_DRIVER) $(SRC_HAL) $(SRC_CORE) $(SRC_BOARDS)
ifneq ($(filter sd panel,$(V)),)
  SRCS += $(SRC_SD)
endif
ifeq ($(V),panel)
  SRCS += $(SRC_KEYPAD) $(SRC_ODO)
endif

# --- TRIM (default on): drop modules not needed for the target machine -------
# UART board (no USB CDC), no I2C peripherals, no modbus/canbus, no regex,
# no JSON stream, no NGC expression/flow-control engine (ATC will be a C
# plugin, not macros), no crossbar (3-axis), no pid. Kept: ioports
# (referenced by gcode/report/system), encoders (MPG), fs/stream (SD),
# tool_change (ATC), stepper2.
TRIM ?= 1
ifeq ($(TRIM),1)
TRIM_EXCLUDE := $(D)/Src/i2c.c \
  $(D)/Drivers/STM32F1xx_HAL_Driver/Src/stm32f1xx_hal_i2c.c \
  $(D)/Drivers/STM32F1xx_HAL_Driver/Src/stm32f1xx_hal_pcd.c \
  $(D)/Drivers/STM32F1xx_HAL_Driver/Src/stm32f1xx_hal_pcd_ex.c \
  $(D)/Drivers/STM32F1xx_HAL_Driver/Src/stm32f1xx_ll_usb.c \
  $(D)/grbl/modbus_rtu.c $(D)/grbl/stream_json.c \
  $(D)/grbl/ngc_expr.c $(D)/grbl/ngc_flowctrl.c \
  $(D)/grbl/pid.c
# CANNOT be dropped (hard references from compiled core files):
#   crossbar.c  <- settings.c (xbar_set_homing_source)
#   ioports.c   <- gcode/report/system/spindle_control
#   ngc_params.c<- gcode.c (ngc_param_set/ngc_call_pop/ngc_params_init)
#   regex.c     <- report.c (matchhere, $G group filtering)
#   canbus.c    <- report.c (canbus_enabled)
#   modbus.c    <- ngc_params.c (modbus_get_function_properties)
SRCS := $(filter-out $(TRIM_EXCLUDE),$(SRCS))
endif

OBJS := $(patsubst %.c,$(BUILD)/obj/%.o,$(SRCS)) \
        $(patsubst %.s,$(BUILD)/obj/%.o,$(SRC_ASM))

.PHONY: all clean matrix
all: $(BUILD)/firmware.elf
	@sz=$$(stat -f%z $(BUILD)/firmware.bin 2>/dev/null || echo 0); \
	echo "RESULT variant=$(V) opt=$(OPT) lto=$(LTO) sizeopt=$(SIZEOPT) flash=$$sz budget=$(BUDGET) headroom=$$((BUDGET-sz))"; \
	if [ $$sz -gt 0 ] && [ $$sz -le $(BUDGET) ]; then echo "  -> FITS app slot ($(BUDGET) B), headroom $$((BUDGET-sz)) B"; \
	elif [ $$sz -gt 0 ]; then echo "  -> OVER BUDGET by $$((sz-BUDGET)) B"; fi

$(BUILD)/firmware.elf: $(OBJS) $(LDS)
	@mkdir -p $(dir $@)
	$(CC) $(OBJS) $(LDFLAGS) -lm -o $@
	$(OBJCOPY) -O binary $@ $(BUILD)/firmware.bin
	$(SIZE) $@

$(BUILD)/obj/%.o: %.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD)/obj/%.o: %.s
	@mkdir -p $(dir $@)
	$(CC) $(MCUFLAGS) $(DEFS) -x assembler-with-cpp -c $< -o $@

matrix:
	@for v in core sd panel; do \
	  for o in -O2 -Os; do \
	    for l in 0 1; do \
	      $(MAKE) --no-print-directory V=$$v OPT=$$o LTO=$$l 2>&1 | grep -E 'RESULT|FITS|OVER|error:|Error|undefined' || true; \
	    done; \
	  done; \
	done

clean:
	rm -rf build