// Host-side tests for the BLE config console's GATT server
// (OpenPuck/ble_console_gatt.cpp), driven through libjoycon2's loopback
// central: every request below crosses the real Link Layer ARQ, L2CAP
// reassembly and host-profile hook, exactly as a browser's would.
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <vector>

#include "ble_console_gatt.h"
#include "src/libjoycon2/jc2_ll_loopback.h"

typedef std::vector<uint8_t> Bytes;

#define SIDE JC2_SIDE_LEFT
#define CID_ATT 0x0004u
#define CID_SIG 0x0005u
#define CID_SMP 0x0006u

static jc2_lb_central_t g_cent;
static Bytes g_sink;
// Control PDUs the peripheral sent, opcode first.
static std::vector<Bytes> g_ctrl;

static const uint8_t SVC_UUID[16] = { 0x10, 0x2F, 0x9A, 0x5C, 0x7E, 0x0B,
				      0xD3, 0xA1, 0x2A, 0x4F, 0x8E, 0x9C,
				      0x01, 0x00, 0xF4, 0xB6 };

static void sink(const uint8_t *d, uint16_t len)
{
	g_sink.insert(g_sink.end(), d, d + len);
}

// One connection event. Returns the L2CAP frame the peripheral sent, CID
// in *cid, or empty when it sent none (control PDUs are filed in g_ctrl).
static Bytes event(uint8_t llid, const Bytes &tx, uint16_t *cid)
{
	uint8_t rxLlid = 0, rxLen = 0, rx[255];

	assert(jc2_lb_exchange(&g_cent, llid, tx.empty() ? NULL : tx.data(),
			       (uint8_t)tx.size(), &rxLlid, rx, &rxLen, NULL));
	if (rxLen == 0)
		return {};
	if (rxLlid == 3u) {
		g_ctrl.emplace_back(rx, rx + rxLen);
		return {};
	}
	assert(rxLlid == 2u && rxLen >= 4u);
	assert((size_t)(rx[0] | (rx[1] << 8)) == (size_t)rxLen - 4u);
	*cid = (uint16_t)(rx[2] | (rx[3] << 8));
	return Bytes(rx + 4, rx + rxLen);
}

// Send one L2CAP frame and return the peripheral's next frame on that CID.
static Bytes xfer(uint16_t cid, const Bytes &payload, bool expectReply = true)
{
	Bytes pdu = { (uint8_t)payload.size(), (uint8_t)(payload.size() >> 8),
		      (uint8_t)cid, (uint8_t)(cid >> 8) };
	uint16_t gotCid = 0;

	pdu.insert(pdu.end(), payload.begin(), payload.end());
	Bytes r = event(2u, pdu, &gotCid);
	for (int i = 0; r.empty() && i < 8; i++)
		r = event(1u, {}, &gotCid);
	if (!expectReply) {
		assert(r.empty());
		return r;
	}
	assert(!r.empty() && gotCid == cid);
	return r;
}

static Bytes att(const Bytes &req)
{
	return xfer(CID_ATT, req);
}

static void connect()
{
	// CONNECT_IND: InitA, AdvA, AA, CRCInit, WinSize, WinOffset, Interval
	// (15 ms), Latency, Timeout (720 ms), ChM (all 37), Hop 7.
	static const uint8_t ind[34] = {
		0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0xA0, 0xA1, 0xA2,
		0xA3, 0xA4, 0xC5, 0xD6, 0xBE, 0x89, 0x8E, 0x12, 0x34,
		0x56, 0x02, 0x00, 0x00, 0x0C, 0x00, 0x00, 0x00, 0x48,
		0x00, 0xFF, 0xFF, 0xFF, 0xFF, 0x1F, 0x07
	};
	static jc2_ll_callbacks_t cbs;

	jc2_ll_init(&cbs);
	g_sink.clear();
	g_ctrl.clear();
	bleGattInit(SIDE, "OpenPuck TEST", sink);
	jc2_ll_set_profile(bleGattProfile());
	assert(jc2_lb_connect(&g_cent, SIDE, 0x45u, ind));
}

static void expectError(const Bytes &r, uint8_t op, uint16_t handle,
			uint8_t code)
{
	assert(r.size() == 5 && r[0] == 0x01 && r[1] == op);
	assert((uint16_t)(r[2] | (r[3] << 8)) == handle && r[4] == code);
}

// A central that never negotiates Data Length Extension: every reply has
// to fit the 23-octet default, whatever ATT MTU was agreed.
static void test_discovery_at_default_data_length(void)
{
	connect();

	Bytes r = att({ 0x02, 0x05, 0x02 });
	assert((r == Bytes{ 0x03, 0xF7, 0x00 }));
	assert(bleGattMtu() == 247u && bleGattAttMax() == 23u);

	// Primary services: the two 16-bit ones first, ours in a second round.
	r = att({ 0x10, 0x01, 0x00, 0xFF, 0xFF, 0x00, 0x28 });
	assert((r == Bytes{ 0x11, 0x06, 0x01, 0x00, 0x05, 0x00, 0x00, 0x18,
			    0x06, 0x00, 0x06, 0x00, 0x01, 0x18 }));
	r = att({ 0x10, 0x07, 0x00, 0xFF, 0xFF, 0x00, 0x28 });
	assert(r.size() == 22 && r[0] == 0x11 && r[1] == 20);
	assert(r[2] == 7 && r[4] == 12);
	assert(!memcmp(&r[6], SVC_UUID, 16));
	expectError(att({ 0x10, 0x0D, 0x00, 0xFF, 0xFF, 0x00, 0x28 }), 0x10,
		    13, 0x0A);

	// What Web Bluetooth's getPrimaryService(uuid) sends.
	Bytes find = { 0x06, 0x01, 0x00, 0xFF, 0xFF, 0x00, 0x28 };
	find.insert(find.end(), SVC_UUID, SVC_UUID + 16);
	assert((att(find) == Bytes{ 0x07, 0x07, 0x00, 0x0C, 0x00 }));

	// Characteristics: one 21-octet declaration per reply at this size.
	r = att({ 0x08, 0x07, 0x00, 0x0C, 0x00, 0x03, 0x28 });
	assert(r.size() == 23 && r[0] == 0x09 && r[1] == 21);
	assert(r[2] == 8 && r[4] == 0x10 && r[5] == 9 && r[19] == 0x02);
	r = att({ 0x08, 0x09, 0x00, 0x0C, 0x00, 0x03, 0x28 });
	assert(r.size() == 23 && r[2] == 11 && r[4] == 0x0C && r[5] == 12);
	assert(r[19] == 0x03);
	expectError(att({ 0x08, 0x0C, 0x00, 0x0C, 0x00, 0x03, 0x28 }), 0x08,
		    12, 0x0A);

	// Descriptor discovery between the two characteristic values.
	assert((att({ 0x04, 0x0A, 0x00, 0x0A, 0x00 }) ==
		Bytes{ 0x05, 0x01, 0x0A, 0x00, 0x02, 0x29 }));

	r = att({ 0x0A, 0x03, 0x00 });
	assert(r.size() == 14 && r[0] == 0x0B);
	assert(!memcmp(&r[1], "OpenPuck TEST", 13));
	// Read By Type on Device Name, as macOS does right after connecting.
	r = att({ 0x08, 0x01, 0x00, 0xFF, 0xFF, 0x00, 0x2A });
	assert(r[0] == 0x09 && r[1] == 15 && r[2] == 3);
	assert((att({ 0x0C, 0x03, 0x00, 0x09, 0x00 }) ==
		Bytes{ 0x0D, 'T', 'E', 'S', 'T' }));
	expectError(att({ 0x0C, 0x03, 0x00, 0x0E, 0x00 }), 0x0C, 3, 0x07);
}

static void test_stream_both_ways(void)
{
	connect();
	assert(!bleGattSubscribed());
	assert(!bleGattNotify((const uint8_t *)"x", 1));

	assert((att({ 0x12, 0x0A, 0x00, 0x01, 0x00 }) == Bytes{ 0x13 }));
	assert(bleGattSubscribed());
	assert((att({ 0x0A, 0x0A, 0x00 }) == Bytes{ 0x0B, 0x01, 0x00 }));

	// Write Request is acknowledged, Write Command is not; both deliver.
	assert((att({ 0x12, 0x0C, 0x00, 0x02, 0x69, 0x01 }) == Bytes{ 0x13 }));
	xfer(CID_ATT, { 0x52, 0x0C, 0x00, 0x01 }, false);
	assert((g_sink == Bytes{ 0x02, 0x69, 0x01, 0x01 }));

	uint8_t frame[20];
	for (uint8_t i = 0; i < sizeof frame; i++)
		frame[i] = (uint8_t)(0xA5 + i);
	assert(bleGattNotify(frame, sizeof frame));
	uint16_t cid = 0;
	Bytes n = event(1u, {}, &cid);
	assert(cid == CID_ATT && n.size() == 23);
	assert(n[0] == 0x1B && n[1] == 9 && n[2] == 0);
	assert(!memcmp(&n[3], frame, sizeof frame));

	assert((att({ 0x12, 0x0A, 0x00, 0x00, 0x00 }) == Bytes{ 0x13 }));
	assert(!bleGattSubscribed());
}

static void test_refusals(void)
{
	connect();

	// The notify characteristic is neither writable nor readable.
	expectError(att({ 0x12, 0x09, 0x00, 0x00 }), 0x12, 9, 0x03);
	expectError(att({ 0x0A, 0x09, 0x00 }), 0x0A, 9, 0x02);
	expectError(att({ 0x0A, 0x0C, 0x00 }), 0x0A, 12, 0x02);
	expectError(att({ 0x0A, 0x40, 0x00 }), 0x0A, 0x40, 0x01);
	// Prepare Write (long writes) is not offered.
	expectError(att({ 0x16, 0x0C, 0x00, 0x00, 0x00, 0x01 }), 0x16, 0, 0x06);
	// Only primary services group.
	expectError(att({ 0x10, 0x01, 0x00, 0xFF, 0xFF, 0x03, 0x28 }), 0x10, 1,
		    0x10);
	// An unknown command gets no reply, or it would desync the bearer.
	xfer(CID_ATT, { 0xD2, 0x0C, 0x00, 0x01 }, false);
	assert(g_sink.empty());

	// Pairing Request -> Pairing Failed, Pairing Not Supported.
	assert((xfer(CID_SMP, { 0x01, 0x03, 0x00, 0x01, 0x10, 0x00, 0x00 }) ==
		Bytes{ 0x05, 0x05 }));
	// LE Credit Based Connection Request -> Command Reject, same id.
	Bytes rej = xfer(CID_SIG, { 0x14, 0x2A, 0x0A, 0x00, 0x80, 0x00, 0x40,
				    0x00, 0x00, 0x02, 0x40, 0x00, 0x01, 0x00 });
	assert((rej == Bytes{ 0x01, 0x2A, 0x02, 0x00, 0x00, 0x00 }));
}

static void test_data_length_and_features(void)
{
	connect();
	uint16_t cid = 0;

	// The peripheral opens with LL_LENGTH_REQ; answer it like a DLE-capable
	// central and replies may then use the whole ATT MTU.
	event(1u, {}, &cid);
	assert(!g_ctrl.empty() && g_ctrl[0][0] == 0x14);
	event(3u, { 0x15, 0xFB, 0x00, 0x48, 0x08, 0xFB, 0x00, 0x48, 0x08 },
	      &cid);
	assert(bleGattAttMax() == 23u);
	assert((att({ 0x02, 0x05, 0x02 }) == Bytes{ 0x03, 0xF7, 0x00 }));
	assert(bleGattAttMax() == 247u);

	Bytes r = att({ 0x08, 0x07, 0x00, 0x0C, 0x00, 0x03, 0x28 });
	assert(r.size() == 44 && r[1] == 21 && r[2] == 8 && r[23] == 11);

	// A smaller client MTU wins over the link's capacity.
	connect();
	event(1u, {}, &cid);
	event(3u, { 0x15, 0xFB, 0x00, 0x48, 0x08, 0xFB, 0x00, 0x48, 0x08 },
	      &cid);
	assert((att({ 0x02, 0x40, 0x00 }) == Bytes{ 0x03, 0xF7, 0x00 }));
	assert(bleGattMtu() == 64u && bleGattAttMax() == 64u);

	// LL_FEATURE_REQ: the profile's mask, with no encryption bit, replaces
	// the Joy-Con 2 one.
	g_ctrl.clear();
	event(3u, { 0x08, 0xFF, 0xFF, 0xFF, 0xFF, 0, 0, 0, 0 }, &cid);
	for (int i = 0; g_ctrl.empty() && i < 4; i++)
		event(1u, {}, &cid);
	assert(g_ctrl.size() == 1 && g_ctrl[0].size() == 9);
	assert(g_ctrl[0][0] == 0x09 && g_ctrl[0][1] == 0x20);
	assert(g_ctrl[0][2] == 0x41 && !(g_ctrl[0][1] & 0x01));
}

// Clearing the profile must hand the Link Layer back to the Joy-Con 2 GATT
// table untouched: the console and Joy-Con 2 wake share it at runtime.
static void test_profile_removal_restores_joycon(void)
{
	connect();
	jc2_ll_set_profile(NULL);

	Bytes find = { 0x06, 0x01, 0x00, 0xFF, 0xFF, 0x00, 0x28 };
	find.insert(find.end(), SVC_UUID, SVC_UUID + 16);
	Bytes r = att(find);
	assert(r.size() == 5 && r[0] == 0x01 && r[1] == 0x06 && r[4] == 0x0A);
	assert(g_sink.empty());
}

int main(void)
{
	test_discovery_at_default_data_length();
	test_stream_both_ways();
	test_refusals();
	test_data_length_and_features();
	test_profile_removal_restores_joycon();
	printf("PASS: BLE console GATT host tests (5/5 suites)\n");
	return 0;
}
