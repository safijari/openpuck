#pragma once

// Seeed XIAO nRF52840 / Sense: Adafruit UF2 bootloader with S140 7.3.0.
#define OPK_HAS_ADAFRUIT_DFU 1

// S140 7.3.0 is one page larger than 6.1.1. Must match the FLASH origin in
// boards/nrf52840_s140_v7.ld or the staged updater copies to the wrong address.
#define OPK_APP_BASE 0x27000UL

// Blue channel of the active-low RGB LED; the Feather variant doesn't map it.
#define OPK_WAKE_LED_GPIO NRF_GPIO_PIN_MAP(0, 6)
#define OPK_WAKE_LED_ON LOW

// Feather-variant Arduino pin numbers for the D0..D5 header pins. The Pro Micro
// defaults (P0.17/20/22/24) are the XIAO's QSPI flash and charger lines, so
// every external signal is moved onto the header.
#ifndef P5_PIN_INT
#define P5_PIN_INT 18 // D0, P0.02
#endif
#ifndef P5_PIN_CS
#define P5_PIN_CS 19 // D1, P0.03
#endif
#ifndef P5_PIN_SCK
#define P5_PIN_SCK 17 // D2, P0.28
#endif
#ifndef P5_PIN_MOSI
#define P5_PIN_MOSI 20 // D3, P0.29
#endif
#ifndef P5_PIN_MISO
#define P5_PIN_MISO 14 // D4, P0.04
#endif
#ifndef PWR_SWITCH_PIN
#define PWR_SWITCH_PIN 15 // D5, P0.05
#endif
