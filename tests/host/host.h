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

// One usbTxHid() call: a report the firmware queued for the host.
struct Report {
	Adafruit_USBD_HID *hid;
	uint8_t rid;
	Bytes data;
};
extern std::vector<Report> reports;
Bytes lastReport(uint8_t rid);
int16_t s16(const Bytes &data, size_t offset);

// One hapticSteamRumble() call.
struct Rumble {
	uint16_t low, high;
	uint8_t slot;
};
extern std::vector<Rumble> rumbles;

// One relayEnqueue() call: a report bound for the controller over RF.
struct Relay {
	uint8_t rid;
	Bytes data;
	uint8_t slot;
};
extern std::vector<Relay> relays;

// Everything printed to Serial, and the space its transmit buffer reports.
extern std::string serialOut;
extern int serialSpace;

struct UsbState {
	uint16_t vid, pid;
	std::string manufacturer, product;
	std::vector<Adafruit_USBD_Interface *> interfaces;
	unsigned enumerations;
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
