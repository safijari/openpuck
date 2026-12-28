// xbox_link.h -- Xbox Wireless Controllers over Bluetooth LE as puck inputs
// (docs/XBOXBT.md).
//
// The puck is the BLE central for up to XBT_PADS controllers. Each paired pad
// permanently owns one bond slot and feeds the same g_in[] / g_connReplyMs[] /
// onReport45() contract rf_link feeds for a Steam Controller, so every USB mode
// treats it like one.
//
// Order: a pad's player position is the rank of its bond slot, stored with the
// bond. It does not depend on which pad was switched on first, and survives
// reboots. xboxLinkSwap() exchanges the slots of the two pads.
//
// Radio: the pads use Link Layer links of their own (XBT_LINK0 and up), so they
// run alongside the BLE config console and a Switch console-wake excursion.
// Only Joy-Con 2 mode keeps the Link Layer to itself.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#define XBT_PADS 2u
#define XBT_LINK0 2u

typedef enum {
	XBP_EMPTY = 0, // no pad paired here
	XBP_OFF, // paired; not looking for it (auto-reconnect is off)
	XBP_SEARCHING, // paired; connects as soon as it is switched on
	XBP_CONNECTING, // CONNECT_IND sent, or the link is being set up
	XBP_READY, // streaming input
	XBP_HOLD, // told to disconnect; ignored until it is switched off
	XBP_CLOSING, // link going down
} xbt_pad_state_t;

typedef enum {
	XBT_PAIR_IDLE = 0,
	XBT_PAIR_SCANNING, // waiting for a controller in pairing mode
	XBT_PAIR_LINKING, // found one, setting it up
	XBT_PAIR_DONE, // the last attempt succeeded
	XBT_PAIR_FAILED, // the last attempt failed, see the error
} xbt_pair_state_t;

typedef enum {
	XBT_ERR_NONE = 0,
	XBT_ERR_TIMEOUT, // no controller in pairing mode was heard
	XBT_ERR_FULL, // both positions taken, and it was not one of ours
	XBT_ERR_NO_SLOT, // all bond slots belong to Steam Controllers
	XBT_ERR_NOT_XBOX, // the device has no Xbox controller reports
	XBT_ERR_AUTH, // pairing or encryption was refused
	XBT_ERR_LOST, // the link dropped during setup
	XBT_ERR_KEY_LOST, // the pad forgot us: it has to be paired again
	XBT_ERR_BLOCKED, // Joy-Con 2 mode owns the radio
} xbt_err_t;

// What the panel shows. Entry i is Link Layer link i, not player i: sort by
// slot for the player order.
typedef struct {
	uint8_t state; // xbt_pad_state_t
	uint8_t err; // xbt_err_t of the last failed connection
	uint8_t slot; // bond slot, 0xFF = none
	uint8_t battery; // percent, 0 = unknown
	uint8_t interval_125; // connection interval, 0 = not connected
	uint8_t addr[6]; // least significant octet first
	uint16_t pid;
} xbt_pad_info_t;

typedef struct {
	bool autoconn;
	bool blocked;
	uint8_t pair; // xbt_pair_state_t
	uint8_t pair_err; // xbt_err_t
	uint8_t pair_secs; // seconds left while scanning
	xbt_pad_info_t pad[XBT_PADS];
} xbt_info_t;

void xboxLinkInit(); // after loadBonds(): give the paired pads their slots
void xboxLinkTask(); // every loop() pass
void xboxLinkInfo(xbt_info_t *out);

void xboxLinkPair();
void xboxLinkPairCancel();
void xboxLinkUnpair(uint8_t pad);
void xboxLinkIdentify(uint8_t pad);
void xboxLinkDisconnect(uint8_t pad);
void xboxLinkConnect(uint8_t pad); // end a hold, retry now
void xboxLinkSwap();
void xboxLinkSetAuto(bool on);

// The WebUSB / BLE panel's action byte (config field 106).
#define XBT_ACT_PAIR 0x01u
#define XBT_ACT_CANCEL 0x02u
#define XBT_ACT_SWAP 0x03u
#define XBT_ACT_UNPAIR 0x10u // low nibble = pad
#define XBT_ACT_IDENTIFY 0x20u
#define XBT_ACT_DISCONNECT 0x30u
#define XBT_ACT_CONNECT 0x40u
void xboxLinkAction(uint8_t action);

// True while the Link Layer may be using the radio for a pad; rf_link then only
// runs inside Link Layer gaps (rfRadioEnter()).
bool xboxLinkRadioBusy();

// Is this an Xbox controller in pairing mode? Runs in the radio ISR.
bool xboxAdvIsPairing(uint8_t hdr, const uint8_t *payload, uint8_t len);

#if defined(OPK_HOST_TEST)
void xboxLinkPoll(uint32_t now);
void xboxLinkTestReset(bool wipe_file);
extern uint8_t g_xbtTestMode;
#endif
