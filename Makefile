# OpenPuck developer convenience targets.

# Pin to clang-format 18 to match CI; output differs between versions, so a
# mismatch would make CI reject locally-formatted code. Resolve the binary in
# order of preference: the apt-style versioned name (CI / Linux), the Homebrew
# llvm@18 keg (macOS), then a bare clang-format as a last resort. Override with
# `make format CLANG_FORMAT=/path/to/clang-format` if yours lives elsewhere.
CLANG_FORMAT ?= $(shell command -v clang-format-18 \
	|| ([ -x /opt/homebrew/opt/llvm@18/bin/clang-format ] && echo /opt/homebrew/opt/llvm@18/bin/clang-format) \
	|| ([ -x /usr/local/opt/llvm@18/bin/clang-format ] && echo /usr/local/opt/llvm@18/bin/clang-format) \
	|| command -v clang-format)

# All hand-written C/C++ sources. Generated headers (git_version.h) are
# gitignored and excluded here so formatting never touches them.
FORMAT_FILES := $(shell find OpenPuck ReversePuckFirmware puck_sniffer pairtui SeriousPuck tests/seriouspuck \
	\( -name '*.c' -o -name '*.cpp' -o -name '*.h' -o -name '*.hpp' -o -name '*.ino' \) \
	-not -name 'git_version.h' -not -path 'OpenPuck/src/libxsm3/*')

# --- firmware build ---------------------------------------------------------
# The OpenPuck firmware needs two TinyUSB config values that differ from the Adafruit nRF52 core defaults:
#   CFG_TUD_HID=6            -- four HID interfaces (Steam mode exposes four puck slots) plus one for mouse 
#								and one for WebUSB; core default is 2.
#   CFG_TUD_TASK_QUEUE_SZ=64 -- deeper usbd event queue; the default 16 deadlocks the loop task under comms
#                               load -> watchdog reset (see OpenPuck.ino + docs/BUILD_AND_DEPLOY.md).
#   CFG_TUD_VENDOR_TX_BUFSIZE=256 -- the WebUSB status blob is ~118 B; the core default 64 can't hold it whole,
#                               so the panel send (which drops rather than blocks when the FIFO is full) could
#                               never fit a frame -> blank panel. Sized to hold a full blob with headroom.
# They're baked in here so a normal build is just `make build` -- no need to remember the flags. Override any
# on the command line, e.g.   make build CFG_TUD_HID=8 CFG_TUD_TASK_QUEUE_SZ=128
# or add your own defines:     make build EXTRA_FLAGS="-DOPK_LOG=1"
FQBN ?= adafruit:nrf52:feather52840
CFG_TUD_HID ?= 6
# Optional output paths; when set, --clean is implied and build artifacts land in OUTPUT_DIR.
# Used by CI: make build BUILD_PATH=build/cache/openpuck OUTPUT_DIR=build/openpuck
BUILD_PATH ?=
OUTPUT_DIR ?=
# Deep so a loop()-context sendReport never blocks on a full usbd event queue (the watchdog path). Sends run
# from loop() now (usbTxPump) for stable RF timing, so this depth is what keeps that block from happening.
CFG_TUD_TASK_QUEUE_SZ ?= 512
# Must hold a whole WebUSB status blob (~118 B) so the drop-on-full panel send can fit one; core default 64 is
# too small and would silently drop every frame (blank panel / stale mappings).
CFG_TUD_VENDOR_TX_BUFSIZE ?= 256
EXTRA_FLAGS ?=
# TinyUSB dispatches every vendor-type control request through one global callback, which the Adafruit core
# already defines to serve WebUSB. Original Xbox mode needs the XID requests that arrive on it.
# Overriding the weak symbol would claim the whole hook and force a copy of Adafruit's WebUSB body,
# so we wrap: webusb_config.cpp takes XID and passes everything else to __real_.
RF_JOURNAL_BASE ?= 0x86000
OPENPUCK_LINK_FLAGS ?= -Wl,--wrap=tud_vendor_control_xfer_cb -Wl,--wrap=tud_descriptor_string_cb -Wl,--wrap=usbd_control_xfer_cb -Wl,--section-start=.rf_journal_guard=$(RF_JOURNAL_BASE)
# {build.flags.usb} is expanded by arduino-cli (VID/PID/strings); pass it through verbatim.
USB_EXTRA_FLAGS = -DNRF52840_XXAA {build.flags.usb} -DCFG_TUD_HID=$(CFG_TUD_HID) -DCFG_TUD_TASK_QUEUE_SZ=$(CFG_TUD_TASK_QUEUE_SZ) -DCFG_TUD_VENDOR_TX_BUFSIZE=$(CFG_TUD_VENDOR_TX_BUFSIZE) -DOPK_RF_JOURNAL_BASE=$(RF_JOURNAL_BASE) $(EXTRA_FLAGS)
# When BUILD_PATH is set, --clean + path flags are injected; omitted for fast incremental dev builds.
_PATH_FLAGS = $(if $(BUILD_PATH),--clean --build-path $(BUILD_PATH) --output-dir $(OUTPUT_DIR))

# `uf2` needs a KNOWN output location (unlike plain `build`, which is free to use arduino-cli's own internal
# cache) so gen_uf2.sh can find the .hex afterward. Same convention CI uses. Override on the command line if
# you want the .uf2 somewhere else: make uf2 UF2_OUTPUT_DIR=somewhere/else
UF2_BUILD_PATH ?= build/cache/openpuck
UF2_OUTPUT_DIR ?= build/openpuck

# `flash`/`deploy` take the serial port as a REQUIRED POSITIONAL arg: `make flash /dev/cu.usbmodem1101`.
# (No auto-detect -- uploading to a guessed serial port risks writing to the wrong device. List with
# `arduino-cli board list`.) FLASH_PORT = whatever goal isn't one of our real targets; the catch-all rule at
# the bottom swallows it so make doesn't try to build the port path as a target.
FLASH_PORT := $(filter-out format format-check check build build-raytac \
	package-raytac flash-raytac deploy-raytac provision-raytac-softdevice \
	build-recovery reversepuck reversepuck-flash reversepuck-deploy flash deploy \
	xs xs-nrf xs-bridge xs-test xs-publish,$(MAKECMDGOALS))
UPLOAD = arduino-cli upload -b $(FQBN) -p "$(FLASH_PORT)" OpenPuck

# ReversePuck (controller dongle, 28DE:1302) build flags. It has ONE HID interface (core default 2 is fine),
# so it doesn't need CFG_TUD_HID; it DOES need the deeper vendor TX FIFO to hold the 0xAC paired-pucks list
# whole, and the deeper usbd task queue keeps loop()-context WebUSB/CDC/HID sends off the watchdog path.
RP_USB_FLAGS = -DNRF52840_XXAA {build.flags.usb} -DCFG_TUD_TASK_QUEUE_SZ=$(CFG_TUD_TASK_QUEUE_SZ) -DCFG_TUD_VENDOR_TX_BUFSIZE=$(CFG_TUD_VENDOR_TX_BUFSIZE) $(EXTRA_FLAGS)
RP_UPLOAD = arduino-cli upload -b $(FQBN) -p "$(FLASH_PORT)" ReversePuckFirmware

.PHONY: format format-check check build build-raytac uf2 package-raytac \
	flash-raytac deploy-raytac provision-raytac-softdevice build-recovery \
	reversepuck reversepuck-flash reversepuck-deploy flash deploy version-stamp \
	xs xs-nrf xs-bridge xs-test xs-publish

## Refresh OpenPuck/git_version.h when its hash no longer matches HEAD (or it is missing),
## so local compiles cannot silently bake in a stale provenance stamp. Guarded, never
## unconditional: CI generates the header once with OPK_BUILD_VERSION set and that env is
## absent during make -- an unguarded re-run would strip the release version from every
## artifact after it. Hash-only compare on purpose: CI trees can gain untracked build dirs
## between the gen step and make, where a dirty-flag compare would trip and re-run it.
version-stamp:
	@hdr=OpenPuck/git_version.h; \
	head=$$(git rev-parse --short=8 HEAD 2>/dev/null || echo unknown); \
	hhash=$$(sed -n 's/^#define OPK_GIT_HASH "\([^"]*\)"$$/\1/p' "$$hdr" 2>/dev/null); \
	[ "$$hhash" = "$$head" ] || ./gen_version.sh

## Compile the firmware with the required USB flags baked in. Override CFG_TUD_HID /
## EXTRA_FLAGS / FQBN as make variables if needed.
build: version-stamp
	arduino-cli compile -b $(FQBN) $(_PATH_FLAGS) --build-property "build.extra_flags=$(USB_EXTRA_FLAGS)" --build-property "compiler.c.elf.extra_flags=$(OPENPUCK_LINK_FLAGS)" OpenPuck

## Build for the Raytac MDBT50Q-CX-40 without replacing its Open DFU bootloader.
## Provenance rides in through `version-stamp` -- see its comment for why the refresh
## is guarded instead of unconditional.
build-raytac: version-stamp
	mkdir -p build/raytac build/cache/raytac
	arduino-cli compile --clean -b adafruit:nrf52:mdbt50qrx \
		--build-path build/cache/raytac \
		--output-dir build/raytac \
		--build-property "build.extra_flags=$(USB_EXTRA_FLAGS) -DOPK_BOARD_MDBT50Q_CX_40=1" \
		--build-property "compiler.c.elf.extra_flags=$(OPENPUCK_LINK_FLAGS)" OpenPuck

## Package an existing Raytac build for its factory Nordic Open DFU bootloader.
package-raytac:
	@test -f build/raytac/OpenPuck.ino.hex || { \
		echo "run 'make build-raytac' first"; exit 1; }
	$(RM) build/raytac/OpenPuck-mdbt50q-cx-40.zip
	nrfutil nrf5sdk-tools pkg generate --hw-version 52 --sd-req 0xB6 \
		--application-version 1 \
		--application build/raytac/OpenPuck.ino.hex \
		build/raytac/OpenPuck-mdbt50q-cx-40.zip

## Program the application package with the device in physical Open DFU mode.
flash-raytac:
	@test -f build/raytac/OpenPuck-mdbt50q-cx-40.zip || { \
		echo "run 'make package-raytac' first"; exit 1; }
	nrfutil device program \
		--firmware build/raytac/OpenPuck-mdbt50q-cx-40.zip \
		--traits nordicDfu

## Build, package, and program the application without changing the SoftDevice.
deploy-raytac:
	$(MAKE) build-raytac
	$(MAKE) package-raytac
	$(MAKE) flash-raytac

## One-time S140 6.1.1 provisioning; re-enter Open DFU before flashing the app.
provision-raytac-softdevice:
	@test -f "$(SOFTDEVICE_HEX)" || { \
		echo "set SOFTDEVICE_HEX to Nordic's S140 6.1.1 HEX"; \
		exit 1; }
	mkdir -p build/raytac
	$(RM) build/raytac/s140-6.1.1.zip
	nrfutil nrf5sdk-tools pkg generate --hw-version 52 \
		--sd-req 0xAE,0xB6 --sd-id 0xB6 \
		--softdevice "$(SOFTDEVICE_HEX)" \
		build/raytac/s140-6.1.1.zip
	nrfutil device program --firmware build/raytac/s140-6.1.1.zip \
		--traits nordicDfu

## One-time factory-reset recovery image (wipes persistent storage once on first boot). See §6 of the build doc.
build-recovery:
	$(MAKE) build BUILD_PATH=$(BUILD_PATH) OUTPUT_DIR=$(OUTPUT_DIR) EXTRA_FLAGS="$(EXTRA_FLAGS) -DOPK_FACTORY_RESET=1"

## Build OpenPuck and convert the .hex into a drag-and-drop .uf2 (build/openpuck/OpenPuck.ino.uf2 by default).
## Same overrides as `build` (CFG_TUD_HID / EXTRA_FLAGS / FQBN), e.g. a recovery UF2:
##   make uf2 EXTRA_FLAGS="-DOPK_FACTORY_RESET=1"
uf2:
	$(MAKE) build BUILD_PATH=$(UF2_BUILD_PATH) OUTPUT_DIR=$(UF2_OUTPUT_DIR) EXTRA_FLAGS="$(EXTRA_FLAGS)"
	./gen_uf2.sh $(UF2_OUTPUT_DIR)/OpenPuck.ino.hex $(UF2_OUTPUT_DIR)/OpenPuck.ino.uf2

# --- SeriousPuck XS: Xbox Series adapter (SeriousPuck/README.md) -------------
# Stacked Seeed XIAO nRF52840 (MODE_XBONE towards the console) + XIAO RP2040 (USB host bridge
# for the auth controller). The XIAO bootloader carries S140 7.3.0, so the
# app starts at 0x27000: Feather pin map with a linker script moved up 4 KB. XS_SD=6 builds
# for a bootloader with S140 6.1.1 (stock Feather layout). The UART runs on pads D6/D7 of both
# boards; XS_UART=d2d3 builds both images for D2/D3 instead.
XS_OUT ?= build/xs
XS_SD ?= 7
XS_UART ?= d6d7
_XS_D2D3 = $(if $(filter d2d3,$(XS_UART)),1,0)
PICO_SDK_PATH ?= $(abspath ../pico-sdk)
_XS_SD7 = $(if $(filter 7,$(XS_SD)),1)
_XS_FLAGS = $(USB_EXTRA_FLAGS) -DSERIOUSPUCK=1 -DSP_UART_D2D3=$(_XS_D2D3) $(if $(_XS_SD7),-DFWUP_APP_BASE=0x27000UL)
_XS_LD = $(if $(_XS_SD7),--build-property "build.ldscript=$(abspath SeriousPuck/nrf52840_s140_v7.ld)")
_XS_NAME = seriouspuck-nrf52840-xiao$(if $(_XS_SD7),,-sd6)

## Build both SeriousPuck XS images into build/xs/.
xs: xs-nrf xs-bridge

## XIAO nRF52840 image (OpenPuck + MODE_XBONE + UART link to the bridge).
xs-nrf:
	mkdir -p $(XS_OUT)
	arduino-cli compile --clean -b $(FQBN) \
		--build-path build/cache/xs-nrf$(XS_SD) --output-dir build/cache/xs-nrf$(XS_SD)/out \
		--build-property "build.extra_flags=$(_XS_FLAGS)" \
		--build-property "compiler.cpp.extra_flags=-std=gnu++17" \
		--build-property "compiler.c.elf.extra_flags=$(OPENPUCK_LINK_FLAGS)" \
		$(_XS_LD) OpenPuck
	./gen_uf2.sh build/cache/xs-nrf$(XS_SD)/out/OpenPuck.ino.hex build/cache/$(_XS_NAME).uf2
	./tools/xs-stamp.py stamp build/cache/$(_XS_NAME).uf2 $(XS_OUT)/$(_XS_NAME).uf2 \
		--source "sd$(XS_SD) $(XS_UART)" OpenPuck SeriousPuck/nrf52840_s140_v7.ld

## XIAO RP2040 image (pico-sdk USB host bridge).
xs-bridge:
	mkdir -p $(XS_OUT)
	cmake -S SeriousPuck/bridge -B build/cache/xs-bridge -DCMAKE_BUILD_TYPE=Release \
		-DPICO_SDK_PATH=$(PICO_SDK_PATH) -DSP_UART_D2D3=$(_XS_D2D3)
	cmake --build build/cache/xs-bridge --parallel
	./tools/xs-stamp.py stamp build/cache/xs-bridge/seriouspuck_bridge.uf2 \
		$(XS_OUT)/seriouspuck-rp2040-bridge.uf2

## Build both images and put them on the panel's "XS firmware" page (then: npm --prefix web run build).
xs-publish: xs
	./tools/publish-xs.sh

## Host unit tests of the SeriousPuck code (no SDK or hardware).
xs-test:
	cmake -S tests/seriouspuck -B build/cache/xs-test
	cmake --build build/cache/xs-test --parallel
	ctest --test-dir build/cache/xs-test --output-on-failure

## Compile the ReversePuck controller dongle firmware (28DE:1302) with its WebUSB vendor flags baked in.
reversepuck:
	arduino-cli compile -b $(FQBN) $(_PATH_FLAGS) --build-property "build.extra_flags=$(RP_USB_FLAGS)" ReversePuckFirmware

## Upload the most recent ReversePuck build. Usage: make reversepuck-flash <port>
reversepuck-flash:
	@[ -n "$(FLASH_PORT)" ] || { echo "usage: make reversepuck-flash <port>   e.g. make reversepuck-flash /dev/cu.usbmodem1101"; exit 1; }
	$(RP_UPLOAD)

## Build then upload the ReversePuck dongle in one step. Usage: make reversepuck-deploy <port>
reversepuck-deploy:
	@[ -n "$(FLASH_PORT)" ] || { echo "usage: make reversepuck-deploy <port>   e.g. make reversepuck-deploy /dev/cu.usbmodem1101"; exit 1; }
	$(MAKE) reversepuck BUILD_PATH=$(BUILD_PATH) OUTPUT_DIR=$(OUTPUT_DIR)
	$(RP_UPLOAD)

## Upload the most recent build. Usage: make flash <port>   e.g.  make flash /dev/cu.usbmodem1101
## The board may need DFU/bootloader mode first (double-tap RST): puck (Steam/Lizard) mode drops the CDC port
## so arduino-cli can't auto-reset it -- see docs/BUILD_AND_DEPLOY.md.
flash:
	@[ -n "$(FLASH_PORT)" ] || { echo "usage: make flash <port>   e.g. make flash /dev/cu.usbmodem1101   (list ports: arduino-cli board list)"; exit 1; }
	$(UPLOAD)

## Build then upload in one step. Usage: make deploy <port>   (same build overrides as `build`).
deploy:
	@[ -n "$(FLASH_PORT)" ] || { echo "usage: make deploy <port>   e.g. make deploy /dev/cu.usbmodem1101"; exit 1; }
	$(MAKE) build BUILD_PATH=$(BUILD_PATH) OUTPUT_DIR=$(OUTPUT_DIR)
	$(UPLOAD)

# Swallow the positional <port> arg so make doesn't error trying to build it as a target. Scoped to things
# that look like a serial port (so a real typo like `make buld` still errors instead of silently no-op'ing).
/dev/% COM% tty% cu.%:
	@:

## Reformat all C/C++ sources in place using the Linux kernel style.
format:
	$(CLANG_FORMAT) -i $(FORMAT_FILES)

## Verify all C/C++ sources are formatted; exit non-zero if any differ.
## Used by CI to reject unformatted code.
format-check:
	$(CLANG_FORMAT) --dry-run --Werror $(FORMAT_FILES)

## Everything CI gates on.
check: format-check
