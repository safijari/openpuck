#include "host.h"
#include "puck_hid.h"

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
