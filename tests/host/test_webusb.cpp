#include "host.h"
#include "lizard_map.h"
#include "mode_dinput.h"
#include "rf_link.h"

using host::Bytes;

// Panel commands
enum {
	GET_STATUS = 0x01,
	SET_FIELD = 0x02,
	GET_FLIGHT = 0x10,
	GET_LIZARD_LEGACY = 0x11,
	GET_LIZARD = 0x17,
};

static const size_t STATUS_FRAME = 2 + 195;

static void start()
{
	host::boot(g_dinputCtl, MODE_DINPUT);
	host::panelConnected = true;
	host::run(1);
}

// A full map whose bytes all differ from their neighbours, so a lost, repeated
// or misplaced piece cannot go unnoticed.
static void fillLizardMap()
{
	uint8_t *bytes = (uint8_t *)g_lizardMap.bindings;
	for (size_t i = 0; i < sizeof g_lizardMap.bindings; i++)
		bytes[i] = (uint8_t)(i * 7 + i / 256);
	g_lizardMap.count = LZ_MAX_BINDINGS;
}

// Bindings travel in their in-memory layout: 8 bytes of output, then the two
// little-endian masks.
static Bytes lizardFrame()
{
	const uint8_t *bytes = (const uint8_t *)g_lizardMap.bindings;
	Bytes frame = { 0xAA, LZ_MAX_BINDINGS };
	frame.insert(frame.end(), bytes, bytes + sizeof g_lizardMap.bindings);
	return frame;
}

static Bytes readSlowly(size_t perMs, unsigned ms)
{
	Bytes received;
	while (ms--) {
		host::run(1);
		Bytes piece = host::panelRead(perMs);
		received.insert(received.end(), piece.begin(), piece.end());
	}
	return received;
}

static void checkStatusArrives()
{
	host::panelSend({ GET_STATUS });
	host::run(2);
	Bytes status = host::panelRead();
	CHECK_EQ(status.size(), STATUS_FRAME);
	CHECK_EQ(status[0], 0xA5);
}

TEST(webusb_lizard_map_reaches_a_slow_reader_intact)
{
	start();
	fillLizardMap();
	host::panelSend({ GET_LIZARD });
	Bytes received = readSlowly(7, 200);
	CHECK_EQ(received.size(), 770);
	CHECK(received == lizardFrame());
	checkStatusArrives();
}

TEST(webusb_other_replies_do_not_split_the_lizard_map)
{
	start();
	fillLizardMap();
	host::panelSend({ GET_LIZARD });
	host::run(1);
	// The panel reads everything each time, so there is room for these
	// replies while the map is still going out
	host::panelSend({ GET_FLIGHT, 1, GET_STATUS });
	Bytes received = host::panelRead();
	Bytes rest = readSlowly(SIZE_MAX, 20);
	received.insert(received.end(), rest.begin(), rest.end());
	Bytes map = lizardFrame();
	CHECK(received.size() > map.size());
	CHECK(Bytes(received.begin(), received.begin() + map.size()) == map);
	// Then flight header, flight end and status, each whole
	size_t at = map.size();
	for (uint8_t marker : { 0xA8, 0xA8, 0xA5 }) {
		CHECK_EQ(received.at(at), marker);
		at += 2 + received.at(at + 1);
	}
	CHECK_EQ(at, received.size());
}

TEST(webusb_legacy_lizard_map_reaches_a_slow_reader)
{
	start();
	fillLizardMap();
	host::panelSend({ GET_LIZARD_LEGACY });
	Bytes received = readSlowly(7, 200);
	CHECK_EQ(received.size(), 2 + LZ_MAX_BINDINGS * 16);
	for (unsigned i = 0; i < LZ_MAX_BINDINGS; i++) {
		const LizardBinding &binding = g_lizardMap.bindings[i];
		const uint8_t *record = &received[2 + i * 16];
		CHECK_EQ(record[0], binding.outType);
		CHECK_EQ(record[7], binding.outData[6]);
		CHECK_EQ(record[8], binding.trigMask & 0xFF);
		CHECK_EQ(record[12], binding.holdMask & 0xFF);
	}
}

TEST(webusb_lizard_map_survives_a_pause)
{
	start();
	fillLizardMap();
	host::panelSend({ GET_LIZARD });
	host::run(900);
	CHECK(readSlowly(64, 50) == lizardFrame());
}

TEST(webusb_lizard_map_is_abandoned_if_the_panel_stops_reading)
{
	start();
	fillLizardMap();
	host::panelSend({ GET_LIZARD });
	host::run(1100);
	CHECK_EQ(host::panelRead().size(), CFG_TUD_VENDOR_TX_BUFSIZE);
	host::run(10);
	CHECK_EQ(host::panelRead().size(), 0);
	checkStatusArrives();
}

TEST(webusb_lizard_map_is_abandoned_if_the_panel_disconnects)
{
	start();
	fillLizardMap();
	host::panelSend({ GET_LIZARD });
	host::run(1);
	host::panelConnected = false;
	host::panelRead();
	host::run(1);
	host::panelConnected = true;
	checkStatusArrives();
}

TEST(webusb_runtime_only_fields_do_not_write_flash)
{
	start();
	InternalFS.files.clear();
	for (uint8_t field = 10; field <= 15; field++)
		host::panelSend({ SET_FIELD, field, 1 });
	host::run(1);
	// Applied, but not saved
	CHECK_EQ(g_e7b, 1);
	CHECK_EQ(g_qos, 1);
	CHECK(InternalFS.files.empty());
	host::panelSend({ SET_FIELD, 1, 30 });
	host::run(1);
	CHECK_EQ(g_mDiv, 30);
	CHECK_EQ(InternalFS.files.size(), 1);
}
