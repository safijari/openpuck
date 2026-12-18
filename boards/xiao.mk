# Seeed XIAO nRF52840 / Sense on its factory UF2 bootloader. Firmware settings:
# OpenPuck/board_xiao.h.
#
# That bootloader carries S140 7.3.0, which ends one page later than 6.1.1, so
# the Feather profile is relinked at 0x27000 and the serial DFU package
# declares 7.3.0's firmware ID (0x0123) or the bootloader rejects it.
FQBN_xiao := adafruit:nrf52:feather52840
DEFINES_xiao := -DOPK_BOARD_XIAO_NRF52840=1
PROPS_xiao := \
	--build-property "build.ldscript=$(CURDIR)/boards/nrf52840_s140_v7.ld" \
	--build-property "build.sd_fwid=0x0123"
OUT_xiao := xiao
UF2_xiao := 1
