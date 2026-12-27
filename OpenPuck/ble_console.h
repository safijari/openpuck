// ble_console.h -- the config panel's command channel over Bluetooth LE.
//
// Same wire protocol as the WebUSB channel in webusb_config.cpp -- identical
// opcodes, identical [marker][len][payload] frames -- carried over one GATT
// service instead of a bulk endpoint pair, so the browser panel can reach a
// puck that has no cable to it (docked at a console, or in a PlayStation/Xbox
// mode that exposes no WebUSB interface at all).
//
// The link runs on the vendored bare-metal BLE Link Layer (src/libjoycon2),
// with rf_link's ESB polling moved into the idle gaps between BLE events:
// controllers stay connected while a browser is. That needs every ESB radio
// operation bracketed by rfRadioEnter()/rfRadioLeave() (radio.h).
//
// Off unless g_bleConsoleEn is set: the GATT link is unauthenticated, so anyone
// in radio range can drive the panel while it is on.
#pragma once
#include <stdint.h>

// Vendor service b6f40001-9c8e-4f2a-a1d3-0b7e5c9a2f10:
//   ...0002  notify  device -> host byte stream (frames, split at the ATT MTU)
//   ...0003  write   host -> device byte stream (commands)

// bleConsoleStatus() bits (status blob p[200]).
#define BLECON_ST_ENABLED 0x01u
// advertising or connected
#define BLECON_ST_RUNNING 0x02u
#define BLECON_ST_LINKED 0x04u
// enabled, but Joy-Con 2 mode or a console-wake excursion owns the BLE stack
#define BLECON_ST_BLOCKED 0x08u

// Lifecycle, link upkeep and the notify pump. Call every loop().
void bleConsoleTask();

// Persist the enable and start/stop accordingly (from the next task tick).
void bleConsoleSetEnable(bool on);

// A subscribed browser is on the other end: replies can be queued.
bool bleConsoleUp();
// Bumps on every new link, so the command parser can drop a half-received
// command the previous browser left behind.
uint8_t bleConsoleEpoch();
// Next host->device byte, or -1.
int bleConsoleRead();
// Free bytes in the device->host FIFO.
uint16_t bleConsoleRoom();
// Queue a whole frame, or nothing when it does not fit.
bool bleConsoleWrite(const uint8_t *data, uint16_t len);

// Hand the BLE stack to another user (the Switch console-wake excursion) right
// now: stop advertising and abandon the link. Restarts on its own once
// jc2WakeRadioOwned() clears.
void bleConsoleYield();
// Terminate the link cleanly ahead of an intentional reset, so the browser
// sees the disconnect now rather than after its supervision timeout. Blocks
// for a few connection intervals at most.
void bleConsoleGoodbye();

uint8_t bleConsoleStatus();
// Connection interval in ms (0 = no link), for the panel.
uint8_t bleConsoleIntervalMs();
void bleConsolePrintStatus();
