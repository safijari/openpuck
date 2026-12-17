#include "host.h"
#include "puck_hid.h"
#include "steam_commands.h"
#include <algorithm>

// Feature SET on report 2 (answered by the puck itself), tagged with `value`.
static void setFeature(uint8_t slot, uint8_t value)
{
	const uint8_t cmd[] = { 0xC0, 2, value, 0xEE };
	host::hidAt(slot).hostSet(2, HID_REPORT_TYPE_FEATURE, cmd, sizeof cmd);
}

static std::string setLine(unsigned slot, unsigned value)
{
	char line[96];
	snprintf(line, sizeof line,
		 "# FC SET if=%u rid=2 cmd=C0 len=2: "
		 "%02X EE 00 00 00 00 00 00 00 00\n",
		 slot, value);
	return line;
}

static void start()
{
	host::link(0);
	host::boot(g_steamPuck, MODE_STEAM);
	host::run(1);
	host::serialOut.clear();
}

TEST(command_log_prints_from_the_loop_in_order)
{
	start();
	setFeature(0, 0x11);
	setFeature(3, 0x22);
	uint8_t reply[63];
	host::hidAt(3).hostGet(2, HID_REPORT_TYPE_FEATURE, reply, sizeof reply);
	// Printing on the USB task could overflow its stack
	CHECK(host::serialOut.empty());
	host::run(1);
	CHECK(host::serialOut == setLine(0, 0x11) + setLine(3, 0x22) +
					 "# FC GET if=3 rid=2 cmd=C0 len=63: "
					 "22 EE 00 00 00 00 00 00 00 00\n");
}

TEST(command_log_keeps_the_first_31_when_serial_is_blocked)
{
	start();
	host::serialSpace = 69;
	for (int i = 0; i < 40; i++)
		setFeature(0, (uint8_t)i);
	host::run(5);
	CHECK(host::serialOut.empty());
	host::serialSpace = 70;
	host::run(1);
	std::string expected;
	for (int i = 0; i < 31; i++)
		expected += setLine(0, i);
	CHECK(host::serialOut == expected);
}

TEST(command_log_can_be_turned_off)
{
	start();
	g_cmdCapture = false;
	setFeature(0, 1);
	host::run(1);
	CHECK(host::serialOut.empty());
}

// ---- connection reports ----

// The state carried by every 0x79 report sent so far: 1 = gone, 2 = connected.
static host::Bytes connectionReports()
{
	host::Bytes states;
	for (const host::Report &report : host::reports)
		if (report.rid == 0x79)
			states.push_back(report.data.at(0));
	return states;
}

// Steam's lizard-off settings write, which it repeats every ~3 s while open.
static void steamHeartbeat(uint8_t slot)
{
	const uint8_t cmd[] = { 0x87, 3, SETTING_LIZARD_MODE, 0, 0 };
	host::hidAt(slot).hostSet(1, HID_REPORT_TYPE_FEATURE, cmd, sizeof cmd);
}

TEST(puck_busy_endpoint_does_not_repeat_the_connection_report)
{
	start();
	steamHeartbeat(0);
	for (int i = 0; i < 2000; i++) {
		host::hidAt(0).isReady = i % 2;
		host::run(1);
	}
	CHECK_BYTES(connectionReports(), { 2 });
}

TEST(puck_repeats_connected_until_steam_responds)
{
	start();
	host::run(1600);
	CHECK_BYTES(connectionReports(), { 2, 2, 2 });
	steamHeartbeat(0);
	host::run(5000);
	CHECK_BYTES(connectionReports(), { 2, 2, 2 });
}

TEST(puck_reports_a_disconnect_for_a_limited_time)
{
	start();
	steamHeartbeat(0);
	host::unlink(0);
	host::run(310);
	CHECK_BYTES(connectionReports(), { 2, 1 });
	host::run(6000);
	size_t sent = connectionReports().size();
	CHECK(sent > 2);
	host::run(6000);
	CHECK_EQ(connectionReports().size(), sent);
	host::link(0);
	host::run(1);
	CHECK_EQ(connectionReports().back(), 2);
}

TEST(puck_reports_the_connection_again_after_a_usb_replug)
{
	start();
	steamHeartbeat(0);
	host::run(10);
	host::usb.unmounted = true;
	host::hidAt(0).isReady = false;
	host::run(10);
	host::usb.unmounted = false;
	host::hidAt(0).isReady = true;
	host::run(10);
	CHECK_BYTES(connectionReports(), { 2, 2 });
}

// ---- queries relayed to the controller ----

static const uint8_t QUERY_ATTRIBUTES = 0x83, QUERY_STRING = 0xAE;

static void command(uint8_t slot, const host::Bytes &cmd)
{
	// A heap copy of the exact size, so --asan sees any read past the end
	std::vector<uint8_t> exact(cmd);
	exact.shrink_to_fit();
	host::hidAt(slot).hostSet(1, HID_REPORT_TYPE_FEATURE, exact.data(),
				  (uint16_t)exact.size());
}

// The answer to a feature read, or nothing if the read stalls so the host
// tries again.
static host::Bytes answer(uint8_t slot)
{
	uint8_t reply[63];
	uint16_t len = host::hidAt(slot).hostGet(1, HID_REPORT_TYPE_FEATURE,
						 reply, sizeof reply);
	if (len == 0xFFFF)
		return {};
	CHECK_EQ(len, sizeof reply);
	return { reply, reply + 2 + reply[1] };
}

// rf_link.cpp stores a reply only while the slot still waits for that command.
static void controllerReplies(uint8_t slot, const host::Bytes &reply)
{
	Slot &s = g_slot[slot];
	if (s.pendingQueryCmd != reply.at(0))
		return;
	std::copy(reply.begin(), reply.end(), s.resp);
	s.resp_len = sizeof s.resp;
	s.pendingQueryCmd = 0;
}

TEST(puck_query_stalls_until_the_controller_replies)
{
	start();
	host::relays.clear();
	command(0, { QUERY_ATTRIBUTES, 0 });
	CHECK_BYTES(answer(0), {});
	host::run(1);
	CHECK_EQ(host::relays.size(), 1);
	CHECK_EQ(host::relays[0].rid, QUERY_ATTRIBUTES);
	CHECK(host::relays[0].expectsReply);
	controllerReplies(0, { QUERY_ATTRIBUTES, 2, 0xAB, 0xCD });
	CHECK_BYTES(answer(0), { QUERY_ATTRIBUTES, 2, 0xAB, 0xCD });
}

TEST(puck_lost_reply_does_not_block_a_locally_answered_query)
{
	start();
	command(0, { QUERY_ATTRIBUTES, 0 });
	CHECK_BYTES(answer(0), {});
	// 0xB4 asks the puck, not the controller, for the wireless state
	command(0, { 0xB4, 1, 0x55 });
	CHECK_BYTES(answer(0), { 0xB4, 1, 0x55 });
	controllerReplies(0, { QUERY_ATTRIBUTES, 1, 0xAB });
	CHECK_BYTES(answer(0), { 0xB4, 1, 0x55 });
}

TEST(puck_lost_reply_does_not_block_the_next_controller_query)
{
	start();
	command(0, { QUERY_ATTRIBUTES, 0 });
	command(0, { QUERY_STRING, 1, 4 });
	controllerReplies(0, { QUERY_ATTRIBUTES, 1, 0xAB });
	CHECK_BYTES(answer(0), {});
	controllerReplies(0, { QUERY_STRING, 2, 4, 'M' });
	CHECK_BYTES(answer(0), { QUERY_STRING, 2, 4, 'M' });
}

TEST(puck_lost_reply_does_not_block_a_query_after_the_link_drops)
{
	start();
	command(0, { QUERY_ATTRIBUTES, 0 });
	host::unlink(0);
	host::run(400);
	command(0, { QUERY_STRING, 1, 4 });
	CHECK_BYTES(answer(0), { QUERY_STRING, 1, 4 });
}

TEST(puck_writes_between_a_query_and_its_read_keep_the_reply)
{
	start();
	const host::Bytes haptic = { 0x8F, 2, 1, 2 };
	const host::Bytes settings = { 0x87, 3, SETTING_LIZARD_MODE, 0, 0 };
	for (const host::Bytes &write : { haptic, settings }) {
		command(0, { QUERY_ATTRIBUTES, 0 });
		command(0, write);
		CHECK_BYTES(answer(0), {});
		controllerReplies(0, { QUERY_ATTRIBUTES, 1, 0xAB });
		CHECK_BYTES(answer(0), { QUERY_ATTRIBUTES, 1, 0xAB });
	}
}

// ---- settings writes ----

TEST(puck_lizard_off_setting_is_found_anywhere_in_the_payload)
{
	start();
	CHECK(puckLizardActive());
	command(0, { 0x87, 6, 45, 100, 0, SETTING_LIZARD_MODE, 0, 0 });
	CHECK(!puckLizardActive());
}

TEST(puck_malformed_settings_writes_are_ignored)
{
	start();
	const uint8_t liz = SETTING_LIZARD_MODE;
	command(0, { 0x87 });
	command(0, { 0x87, 0 });
	command(0, { 0x87, 255 });
	// Cut short inside the lizard setting
	command(0, { 0x87, 3, liz });
	command(0, { 0x87, 3, liz, 0 });
	command(0, { 0x87, 60, 45, 100, 0, liz, 0 });
	// The host declares fewer bytes than it sent
	command(0, { 0x87, 2, liz, 0, 0 });
	command(0, { 0x87, 3, 45, 100, 0, liz, 0, 0 });
	// A full report of zeros, claiming to be longer than it is
	host::Bytes full(63);
	full[0] = 0x87;
	full[1] = 255;
	command(0, full);
	CHECK(puckLizardActive());
}

// ---- input forwarding ----

// An input report holding A, as rf_link passes it: id, counter, then the body.
static void pressA(uint8_t slot)
{
	uint8_t report[46] = { 0x45, 1, TB_A };
	g_steamPuck.onReport45(slot, report, true, sizeof report);
}

TEST(puck_releases_held_buttons_when_steam_closes)
{
	host::link(2);
	start();
	steamHeartbeat(0);
	host::run(1);
	pressA(0);
	pressA(2);
	host::run(10);
	CHECK_EQ(host::lastReport(0x45)[1], TB_A);
	host::reports.clear();
	// Steam is considered closed 7 s after its last write. The release must
	// not be lost if an endpoint is busy at that moment.
	host::run(6000);
	host::hidAt(0).isReady = false;
	host::run(1500);
	CHECK(puckLizardActive());
	host::hidAt(0).isReady = true;
	host::run(5);
	for (uint8_t slot : { 0, 2 }) {
		unsigned releases = 0;
		for (const host::Report &report : host::reports) {
			if (report.rid != 0x45 ||
			    report.hid != &host::hidAt(slot))
				continue;
			releases++;
			CHECK(report.data == host::Bytes(45));
		}
		CHECK_EQ(releases, 1);
	}
}
