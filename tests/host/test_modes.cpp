#include "haptics.h"
#include "host.h"
#include "mode_dinput.h"
#include "mode_hidgyro.h"
#include "mode_ps3.h"
#include "mode_ps5.h"
#include "mode_sinput.h"
#include "mode_switch_hori.h"
#include "mode_switch_pro.h"
#include "rf_link.h"
#include "usb_mount.h"

using host::Bytes;
using host::lastReport;
using host::s16;

static void expectIdentity(IController &ctl, uint8_t mode, uint16_t vid,
			   uint16_t pid)
{
	host::boot(ctl, mode);
	CHECK_EQ(host::usb.vid, vid);
	CHECK_EQ(host::usb.pid, pid);
}

// Hosts select their driver by VID/PID, so each mode must present the right one
TEST(identity_dinput)
{
	expectIdentity(g_dinputCtl, MODE_DINPUT, 0x1209, 0x4F50);
}
TEST(identity_dualshock4)
{
	expectIdentity(g_hidGyroCtl, MODE_HIDGYRO, 0x054C, 0x05C4);
}
TEST(identity_dualshock3)
{
	expectIdentity(g_ps3Ctl, MODE_PS3, 0x054C, 0x0268);
}
TEST(identity_dualsense)
{
	expectIdentity(g_ps5Ctl, MODE_PS5, 0x054C, 0x0CE6);
}
TEST(identity_sinput)
{
	expectIdentity(g_sinputCtl, MODE_SINPUT, 0x2E8A, 0x10C6);
}
TEST(identity_horipad)
{
	expectIdentity(g_switchHori, MODE_SW_HORI, 0x0F0D, 0x0092);
}
TEST(identity_switch_pro)
{
	expectIdentity(g_switchPro, MODE_SW_PRO, 0x057E, 0x2009);
}

TEST(reports_stream_every_four_milliseconds)
{
	host::link(0);
	host::boot(g_ps5Ctl, MODE_PS5);
	host::run(400);
	CHECK_EQ(host::reports.size(), 100);
}

TEST(busy_endpoint_gets_no_reports)
{
	host::link(0);
	host::boot(g_ps5Ctl, MODE_PS5);
	host::hidAt(0).isReady = false;
	host::run(100);
	CHECK_EQ(host::reports.size(), 0);
}

TEST(each_controller_drives_its_own_interface)
{
	host::link(1);
	host::link(3);
	host::boot(g_ps5Ctl, MODE_PS5);
	g_in[1].lt = 11;
	g_in[3].lt = 33;
	host::run(1);
	CHECK_EQ(host::reports.size(), 2);
	CHECK(host::reports[0].hid == &host::hidAt(0));
	CHECK_EQ(host::reports[0].data[4], 11);
	CHECK(host::reports[1].hid == &host::hidAt(1));
	CHECK_EQ(host::reports[1].data[4], 33);
}

TEST(dinput_stick_report)
{
	host::link(0);
	host::boot(g_dinputCtl, MODE_DINPUT);
	g_in[0].buttons = TB_A | TB_VIEW | TB_DUP;
	g_in[0].lx = 0x1234;
	g_in[0].ly = INT16_MIN;
	g_in[0].lt = 200;
	host::run(1);
	CHECK_BYTES(lastReport(1), { 0x34, 0x12, 0xFF, 0x7F, 0, 0, 0, 0, 200, 0,
				     0, 0x01, 0x11, 0, 0 });
}

TEST(dinput_pad_axis_holds_until_clicked)
{
	host::link(0);
	host::boot(g_dinputCtl, MODE_DINPUT);
	g_in[0].buttons = TB_LPADT;
	g_in[0].lpx = 1234;
	host::run(4);
	g_in[0].buttons = 0;
	g_in[0].lpx = 0;
	host::run(4);
	CHECK_EQ(s16(lastReport(2), 0), 1234);
	g_in[0].buttons = TB_LPADC;
	host::run(4);
	CHECK_EQ(s16(lastReport(2), 0), 0);
}

TEST(dualsense_input_report)
{
	host::link(0);
	host::boot(g_ps5Ctl, MODE_PS5);
	PuckInput &in = g_in[0];
	in.buttons = TB_A | TB_DRT | TB_LB | TB_STEAM;
	in.ly = INT16_MAX;
	in.gx = 1;
	in.gy = 2;
	in.gz = 3;
	in.ax = 4;
	in.ay = 5;
	in.az = 6;
	host::run(1);
	Bytes r = lastReport(1);
	CHECK_EQ(r.size(), 63);
	CHECK_EQ(r[0], 0x80);
	CHECK_EQ(r[1], 0x01);
	CHECK_EQ(r[7], 0x22); // Cross + d-pad right
	CHECK_EQ(r[8], 0x01); // L1
	CHECK_EQ(r[9], 0x01); // PS
	CHECK_BYTES(Bytes(r.begin() + 15, r.begin() + 27),
		    { 1, 0, 3, 0, 0xFE, 0xFF, 4, 0, 6, 0, 0xFB, 0xFF });
	CHECK_EQ(r[32] & 0x80, 0x80);
	CHECK_EQ(r[36] & 0x80, 0x80);
}

TEST(dualsense_sequence_counts_per_controller)
{
	host::link(0);
	host::link(1);
	host::boot(g_ps5Ctl, MODE_PS5);
	host::run(8);
	CHECK_EQ(host::reports.size(), 4);
	CHECK_EQ(host::reports[0].data[6], 0);
	CHECK_EQ(host::reports[1].data[6], 0);
	CHECK_EQ(host::reports[2].data[6], 1);
	CHECK_EQ(host::reports[3].data[6], 1);
}

TEST(dualsense_pad_mapped_to_stick_is_not_a_touch)
{
	host::link(0);
	g_padStickCfg[ET_DS5][0] = PS_LEFT;
	host::boot(g_ps5Ctl, MODE_PS5);
	g_in[0].buttons = TB_LPADT;
	g_in[0].lpx = INT16_MAX;
	host::run(1);
	Bytes r = lastReport(1);
	CHECK_EQ(r[0], 0xFF);
	CHECK_EQ(r[32] & 0x80, 0x80);
}

TEST(dualsense_rumble_reaches_the_mapped_controller)
{
	host::link(2);
	host::boot(g_ps5Ctl, MODE_PS5);
	g_rumbleScale = 100;
	// Let the link-up handling finish: it relays settings of its own
	host::run(10);
	host::relays.clear();
	// Interrupt OUT: report id leads the data
	const uint8_t out[] = { 0x02, 0x03, 0x00, 0x40, 0xFF };
	const Bytes rumble = { 4, 0xFF, 0xFF, 0xFF, 0xFF, 0, 0x40, 0x40, 0 };
	host::hidAt(0).hostSet(0, HID_REPORT_TYPE_OUTPUT, out, sizeof out);
	host::run(1);
	CHECK_EQ(host::relays.size(), 1);
	CHECK_EQ(host::relays[0].slot, 2);
	CHECK_EQ(host::relays[0].rid, 0x80);
	CHECK(host::relays[0].data == rumble);
	// SET_REPORT on EP0: the stack already stripped the id
	host::hidAt(0).hostSet(2, HID_REPORT_TYPE_OUTPUT, out + 1,
			       sizeof out - 1);
	host::run(1);
	CHECK_EQ(host::relays.size(), 2);
	CHECK(host::relays[1].data == rumble);
	// Too short to hold both motors
	host::hidAt(0).hostSet(0, HID_REPORT_TYPE_OUTPUT, out, 4);
	host::run(1);
	CHECK_EQ(host::relays.size(), 2);
}

TEST(dualsense_controllers_have_distinct_macs)
{
	host::link(0);
	host::link(1);
	host::boot(g_ps5Ctl, MODE_PS5);
	Bytes a(19), b(19);
	CHECK_EQ(host::hidAt(0).hostGet(0x09, HID_REPORT_TYPE_FEATURE, a.data(),
					19),
		 19);
	CHECK_EQ(host::hidAt(1).hostGet(0x09, HID_REPORT_TYPE_FEATURE, b.data(),
					19),
		 19);
	CHECK(a != b);
}

TEST(dualshock4_input_report)
{
	host::link(0);
	host::boot(g_hidGyroCtl, MODE_HIDGYRO);
	g_in[0].buttons = TB_Y | TB_DUP | TB_VIEW | TB_LPADC;
	g_in[0].rt = 255;
	host::run(1);
	Bytes r = lastReport(1);
	CHECK_EQ(r.size(), 63);
	CHECK_EQ(r[4], 0x80); // Triangle + d-pad up
	CHECK_EQ(r[5], 0x28); // Options + R2
	CHECK_EQ(r[6] & 0x03, 0x02); // touchpad click
	CHECK_EQ(r[8], 255);
}

TEST(ps3_streams_neutral_until_a_controller_links)
{
	host::boot(g_ps3Ctl, MODE_PS3);
	g_in[0].buttons = TB_A;
	host::run(4);
	Bytes r = lastReport(1);
	CHECK_EQ(r.size(), 48);
	CHECK_EQ(r[2], 0);
	CHECK_EQ(r[5], 0x80);
	host::link(0);
	host::run(4);
	CHECK_EQ(lastReport(1)[2], 0x40); // Cross
	// Link loss must release held buttons
	host::unlink(0);
	host::run(1300);
	CHECK_EQ(lastReport(1)[2], 0);
}

TEST(ps3_feature_report_replaces_the_prepended_id)
{
	host::boot(g_ps3Ctl, MODE_PS3);
	// TinyUSB writes the id at [0] and passes the callback &buf[1]
	Bytes wire(64, 0xF2);
	CHECK_EQ(host::hidAt(0).hostGet(0xF2, HID_REPORT_TYPE_FEATURE,
					wire.data() + 1, 63),
		 63);
	CHECK_BYTES(Bytes(wire.begin() + 4, wire.begin() + 10),
		    { 0x00, 0x1B, 0xDC, 0x4F, 0x55, 0x80 });
}

TEST(sinput_reports_battery_and_triggers)
{
	host::link(0);
	host::boot(g_sinputCtl, MODE_SINPUT);
	g_battery[0] = 73;
	g_batteryState[0] = 2;
	g_in[0].rt = 255;
	host::run(1);
	Bytes r = lastReport(1);
	CHECK_EQ(r[0], 2); // charging
	CHECK_EQ(r[1], 73);
	CHECK_EQ(s16(r, 14), INT16_MIN);
	CHECK_EQ(s16(r, 16), INT16_MAX);
}

TEST(sinput_answers_a_features_request)
{
	host::link(0);
	host::boot(g_sinputCtl, MODE_SINPUT);
	host::run(1);
	host::reports.clear();
	const uint8_t request[] = { 0x03, 0x02 };
	host::hidAt(0).hostSet(0, HID_REPORT_TYPE_OUTPUT, request,
			       sizeof request);
	CHECK_EQ(host::reports.size(), 0);
	host::run(1);
	CHECK_EQ(host::reports.size(), 1);
	CHECK_EQ(host::reports[0].data[0], 0x02);
}

TEST(horipad_report)
{
	host::link(0);
	host::boot(g_switchHori, MODE_SW_HORI);
	g_abSwap = 0;
	g_in[0].buttons = TB_A | TB_VIEW | TB_DLF;
	g_in[0].lt = 255;
	host::run(1);
	CHECK_BYTES(lastReport(0),
		    { 0x44, 0x02, 6, 0x80, 0x80, 0x80, 0x80, 0 });
	g_abSwap = 1;
	host::run(4);
	CHECK_EQ(lastReport(0)[0], 0x42);
}

TEST(switch_pro_waits_for_the_host_handshake)
{
	host::link(0);
	host::boot(g_switchPro, MODE_SW_PRO);
	host::run(50);
	CHECK_EQ(host::reports.size(), 0);
	// Subcommand 0x03 (set input report mode) with argument 0x30
	uint8_t cmd[12] = { 0x01 };
	cmd[10] = 0x03;
	cmd[11] = 0x30;
	host::hidAt(0).hostSet(0, HID_REPORT_TYPE_OUTPUT, cmd, sizeof cmd);
	host::run(1);
	Bytes ack = lastReport(0x21);
	CHECK_EQ(ack[12], 0x80);
	CHECK_EQ(ack[13], 0x03);
	host::run(8);
	CHECK_EQ(lastReport(0x30).size(), 63);
}

// USB command 0x80: 0x01 asks for the MAC, 0x02 and 0x03 are echoed back
static void switchProCommand(uint8_t command)
{
	const uint8_t out[] = { 0x80, command };
	host::hidAt(0).hostSet(0, HID_REPORT_TYPE_OUTPUT, out, sizeof out);
}

TEST(switch_pro_replies_keep_order_one_per_pass)
{
	host::link(0);
	host::boot(g_switchPro, MODE_SW_PRO);
	// Enough rounds to reuse entries, which must not leak the longer MAC
	// reply into a short one
	for (int round = 0; round < 10; round++) {
		host::reports.clear();
		for (uint8_t command : { 1, 2, 3 })
			switchProCommand(command);
		CHECK_EQ(host::reports.size(), 0);
		for (uint8_t command : { 1, 2, 3 }) {
			host::run(1);
			CHECK_EQ(host::reports.size(), command);
			Bytes reply = lastReport(0x81);
			CHECK_EQ(reply.size(), 63);
			CHECK_EQ(reply[0], command);
			if (command == 1)
				continue;
			Bytes echo(63);
			echo[0] = command;
			CHECK(reply == echo);
		}
	}
}

TEST(switch_pro_keeps_the_first_seven_replies)
{
	host::link(0);
	host::boot(g_switchPro, MODE_SW_PRO);
	switchProCommand(3);
	for (int i = 0; i < 9; i++)
		switchProCommand(2);
	host::run(20);
	CHECK_EQ(host::reports.size(), 7);
	CHECK_EQ(host::reports[0].data[0], 3);
}

TEST(switch_pro_reenumeration_discards_replies)
{
	host::link(0);
	host::boot(g_switchPro, MODE_SW_PRO);
	switchProCommand(2);
	usbReenumerate(1);
	host::run(5);
	CHECK_EQ(host::reports.size(), 0);
}

TEST(switch_pro_calibration_survives_a_reboot)
{
	host::link(0);
	host::boot(g_switchPro, MODE_SW_PRO);
	// Subcommand 0x11 (SPI write): 2 bytes at 0x8026, the user IMU area
	uint8_t cmd[18] = { 0x01 };
	cmd[10] = 0x11;
	cmd[11] = 0x26;
	cmd[12] = 0x80;
	cmd[15] = 2;
	cmd[16] = 0xB2;
	cmd[17] = 0xA1;
	host::hidAt(0).hostSet(0, HID_REPORT_TYPE_OUTPUT, cmd, sizeof cmd);
	// The callback runs on the USB task, where flash I/O is not allowed
	CHECK_EQ(InternalFS.files.count("/swimucal0.bin"), 0);
	host::run(300);
	const Bytes &saved = InternalFS.files.at("/swimucal0.bin");
	CHECK_EQ(saved[0x26], 0xB2);
	CHECK_EQ(saved[0x27], 0xA1);
}

#define CODE_BACK 9
#define CODE_START 10

// Remap L4, then QAM, to Back and Start. `offset` is the report byte that
// holds both buttons.
static void expectBackAndStart(IController &ctl, uint8_t mode, uint8_t rid,
			       size_t offset, uint8_t back, uint8_t start)
{
	g_type[etypeForMode(mode)] = {};
	host::link(0);
	host::boot(ctl, mode);
	for (uint8_t code : { CODE_BACK, CODE_START }) {
		uint8_t expected = code == CODE_BACK ? back : start;
		g_back[0] = code;
		g_in[0].buttons = TB_L4;
		host::run(4);
		CHECK_EQ(lastReport(rid)[offset], expected);
		g_back[0] = 0;
		g_qamMap = code;
		g_in[0].buttons = TB_QAM;
		host::run(4);
		CHECK_EQ(lastReport(rid)[offset], expected);
		g_qamMap = 0;
	}
}

TEST(dualsense_remaps_back_and_start)
{
	expectBackAndStart(g_ps5Ctl, MODE_PS5, 1, 8, 0x10, 0x20);
}

TEST(dualshock4_remaps_back_and_start)
{
	expectBackAndStart(g_hidGyroCtl, MODE_HIDGYRO, 1, 5, 0x10, 0x20);
}

TEST(ps3_remaps_back_and_start)
{
	expectBackAndStart(g_ps3Ctl, MODE_PS3, 1, 1, 0x01, 0x08);
}

TEST(horipad_remaps_back_and_start)
{
	expectBackAndStart(g_switchHori, MODE_SW_HORI, 0, 1, 0x01, 0x02);
}

TEST(horipad_hides_every_mode_switch_chord_button)
{
	host::link(0);
	g_type[ET_SWITCH] = {};
	host::boot(g_switchHori, MODE_SW_HORI);
	for (uint32_t button :
	     { TB_A, TB_B, TB_X, TB_Y, TB_DUP, TB_DDN, TB_DLF, TB_DRT }) {
		g_in[0].buttons = TB_L4 | TB_R4 | TB_L5 | TB_R5 | button;
		host::run(4);
		CHECK_BYTES(lastReport(0),
			    { 0, 0, 8, 0x80, 0x80, 0x80, 0x80, 0 });
	}
}
