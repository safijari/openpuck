#pragma once

// Feather nRF52840 and SuperMini / Pro Micro clones: Adafruit UF2 bootloader
// with S140 6.1.1. Pins use the defaults in status_led.h, pwr_switch.h and
// mode_ps5_auth.cpp.
#define OPK_HAS_ADAFRUIT_DFU 1

// first application page, immediately after S140 6.1.1
#define OPK_APP_BASE 0x26000UL
