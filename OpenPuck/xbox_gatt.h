// xbox_gatt.h -- HID-over-GATT client for an Xbox controller.
//
// A pure ATT state machine: the caller feeds it the payload of every L2CAP
// frame on CID 4 and sends what xboxGattPop() returns. Handles are always
// discovered, never assumed: they differ between controller models and
// firmware versions.
//
// Discovery: MTU -> primary services -> characteristics of the HID, battery
// and device-information services -> descriptors of each HID report -> Report
// Reference of each (which one is input report 1, which one output report 3)
// -> PnP ID -> battery level -> subscribe.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#define XBG_CID 0x0004u
#define XBG_MTU 100u
#define XBG_PDU_MAX 24u
#define XBG_REPORTS 8u
#define XBG_INPUT_MAX 32u

typedef enum {
	XBG_IDLE = 0,
	XBG_MTU_REQ,
	XBG_SERVICES,
	XBG_CHARS,
	XBG_DESCS,
	XBG_REFS,
	XBG_PNP,
	XBG_BATTERY,
	XBG_SUB_BATTERY,
	XBG_SUB_INPUT,
	XBG_READY,
	XBG_FAILED,
} xbox_gatt_state_t;

typedef struct {
	uint8_t len;
	uint8_t data[XBG_PDU_MAX];
} xbox_gatt_pdu_t;

typedef struct {
	uint16_t val, end; // value handle, last handle of the characteristic
	uint16_t cccd, ref; // descriptor handles, 0 = none
	uint8_t props;
	uint8_t id, type; // Report Reference; type 1 input, 2 output, 3 feature
} xbox_gatt_report_t;

typedef struct {
	xbox_gatt_state_t state;
	uint8_t fail_err; // ATT error code, 0 = malformed or unusable peer
	uint8_t req_op; // request awaiting its response, 0 = none
	uint16_t cursor; // next handle to search from
	uint8_t idx; // service or report being worked on

	uint16_t svc[3][2]; // start / end of HID, battery, device information
	xbox_gatt_report_t rep[XBG_REPORTS];
	uint8_t nrep;
	uint16_t h_input, h_input_cccd, h_output;
	uint16_t h_batt, h_batt_cccd, h_batt_end, h_pnp;

	uint16_t vid, pid, version; // from the PnP ID, 0 = not reported
	uint8_t battery; // percent
	bool battery_new;

	// Newest input report. Only the state matters, so an unread one is
	// replaced; edges shorter than a loop() pass are not worth a queue.
	uint8_t input[XBG_INPUT_MAX];
	uint8_t input_len;
	bool input_new;

	uint8_t qh, qt;
	xbox_gatt_pdu_t q[4];
} xbox_gatt_t;

void xboxGattStart(xbox_gatt_t *g);
void xboxGattRx(xbox_gatt_t *g, const uint8_t *pdu, uint16_t len);
bool xboxGattPop(xbox_gatt_t *g, xbox_gatt_pdu_t *out);
// Write output report 3 (write without response). False when not possible now.
bool xboxGattWriteOutput(xbox_gatt_t *g, const uint8_t *rep, uint8_t len);
// Ask for the battery level; the answer sets battery / battery_new.
void xboxGattReadBattery(xbox_gatt_t *g);
