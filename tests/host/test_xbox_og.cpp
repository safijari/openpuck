#include "gamepad_util.h"
#include "host.h"
#include "mode_xbox_og.h"
extern "C" {
#include <device/usbd_pvt.h>
}
#include "usb_app_drivers.h"

using host::Bytes;
using host::s16;

static uint8_t inEndpoint;

// Boot and enumerate, as TinyUSB does when the console configures the device.
static void start()
{
	host::link(0);
	host::boot(g_xboxOgCtl, MODE_XBOX_OG);
	uint8_t descriptor[64];
	uint16_t len = host::usb.interfaces.at(0)->getInterfaceDescriptor(
		0, descriptor, sizeof descriptor);
	const usbd_class_driver_t *driver = xboxOgClassDriver();
	driver->init();
	CHECK_EQ(driver->open(0, (const tusb_desc_interface_t *)descriptor,
			      len),
		 len);
	for (int ep = 0x81; ep < 0x90; ep++)
		if (host::endpoints[ep].opened)
			inEndpoint = (uint8_t)ep;
	CHECK(inEndpoint);
	host::run(1);
}

// Let the console collect whatever is in the IN endpoint.
static Bytes collect()
{
	host::Endpoint &endpoint = host::endpoints[inEndpoint];
	if (!endpoint.busy)
		return {};
	Bytes data(endpoint.buffer, endpoint.buffer + endpoint.length);
	endpoint.busy = false;
	xboxOgClassDriver()->xfer_cb(0, inEndpoint, XFER_RESULT_SUCCESS,
				     endpoint.length);
	return data;
}

static void put16(Bytes &report, size_t offset, int value)
{
	report.at(offset) = (uint8_t)value;
	report.at(offset + 1) = (uint8_t)(value >> 8);
}

// Build a raw controller report. 0x47 carries a timestamp ahead of the pads,
// which moves them up two bytes.
static Bytes rawReport(uint8_t rid, uint32_t buttons)
{
	Bytes raw(rid == 0x42 ? 54 : 46);
	size_t pads = rid == 0x47 ? 20 : 18;
	raw[0] = rid;
	raw[1] = 0x99;
	put16(raw, 2, (int)(buttons & 0xFFFF));
	put16(raw, 4, (int)(buttons >> 16));
	put16(raw, 6, 0x4000); // left trigger
	put16(raw, 8, 0x7FFF); // right trigger
	put16(raw, 10, 1000); // left stick
	put16(raw, 12, -2000);
	put16(raw, 14, 3000); // right stick
	put16(raw, 16, -4000);
	if (rid == 0x47)
		put16(raw, 18, 0x7A7A);
	put16(raw, pads, 11000); // left pad
	put16(raw, pads + 2, -12000);
	put16(raw, pads + 4, 0x6B6B); // left pad pressure
	put16(raw, pads + 6, 13000); // right pad
	put16(raw, pads + 8, -14000);
	put16(raw, pads + 10, 0x5C5C);
	return raw;
}

static Bytes deliver(const Bytes &raw, int slot = 0)
{
	collect();
	g_xboxOgCtl.onReport45(slot, raw.data(), true, (uint8_t)raw.size());
	host::run(1);
	return collect();
}

TEST(xbox_og_decodes_every_input_report_type)
{
	start();
	for (uint8_t rid : { 0x45, 0x42, 0x47 }) {
		Bytes report = deliver(
			rawReport(rid, TB_A | TB_Y | TB_LB | TB_DUP | TB_MENU));
		CHECK_EQ(report.size(), 20);
		CHECK_EQ(report[1], 20);
		// D-pad up and Back
		CHECK_EQ(report[2], 0x21);
		// A, B, X, Y, Black, White, left trigger, right trigger
		CHECK_BYTES(Bytes(report.begin() + 4, report.begin() + 12),
			    { 0xFF, 0, 0, 0xFF, 0, 0xFF, 0x80, 0xFF });
		CHECK_EQ(s16(report, 12), 1000);
		CHECK_EQ(s16(report, 14), -2000);
		CHECK_EQ(s16(report, 16), 3000);
		CHECK_EQ(s16(report, 18), -4000);
	}
}

TEST(xbox_og_finds_the_trackpads_in_every_input_report_type)
{
	start();
	g_padStick[0] = PS_LEFT;
	g_padStick[1] = PS_RIGHT;
	for (uint8_t rid : { 0x45, 0x42, 0x47 }) {
		Bytes report = deliver(rawReport(rid, TB_LPADT | TB_RPADT));
		CHECK_EQ(report.size(), 20);
		CHECK_EQ(s16(report, 12), 11000);
		CHECK_EQ(s16(report, 14), -12000);
		CHECK_EQ(s16(report, 16), 13000);
		CHECK_EQ(s16(report, 18), -14000);
	}
}

TEST(xbox_og_ignores_other_reports)
{
	start();
	// Battery status
	CHECK_EQ(deliver(rawReport(0x43, TB_A)).size(), 0);
	// Too short to hold both sticks
	Bytes cut = rawReport(0x45, TB_A);
	cut.resize(17);
	CHECK_EQ(deliver(cut).size(), 0);
	// Not the controller this port is showing
	CHECK_EQ(deliver(rawReport(0x45, TB_A), 1).size(), 0);
}
