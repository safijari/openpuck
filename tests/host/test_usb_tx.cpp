#include "host.h"
#include "usb_tx.h"

static Adafruit_USBD_HID a, b;

static void send(Adafruit_USBD_HID &hid, uint8_t value)
{
	usbTxHid(&hid, 0x01, &value, 1);
}

// The first byte of every report sent to `hid`, in order.
static host::Bytes sent(Adafruit_USBD_HID &hid)
{
	host::Bytes values;
	for (const host::Report &report : host::reports)
		if (report.hid == &hid)
			values.push_back(report.data.at(0));
	return values;
}

static void pump(int passes)
{
	while (passes--)
		usbTxPump();
}

TEST(usb_tx_sends_one_report_per_destination_per_pass)
{
	for (uint8_t i = 1; i <= 3; i++)
		send(a, i);
	send(b, 9);
	CHECK_EQ(host::reports.size(), 0);
	pump(1);
	CHECK_BYTES(sent(a), { 1 });
	CHECK_BYTES(sent(b), { 9 });
	pump(5);
	CHECK_BYTES(sent(a), { 1, 2, 3 });
	CHECK_BYTES(sent(b), { 9 });
}

TEST(usb_tx_full_queue_keeps_the_latest_three)
{
	for (uint8_t i = 1; i <= 5; i++)
		send(a, i);
	pump(5);
	CHECK_BYTES(sent(a), { 3, 4, 5 });
}

TEST(usb_tx_retries_a_failed_send)
{
	send(a, 1);
	send(a, 2);
	a.sendFails = true;
	pump(3);
	CHECK_EQ(host::reports.size(), 0);
	a.sendFails = false;
	pump(3);
	CHECK_BYTES(sent(a), { 1, 2 });
}

TEST(usb_tx_busy_destination_does_not_hold_up_others)
{
	a.isReady = false;
	send(a, 1);
	send(b, 2);
	pump(2);
	CHECK_BYTES(sent(a), {});
	CHECK_BYTES(sent(b), { 2 });
	a.isReady = true;
	pump(1);
	CHECK_BYTES(sent(a), { 1 });
}

TEST(usb_tx_copies_and_clamps_the_payload)
{
	uint8_t data[80];
	for (uint8_t i = 0; i < sizeof data; i++)
		data[i] = i;
	host::Bytes expected(data, data + 64);
	usbTxHid(&a, 0x45, data, sizeof data);
	data[0] = 0xFF;
	usbTxHid(&a, 0x46, nullptr, 0);
	usbTxHid(nullptr, 0x47, data, 1);
	pump(3);
	CHECK_EQ(host::reports.size(), 2);
	CHECK(host::lastReport(0x45) == expected);
	CHECK_EQ(host::lastReport(0x46).size(), 0);
}

// usbTxHid() is documented as safe from the USB task, which can preempt the
// loop between reading a report and removing it.
TEST(usb_tx_survives_a_writer_during_a_send)
{
	for (uint8_t i = 1; i <= 3; i++)
		send(a, i);
	a.duringSend = [] {
		a.duringSend = nullptr;
		send(a, 4);
		send(a, 5);
	};
	pump(5);
	CHECK_BYTES(sent(a), { 1, 3, 4, 5 });
}
