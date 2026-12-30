#pragma once
// TinyUSB: host only, on the RP2040's native USB port.

#define CFG_TUSB_MCU OPT_MCU_RP2040
#define CFG_TUSB_OS OPT_OS_PICO
#define CFG_TUSB_RHPORT0_MODE OPT_MODE_HOST
#define CFG_TUH_ENABLED 1
#define CFG_TUH_RPI_PIO_USB 0
#define BOARD_TUH_RHPORT 0

#define CFG_TUH_ENUMERATION_BUFSIZE 512

// A powered hub may sit between the port and a controller that draws too much for it.
#define CFG_TUH_HUB 1
#define CFG_TUH_DEVICE_MAX (3 * CFG_TUH_HUB + 1)

// The Xbox controller is handled by the application driver in xbone_host.cpp.
