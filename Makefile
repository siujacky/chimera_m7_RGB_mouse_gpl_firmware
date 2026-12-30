# SPDX-License-Identifier: GPL-3.0-or-later
# Build system for the Mouse GPL firmware (SINO WEALTH Wired Gaming Mouse 3402:0200)

SDCC     ?= sdcc
PYTHON   ?= python3
SINOWISP ?= sinowisp

BUILD    := build
FW_SRCS  := firmware/main.c firmware/usb.c firmware/sensor.c firmware/config.c firmware/vendor.c firmware/led.c
FW_HDRS  := $(wildcard firmware/*.h)
FW_OBJS  := $(patsubst firmware/%.c,$(BUILD)/%.rel,$(FW_SRCS))

SDCC_FLAGS := -mmcs51 --model-small --std-c11 --opt-code-size \
              --code-size 0x6000 --xram-loc 0x0000 --xram-size 0x0800 --iram-size 256

# Your own 32 KiB dump of the mouse (never distributed here). Its bootloader part is used by the
# simulator and the page tests; its first 28 KiB is what restore-stock flashes.
FACTORY_FULL ?= ../factory/factory_full_32k.bin
FACTORY_FW   ?= ../factory/factory_firmware_28k.bin
BOOTLOADER   := $(BUILD)/bootloader_local.bin
OUT          := $(BUILD)/mouse_gpl
ISP_ARGS     := --platform sh68f881 --vendor_id 0x3402 --product_id 0x0200 --isp_iface_num 1 --isp_report_id 5

.PHONY: all firmware check flash restore-stock web clean

all: firmware

$(BUILD):
	mkdir -p $(BUILD)

$(BUILD)/%.rel: firmware/%.c $(FW_HDRS) | $(BUILD)
	$(SDCC) -c $(SDCC_FLAGS) -I firmware $< -o $@

$(BUILD)/firmware.ihx: $(FW_OBJS)
	$(SDCC) $(SDCC_FLAGS) $(FW_OBJS) -o $@

# The factory bootloader (0x7000..0x7FFF of the local dump) is only used for simulation.
$(BOOTLOADER): | $(BUILD)
	@if [ -f $(FACTORY_FULL) ]; then dd if=$(FACTORY_FULL) of=$@ bs=4096 skip=7 count=1 status=none; \
	 else rm -f $@; fi

firmware: $(BUILD)/firmware.ihx $(BOOTLOADER)
	$(PYTHON) tools/make_image.py $(BUILD)/firmware.ihx $(if $(wildcard $(BOOTLOADER)),$(BOOTLOADER),-) $(OUT)

check: firmware
	$(PYTHON) tools/sim_verify.py $(BUILD)/firmware.ihx $(OUT)_sim_32k.hex

# Single-file WebHID configurator + flasher with the checked firmware built in
web: check
	mkdir -p release
	$(PYTHON) tools/embed_firmware_html.py $(OUT)_isp.bin firmware/protocol.h web/mouse_gpl_studio.html release/mouse_gpl_studio.html
	cp $(OUT)_isp.bin release/mouse_gpl_isp.bin
	node web/test/run_studio_test.mjs release/mouse_gpl_studio.html $(FACTORY_FULL) release/mouse_gpl_isp.bin

flash: check
	$(SINOWISP) write $(ISP_ARGS) $(OUT)_isp.bin

restore-stock:
	$(SINOWISP) write $(ISP_ARGS) $(FACTORY_FW)

clean:
	rm -rf $(BUILD)
