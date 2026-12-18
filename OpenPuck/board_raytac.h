#pragma once

// Raytac MDBT50Q-CX-40: factory Nordic Open DFU bootloader, S140 6.1.1
// provisioned by provision-raytac-softdevice.

// The staged updater rewrites an Adafruit-format bootloader settings page.
#define OPK_HAS_ADAFRUIT_DFU 0

#define OPK_APP_BASE 0x26000UL

// The borrowed RX variant does not map the CX-40's active-low P0.08 LED.
#define OPK_WAKE_LED_GPIO NRF_GPIO_PIN_MAP(0, 8)
#define OPK_WAKE_LED_ON LOW
