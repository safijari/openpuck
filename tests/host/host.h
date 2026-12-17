// host.h -- native test harness: a simulated board around production sources.
//
// The runner starts a fresh process per TEST, so file-scope state inside the
// firmware (sequence counters, latches, stream timers) never leaks between
// tests and needs no reset hooks in production code.
#pragma once
#include <Adafruit_TinyUSB.h>
#include <InternalFileSystem.h>
#include <stdint.h>
#include <string>
#include <vector>
#include "bonds.h"
#include "config.h"
#include "controllers.h"
#include "triton.h"

#define TEST(name)                                                \
	static void test_##name();                                \
	static host::Registration reg_##name(#name, test_##name); \
	static void test_##name()

#define CHECK(cond) host::check(bool(cond), #cond, __FILE__, __LINE__)
#define CHECK_EQ(actual, expected)                                \
	host::checkEq((long long)(actual), (long long)(expected), \
		      #actual " == " #expected, __FILE__, __LINE__)
#define CHECK_BYTES(actual, ...)                                               \
	host::checkBytes((actual), std::vector<uint8_t>(__VA_ARGS__), #actual, \
			 __FILE__, __LINE__)

namespace host
{
typedef std::vector<uint8_t> Bytes;

struct Registration {
	Registration(const char *name, void (*fn)());
};
void check(bool ok, const char *expr, const char *file, int line);
void checkEq(long long actual, long long expected, const char *expr,
	     const char *file, int line);
void checkBytes(const Bytes &actual, const Bytes &expected, const char *expr,
		const char *file, int line);

// One report the firmware handed to the USB stack.
struct Report {
	Adafruit_USBD_HID *hid;
	uint8_t rid;
	Bytes data;
};
extern std::vector<Report> reports;
Bytes lastReport(uint8_t rid);
int16_t s16(const Bytes &data, size_t offset);

// One report relayed to a controller over RF.
struct Relay {
	uint8_t slot;
	uint8_t rid;
	Bytes data;
	bool expectsReply;
};
extern std::vector<Relay> relays;

// The flash pages outside InternalFS holding a second copy of most files.
extern Bytes backups;

// Set to have NVIC_SystemReset() throw Reset instead of failing the test.
struct Reset {};
extern bool expectReset;

// Everything printed to Serial, and the space its transmit buffer reports.
extern std::string serialOut;
extern int serialSpace;

// The WebUSB panel. Nothing leaves the firmware's transmit FIFO until the panel
// reads it, so a test that stops reading is a panel that stopped reading.
extern bool panelConnected;
void panelSend(const Bytes &command);
Bytes panelRead(size_t max = SIZE_MAX);

// A raw (non-HID) endpoint. A transfer the firmware started stays `busy` until
// the test completes it through the class driver's xfer_cb.
struct Endpoint {
	bool opened, busy, claimed;
	uint8_t *buffer;
	uint16_t length;
};
extern Endpoint endpoints[256];

struct UsbState {
	uint16_t vid, pid;
	std::string manufacturer, product;
	std::vector<Adafruit_USBD_Interface *> interfaces;
	unsigned enumerations;
	bool unmounted, suspended;
};
extern UsbState usb;

// Bond a controller to `slot` and keep it answering polls until unlink().
void link(uint8_t slot);
void unlink(uint8_t slot);

// Boot `ctl` as `mode` from whatever InternalFS holds, as setup() does.
void boot(IController &ctl, uint8_t mode);
// Run the main loop for `ms` simulated milliseconds, one pass per ms.
void run(unsigned ms);
// The HID interface currently presented at USB slot `u`.
Adafruit_USBD_HID &hidAt(uint8_t u);
}
