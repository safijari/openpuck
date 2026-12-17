#include "host.h"
#include <littlefs/lfs_util.h>
#include <flash_store.h>
#include <flash/flash_nrf5x.h>
#include <algorithm>
#include <Arduino.h>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include "fault_diag.h"
#include "haptics.h"
#include "identity.h"
#include "rf_link.h"
#include "puck_hid.h"
#include "usb_mount.h"
#include "usb_tx.h"
#include "wake_hid.h"
#include "webusb_config.h"
#include "xinput_auth.h"
extern "C" {
#include <device/usbd_pvt.h>
}

// ---- test registry and assertions ----

struct TestCase {
	const char *name;
	void (*fn)();
};

// Function-local so registration works whatever order the linker runs the
// static initializers in.
static std::vector<TestCase> &tests()
{
	static std::vector<TestCase> all;
	return all;
}

host::Registration::Registration(const char *name, void (*fn)())
{
	tests().push_back({ name, fn });
}

static void fail(const char *expr, const char *file, int line)
{
	fprintf(stderr, "%s:%d: CHECK failed: %s\n", file, line, expr);
}

void host::check(bool ok, const char *expr, const char *file, int line)
{
	if (ok)
		return;
	fail(expr, file, line);
	exit(1);
}

void host::checkEq(long long actual, long long expected, const char *expr,
		   const char *file, int line)
{
	if (actual == expected)
		return;
	fail(expr, file, line);
	fprintf(stderr, "  actual   %lld (0x%llx)\n  expected %lld (0x%llx)\n",
		actual, actual, expected, expected);
	exit(1);
}

static void dump(const char *label, const host::Bytes &data)
{
	fprintf(stderr, "  %s", label);
	for (uint8_t byte : data)
		fprintf(stderr, " %02x", byte);
	fprintf(stderr, "\n");
}

void host::checkBytes(const Bytes &actual, const Bytes &expected,
		      const char *expr, const char *file, int line)
{
	if (actual == expected)
		return;
	fail(expr, file, line);
	dump("actual  ", actual);
	dump("expected", expected);
	exit(1);
}

int main(int argc, char **argv)
{
	if (argc != 2) {
		fprintf(stderr, "usage: %s --list | <test>\n", argv[0]);
		return 2;
	}
	bool list = !strcmp(argv[1], "--list");
	for (const TestCase &test : tests()) {
		if (list) {
			puts(test.name);
		} else if (!strcmp(test.name, argv[1])) {
			test.fn();
			return 0;
		}
	}
	if (list)
		return 0;
	fprintf(stderr, "no such test: %s\n", argv[1]);
	return 2;
}

// ---- clock ----

// Nonzero start: the firmware reads a zero g_connReplyMs as "never replied".
static unsigned long nowMs = 1000;

unsigned long millis()
{
	return nowMs;
}

unsigned long micros()
{
	return nowMs * 1000;
}

void delay(uint32_t ms)
{
	nowMs += ms;
}

// ---- LittleFS CRC ----

void lfs_crc(uint32_t *crc, const void *buffer, size_t size)
{
	const uint8_t *p = (const uint8_t *)buffer;
	while (size--) {
		*crc ^= *p++;
		for (int i = 0; i < 8; i++)
			*crc = (*crc >> 1) ^ (0xEDB88320u & -(*crc & 1));
	}
}

// ---- resets ----

static void unexpectedReset(const char *what)
{
	fprintf(stderr, "firmware called %s\n", what);
	exit(1);
}

bool host::expectReset;

void NVIC_SystemReset()
{
	if (host::expectReset)
		throw host::Reset();
	unexpectedReset("NVIC_SystemReset");
}

void enterSerialDfu()
{
	unexpectedReset("enterSerialDfu");
}

void enterUf2Dfu()
{
	unexpectedReset("enterUf2Dfu");
}

void modeSwitchReboot(uint8_t)
{
	unexpectedReset("modeSwitchReboot");
}

// ---- interrupt mask ----

static uint32_t primask;

uint32_t __get_PRIMASK()
{
	return primask;
}

void __disable_irq()
{
	primask = 1;
}

void __set_PRIMASK(uint32_t mask)
{
	primask = mask;
}

// ---- serial ----

HostSerial Serial;
std::string host::serialOut;
int host::serialSpace = 256;

int HostSerial::availableForWrite()
{
	return host::serialSpace;
}

size_t HostSerial::printf(const char *format, ...)
{
	char text[256];
	va_list args;
	va_start(args, format);
	int length = vsnprintf(text, sizeof text, format, args);
	va_end(args);
	host::check(length >= 0 && length < (int)sizeof text,
		    "Serial.printf fits", __FILE__, __LINE__);
	host::serialOut += text;
	return (size_t)length;
}

size_t HostSerial::println(const char *str)
{
	host::serialOut += str;
	host::serialOut += "\n";
	return strlen(str) + 1;
}

// ---- flash ----

Adafruit_LittleFS InternalFS;

bool Adafruit_LittleFS::begin()
{
	return true;
}

bool Adafruit_LittleFS::format()
{
	files.clear();
	return true;
}

bool Adafruit_LittleFS::step()
{
	if (stepsBeforeFailure == 0) {
		if (failure == FAIL_ONCE)
			stepsBeforeFailure = -1;
		return false;
	}
	if (stepsBeforeFailure > 0)
		stepsBeforeFailure--;
	steps++;
	return true;
}

bool Adafruit_LittleFS::remove(char const *path)
{
	return files.count(path) && step() && files.erase(path) != 0;
}

bool Adafruit_LittleFS::rename(char const *from, char const *to)
{
	// The real one can corrupt the directory; see flash_store.cpp
	host::check(files.count(to), "rename onto an existing file", __FILE__,
		    __LINE__);
	if (!files.count(from) || !step())
		return false;
	std::vector<uint8_t> data = files[from];
	files.erase(from);
	files[to] = data;
	return true;
}

namespace Adafruit_LittleFS_Namespace
{
File::File(Adafruit_LittleFS &fs)
	: _fs(fs)
{
}

bool File::open(char const *path, uint8_t mode)
{
	_open = false;
	_writable = mode == FILE_O_WRITE;
	_dirty = false;
	if (!_writable && !_fs.files.count(path))
		return false;
	if (_writable && !_fs.files.count(path) && !_fs.step())
		return false;
	_path = path;
	// The real FILE_O_WRITE appends, so a save that forgets to remove the
	// old file first must fail here too.
	_pending = _fs.files[path];
	_pos = _writable ? _pending.size() : 0;
	_open = true;
	return true;
}

size_t File::write(uint8_t const *buf, size_t len)
{
	if (!_open || !_writable || !_fs.step())
		return 0;
	_pending.insert(_pending.end(), buf, buf + len);
	_dirty = true;
	_pos += len;
	return len;
}

int File::read(void *buf, uint16_t len)
{
	if (!_open)
		return -1;
	const std::vector<uint8_t> &data = _fs.files[_path];
	size_t n = data.size() - _pos;
	if (n > len)
		n = len;
	if (n)
		memcpy(buf, data.data() + _pos, n);
	_pos += n;
	return (int)n;
}

void File::close()
{
	// As on the board, data reaches the file only here, and a failure to
	// put it there goes unreported.
	if (_open && _dirty && _fs.step())
		_fs.files[_path] = _pending;
	_open = false;
}
}

// ---- raw flash ----

host::Bytes host::backups(STORE_BACKUP_END - STORE_BACKUP_BASE, 0xFF);

// The SDK caches one page and writes it whole, when another page is needed or
// on a flush, and only if it changed.
static host::Bytes g_pageCache;
static size_t g_cachedPage;

static size_t backupOffset(uint32_t addr, uint32_t len)
{
	host::check(addr >= STORE_BACKUP_BASE && addr + len <= STORE_BACKUP_END,
		    "raw flash access inside the backup pages", __FILE__,
		    __LINE__);
	return addr - STORE_BACKUP_BASE;
}

void flash_nrf5x_flush(void)
{
	if (g_pageCache.empty())
		return;
	auto page = host::backups.begin() + g_cachedPage;
	if (!std::equal(g_pageCache.begin(), g_pageCache.end(), page)) {
		if (InternalFS.step())
			std::copy(g_pageCache.begin(), g_pageCache.end(), page);
		else
			std::fill(page, page + 4096, 0xFF);
	}
	g_pageCache.clear();
}

int flash_nrf5x_write(uint32_t dst, void const *src, uint32_t len)
{
	size_t offset = backupOffset(dst, len);
	size_t page = offset & ~(size_t)4095;
	host::check(offset + len <= page + 4096, "write within one page",
		    __FILE__, __LINE__);
	if (g_pageCache.empty() || g_cachedPage != page) {
		flash_nrf5x_flush();
		g_cachedPage = page;
		g_pageCache.assign(host::backups.begin() + page,
				   host::backups.begin() + page + 4096);
	}
	memcpy(&g_pageCache[offset - page], src, len);
	return (int)len;
}

int flash_nrf5x_read(void *dst, uint32_t src, uint32_t len)
{
	memcpy(dst, host::backups.data() + backupOffset(src, len), len);
	return (int)len;
}

bool flash_nrf5x_erase(uint32_t addr)
{
	// Any page of InternalFS takes the whole filesystem with it
	if (addr >= 0xED000 && addr < 0xF4000) {
		InternalFS.files.clear();
		return true;
	}
	auto page = host::backups.begin() + backupOffset(addr, 4096);
	std::fill(page, page + 4096, 0xFF);
	return true;
}

// ---- USB device ----

host::UsbState host::usb;
std::vector<host::Report> host::reports;
Adafruit_USBD_Device TinyUSBDevice;

void Adafruit_USBD_Interface::setStringDescriptor(const char *)
{
}

bool Adafruit_USBD_Device::addInterface(Adafruit_USBD_Interface &interface)
{
	host::usb.interfaces.push_back(&interface);
	return true;
}

void Adafruit_USBD_Device::setID(uint16_t vendor, uint16_t product)
{
	host::usb.vid = vendor;
	host::usb.pid = product;
}

void Adafruit_USBD_Device::setVersion(uint16_t)
{
}

void Adafruit_USBD_Device::setDeviceVersion(uint16_t)
{
}

void Adafruit_USBD_Device::setManufacturerDescriptor(const char *str)
{
	host::usb.manufacturer = str;
}

void Adafruit_USBD_Device::setProductDescriptor(const char *str)
{
	host::usb.product = str;
}

void Adafruit_USBD_Device::setSerialDescriptor(const char *)
{
}

bool Adafruit_USBD_Device::mounted()
{
	return !host::usb.unmounted;
}

bool Adafruit_USBD_Device::suspended()
{
	return host::usb.suspended;
}

void Adafruit_USBD_Device::setConfigurationMaxPower(uint16_t)
{
}

uint8_t Adafruit_USBD_Device::allocInterface(uint8_t count)
{
	static uint8_t next;
	uint8_t first = next;
	next += count;
	return first;
}

uint8_t Adafruit_USBD_Device::allocEndpoint(uint8_t direction)
{
	static uint8_t last[2];
	return ++last[direction] | (direction == TUSB_DIR_IN ? 0x80 : 0);
}

bool tud_mounted()
{
	return USBDevice.mounted();
}

bool tud_control_xfer(uint8_t, const tusb_control_request_t *, void *, uint16_t)
{
	return true;
}

void tud_sof_cb_enable(bool)
{
}

// ---- WebUSB ----

bool host::panelConnected;
static std::deque<uint8_t> panelOut, panelIn;

void host::panelSend(const Bytes &command)
{
	panelOut.insert(panelOut.end(), command.begin(), command.end());
}

host::Bytes host::panelRead(size_t max)
{
	size_t count = max < panelIn.size() ? max : panelIn.size();
	Bytes data(panelIn.begin(), panelIn.begin() + count);
	panelIn.erase(panelIn.begin(), panelIn.begin() + count);
	return data;
}

uint32_t tud_vendor_write_available()
{
	return CFG_TUD_VENDOR_TX_BUFSIZE - panelIn.size();
}

bool Adafruit_USBD_WebUSB::connected()
{
	return host::panelConnected;
}

int Adafruit_USBD_WebUSB::available()
{
	return (int)panelOut.size();
}

int Adafruit_USBD_WebUSB::read()
{
	if (panelOut.empty())
		return -1;
	uint8_t byte = panelOut.front();
	panelOut.pop_front();
	return byte;
}

size_t Adafruit_USBD_WebUSB::write(const uint8_t *data, size_t len)
{
	// The real write() spins until everything fits. If the panel has stopped
	// reading, that hangs the loop until the watchdog resets the board.
	host::check(len <= tud_vendor_write_available(),
		    "WebUSB write fits the FIFO", __FILE__, __LINE__);
	panelIn.insert(panelIn.end(), data, data + len);
	return len;
}

void Adafruit_USBD_WebUSB::flush()
{
}

extern "C" bool
__real_tud_vendor_control_xfer_cb(uint8_t, uint8_t,
				  const tusb_control_request_t *)
{
	return false;
}

bool xinputAuthControl(uint8_t, uint8_t, const tusb_control_request_t *)
{
	return false;
}

// ---- raw endpoints ----

host::Endpoint host::endpoints[256];

bool usbd_edpt_open(uint8_t, const tusb_desc_endpoint_t *descriptor)
{
	host::endpoints[descriptor->bEndpointAddress].opened = true;
	return true;
}

void usbd_edpt_close(uint8_t, uint8_t ep)
{
	host::endpoints[ep] = {};
}

bool usbd_edpt_busy(uint8_t, uint8_t ep)
{
	return host::endpoints[ep].busy;
}

bool usbd_edpt_claim(uint8_t, uint8_t ep)
{
	host::Endpoint &endpoint = host::endpoints[ep];
	if (!endpoint.opened || endpoint.busy || endpoint.claimed)
		return false;
	endpoint.claimed = true;
	return true;
}

bool usbd_edpt_release(uint8_t, uint8_t ep)
{
	bool claimed = host::endpoints[ep].claimed;
	host::endpoints[ep].claimed = false;
	return claimed;
}

bool usbd_edpt_xfer(uint8_t, uint8_t ep, uint8_t *buffer, uint16_t length)
{
	host::Endpoint &endpoint = host::endpoints[ep];
	if (!endpoint.opened || endpoint.busy)
		return false;
	endpoint = { true, true, false, buffer, length };
	return true;
}

void Adafruit_USBD_HID::setPollInterval(uint8_t)
{
}

void Adafruit_USBD_HID::setReportDescriptor(uint8_t const *desc, uint16_t len)
{
	descriptor = desc;
	descriptorLen = len;
}

void Adafruit_USBD_HID::setReportCallback(get_report_callback_t get,
					  set_report_callback_t set)
{
	hostGet = get;
	hostSet = set;
}

void Adafruit_USBD_HID::enableOutEndpoint(bool enable)
{
	outEndpoint = enable;
}

bool Adafruit_USBD_HID::begin()
{
	begun = true;
	return USBDevice.addInterface(*this);
}

bool Adafruit_USBD_HID::ready()
{
	return isReady;
}

uint16_t Adafruit_USBD_HID::getInterfaceDescriptor(uint8_t, uint8_t *, uint16_t)
{
	return 0;
}

bool Adafruit_USBD_HID::sendReport(uint8_t rid, void const *data, uint8_t len)
{
	// TinyUSB can block here, which must never happen with interrupts off
	CHECK_EQ(__get_PRIMASK(), 0);
	if (duringSend)
		duringSend();
	if (sendFails)
		return false;
	const uint8_t *bytes = (const uint8_t *)data;
	host::reports.push_back({ this, rid, { bytes, bytes + len } });
	return true;
}

static UBaseType_t loopPriority = TASK_PRIO_LOW;

UBaseType_t uxTaskPriorityGet(TaskHandle_t)
{
	return loopPriority;
}

void vTaskPrioritySet(TaskHandle_t, UBaseType_t priority)
{
	loopPriority = priority;
}

host::Bytes host::lastReport(uint8_t rid)
{
	for (size_t i = reports.size(); i-- > 0;)
		if (reports[i].rid == rid)
			return reports[i].data;
	fprintf(stderr, "no report with id 0x%02x was sent\n", rid);
	exit(1);
}

int16_t host::s16(const Bytes &data, size_t offset)
{
	return (int16_t)(data.at(offset) | (data.at(offset + 1) << 8));
}

Adafruit_USBD_HID &host::hidAt(uint8_t u)
{
	return *static_cast<Adafruit_USBD_HID *>(usb.interfaces.at(u));
}

// ---- modules the harness replaces (RF, identity, diagnostics) ----

std::vector<host::Relay> host::relays;
IController *g_active;
char g_unit[16] = "FXB9960212345";
char g_board[16] = "MXB9960212345";
char g_usbSerial[18];
extern const uint8_t ATTR83_MACHINE[25] = {};
extern const uint8_t ATTR83_PUCK[25] = {};
volatile uint8_t g_battery[NSLOT];
volatile uint8_t g_batteryState[NSLOT];
volatile uint8_t g_linkRssi[NSLOT];
const uint32_t g_rxWin = 1200;
int g_curSlot;
NRF_POWER_Type hostPower = { POWER_USBREGSTATUS_VBUSDETECT_Msk };

// Every frame sent here is a relay: the harness polls without transmitting.
// Layouts: E3 [len] 05 [rid] [data], or E3 [len] 01 [rid] [n] [data] [trailer]
uint8_t rfConnTx(uint8_t, uint8_t, const uint8_t *payload, uint8_t len,
		 uint16_t)
{
	// The radio exchange takes hundreds of microseconds
	CHECK_EQ(__get_PRIMASK(), 0);
	host::Relay relay = { (uint8_t)g_curSlot, payload[3], {}, false };
	if (payload[2] == 0x05) {
		relay.data.assign(payload + 4, payload + len);
	} else {
		const uint8_t *data = payload + 5, *end = data + payload[4];
		relay.data.assign(data, end);
		relay.expectsReply = end != payload + len;
	}
	host::relays.push_back(relay);
	return 0;
}

bool rfChannelHandoffHostGrace(int)
{
	return false;
}

bool wakeHidPresent()
{
	return false;
}

bool wakeHidReady()
{
	return false;
}

bool wakeHidMove(int8_t, int8_t)
{
	return false;
}

void faultDiagTrace(uint8_t, uint16_t)
{
}

// Follows OpenPuck.ino, minus the fixed wake-mouse and WebUSB interfaces, so
// usb.interfaces[u] is USB slot u.
void usbReenumerate(uint8_t k)
{
	host::usb.interfaces.clear();
	host::usb.enumerations++;
	g_active->usbIdentity();
	g_active->mountSlots(k);
}

// ---- simulated board ----

static bool linked[NSLOT];

static void pollControllers()
{
	for (int s = 0; s < NSLOT; s++)
		if (linked[s])
			g_connReplyMs[s] = nowMs;
}

// One poll turn per bonded slot, as rf_link does each cycle.
static void flushRelays()
{
	for (g_curSlot = 0; g_curSlot < NSLOT; g_curSlot++) {
		if (!g_slot[g_curSlot].used)
			continue;
		rfConnQueueHapticRelay();
		rfConnFlushRelay(0, 0);
	}
	g_curSlot = 0;
}

void host::link(uint8_t slot)
{
	g_slot[slot].used = true;
	linked[slot] = true;
	pollControllers();
}

void host::unlink(uint8_t slot)
{
	linked[slot] = false;
}

void host::boot(IController &ctl, uint8_t mode)
{
	loadCfg();
	swProLoadCfg();
	g_usbMode = mode;
	applyActiveType();
	g_active = &ctl;
	webusbInit();
	if (!ctl.dynamicMount()) {
		ctl.begin();
		return;
	}
	ctl.beginPool();
	usbMountEnable(true, ctl.maxSlots());
	usbMountRebuildMap();
	usbReenumerate(g_usbMountCount);
}

void host::run(unsigned ms)
{
	while (ms--) {
		nowMs++;
		pollControllers();
		webusbPoll();
		usbMountTask();
		g_active->task();
		flushRelays();
		hapticTask();
		usbTxPump();
		puckCmdLogDrain();
	}
}
