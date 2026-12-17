#include "host.h"
#include "lizard_map.h"
#include "mode_lizard.h"
#include "usb_tx.h"

using host::Bytes;
using host::lastReport;

#define RID_MOUSE 0x40
#define RID_KEYBOARD 0x41

static Adafruit_USBD_HID hid;

// Each pass sends one report, and a frame queues at most three.
static void flush()
{
	for (int i = 0; i < 3; i++)
		usbTxPump();
}

static void frame(uint32_t buttons)
{
	g_in[0].buttons = buttons;
	rfLizard(&hid, &hid, RID_MOUSE, RID_KEYBOARD);
	flush();
}

static void start()
{
	g_usbMode = MODE_LIZARD;
	defaultLizardMap();
	host::link(0);
}

TEST(lizard_key_is_sent_once_per_edge)
{
	start();
	frame(TB_A);
	frame(TB_A);
	CHECK_EQ(host::reports.size(), 1);
	CHECK_BYTES(lastReport(RID_KEYBOARD),
		    { 0, 0, HID_KEY_ENTER, 0, 0, 0, 0, 0 });
	frame(0);
	CHECK_EQ(host::reports.size(), 2);
	CHECK_BYTES(lastReport(RID_KEYBOARD), { 0, 0, 0, 0, 0, 0, 0, 0 });
}

TEST(lizard_steam_chord_suppresses_the_plain_key)
{
	start();
	frame(TB_X);
	CHECK_EQ(lastReport(RID_KEYBOARD)[2], HID_KEY_PAGE_UP);
	frame(TB_X | TB_STEAM);
	// Win+Ctrl+O, without Page Up alongside it
	CHECK_BYTES(lastReport(RID_KEYBOARD),
		    { 0x09, 0, HID_KEY_O, 0, 0, 0, 0, 0 });
}

TEST(lizard_grip_touch_is_not_a_stick_direction)
{
	start();
	frame(0xF0000000u);
	CHECK_EQ(host::reports.size(), 0);
	g_in[0].ly = 20000;
	frame(0);
	CHECK_EQ(lastReport(RID_KEYBOARD)[2], HID_KEY_ARROW_UP);
}

TEST(lizard_pad_motion_moves_the_mouse)
{
	start();
	g_in[0].rpx = 0;
	g_in[0].rpy = 0;
	frame(TB_RPADT);
	CHECK_EQ(host::reports.size(), 0);
	g_in[0].rpx = 6400;
	g_in[0].rpy = 6400;
	frame(TB_RPADT);
	Bytes mouse = lastReport(RID_MOUSE);
	CHECK_EQ((int8_t)mouse[1], 10);
	CHECK_EQ((int8_t)mouse[2], -10);
}

TEST(lizard_release_lets_go_of_held_input)
{
	start();
	frame(TB_A | TB_R2);
	host::reports.clear();
	rfLizardRelease(&hid, &hid, RID_MOUSE, RID_KEYBOARD);
	flush();
	CHECK_BYTES(lastReport(RID_KEYBOARD), { 0, 0, 0, 0, 0, 0, 0, 0 });
	CHECK_EQ(lastReport(RID_MOUSE)[0], 0);
	// Still held on re-entry: it must be pressed again
	frame(TB_A | TB_R2);
	CHECK_EQ(lastReport(RID_KEYBOARD)[2], HID_KEY_ENTER);
	CHECK_EQ(lastReport(RID_MOUSE)[0], 1);
}
