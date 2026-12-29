// ble_console_gatt.h -- GATT server behind the BLE config console.
//
// One vendor service, b6f40001-9c8e-4f2a-a1d3-0b7e5c9a2f10, carrying a byte
// stream each way:
//   ...0002  notify              device -> host
//   ...0003  write / write-cmd   host -> device
// plus the mandatory GAP service. Installed on the Link Layer as a host profile
// (jc2_ll_set_profile); everything inbound runs in the Link Layer's bottom-half
// IRQ, including the sink callback. No pairing or encryption: SMP requests are
// refused.
#pragma once
#include <stdint.h>
#include "src/libjoycon2/jc2_ll.h"
#include "src/libjoycon2/jc2_ll_core.h"

// Server ATT MTU: the largest that still fits a single 251-octet LL PDU, which
// is all this Link Layer ever transmits (no L2CAP fragmentation on TX).
#define BLE_GATT_MTU 247u

// Little-endian, as it goes into the advertising payload.
extern const uint8_t BLE_GATT_SVC_UUID[16];

// name: the GAP Device Name (truncated to 19 chars). sink receives every byte
// run the host writes, from IRQ context.
void bleGattInit(uint8_t side, const char *name,
		 void (*sink)(const uint8_t *data, uint16_t len));
// Back to the defaults a fresh connection starts with (MTU 23, unsubscribed).
void bleGattLinkReset();
const jc2_ll_profile_t *bleGattProfile();

bool bleGattSubscribed();
uint16_t bleGattMtu();
// Largest ATT PDU that currently goes out in one LL PDU; a notification
// carries 3 fewer payload bytes.
uint16_t bleGattAttMax();
// Queue one notification; false when unsubscribed or the Link Layer is full.
bool bleGattNotify(const uint8_t *data, uint16_t len);
