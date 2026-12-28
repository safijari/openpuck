// bonds.h -- the puck's bond slots + live link state.
//
// The real puck holds four controller bonds and exposes one HID control interface per slot (interface N owns
// slot N). We mirror that: g_slot[N] holds the bond record [8 uuid][16 serial] plus a staging buffer for that
// interface's pending feature-report reply (filled by puck_hid.cpp's command channel). Bonds persist to
// flash (bonds.bin). g_connReplyMs (per-slot, rf_link sets the active one) is the live RF link state, shared
// here so the USB feature handler can report per-slot connection status without depending on the RF layer.
#pragma once
#include <stdint.h>

#define NSLOT 4

// per-slot state (record = [8 uuid][16 serial]) + per-interface response staging
struct Slot {
	uint8_t rec[24];
	bool used;
	// This slot belongs to an Xbox controller over BLE (xbox_link), not to
	// an RF bond. rf_link skips such slots, and rec is only an identity
	// tag. xbox_link stores the assignment itself, so bonds.bin holds the
	// slot as empty.
	bool ble;
	uint8_t resp[63];
	uint16_t resp_len;

	// 0 = none; else the feature-01 cmd byte (0x83/0xAE/0xED/...) just relayed to this slot's controller
	// (puck_hid.cpp handleSet, usbd task) and awaiting its real reply. Cleared by rf_link.cpp (loop/RF
	// context) when the controller has responded to this request and overwrote resp with the response.
	// Not persisted.
	volatile uint8_t pendingQueryCmd;
};
extern Slot g_slot[NSLOT];

// Per-slot link state. g_connReplyMs[i] is the millis() of the last F-type reply on slot i (the
// "controller is alive" timestamp). g_linkRssi (rf_link.h) is also per-slot. Steam reads each slot's
// B4/0x79/0x7B against its own entry here, so the four interfaces present four independent controllers
// (each marked connected on its own).
extern unsigned long g_connReplyMs[NSLOT];
extern volatile bool g_dirty; // bonds changed -> flush to flash from loop()
extern bool g_pairing;

bool recEmpty(const uint8_t *r);
void loadBonds();
void saveBonds();
int bondedSlotCount();
