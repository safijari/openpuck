#include "mode_ble.h"

#include <Adafruit_TinyUSB.h>
#include <bluefruit.h>
#include <InternalFileSystem.h>

using Adafruit_LittleFS_Namespace::File;
using Adafruit_LittleFS_Namespace::FILE_O_READ;

#include "ble_hogp.h"
#include "gamepad_util.h"
#include "radio.h"
#include "triton.h"
#include "usb_tx.h"

namespace
{
constexpr uint32_t pairWindowMs = 30000;

// Bluefruit 0.21 passes this value directly to S140, which uses 10 ms units.
constexpr uint16_t scanTimeout = pairWindowMs / 10;
constexpr uint16_t hidService = 0x1812;
constexpr uint16_t reportMapUuid = 0x2A4B;
constexpr uint16_t reportUuid = 0x2A4D;
constexpr uint16_t reportRefUuid = 0x2908;
constexpr uint16_t cccdUuid = 0x2902;

// Share is the twelfth button on USB, independent of the Xbox button.
constexpr uint8_t usbReportMap[] = {
	0x05, 0x01, 0x09, 0x05, 0xA1, 0x01, 0x09, 0x30, 0x09, 0x31, 0x09, 0x33,
	0x09, 0x34, 0x15, 0x00, 0x27, 0xFF, 0xFF, 0x00, 0x00, 0x75, 0x10, 0x95,
	0x04, 0x81, 0x02, 0x09, 0x32, 0x09, 0x35, 0x26, 0xFF, 0x03, 0x95, 0x02,
	0x81, 0x02, 0x05, 0x09, 0x19, 0x01, 0x29, 0x0C, 0x25, 0x01, 0x75, 0x01,
	0x95, 0x0C, 0x81, 0x02, 0x95, 0x04, 0x81, 0x03, 0x05, 0x01, 0x09, 0x39,
	0x15, 0x01, 0x25, 0x08, 0x75, 0x08, 0x95, 0x01, 0x81, 0x42, 0xC0,
};

enum class Step : uint8_t {
	None,
	Security,
	Service,
	Characteristics,
	Map,
	Descriptors,
	Reference,
	Subscribe,
	Input,
};

struct ReportCharacteristic {
	uint16_t value;
	uint16_t start;
	uint16_t end;
	uint16_t reference;
	uint16_t cccd;
};

constexpr uint8_t padCount = 2;
constexpr uint8_t noPad = padCount;
constexpr char slotFile[] = "/ble-slots";
constexpr char slotTemp[] = "/ble-slots.tmp";

struct Pad {
	Adafruit_USBD_HID usb;
	BlePairStatus status = BlePairStatus::Idle;
	uint16_t link = BLE_CONN_HANDLE_INVALID;
	uint32_t setupDeadline;
	ble_gap_id_key_t peer = {};
	bool selected = false;
	Step step = Step::None;
	uint16_t serviceEnd, mapHandle, mapLength, inputHandle;
	uint8_t mapBytes[512];
	ReportCharacteristic reports[8];
	uint8_t reportCount, reportIndex;
	BlePadLayout layout;
	BlePadReport latest;
	bool inputPending = false;
	bool neutralPending = true;
};

Pad pads[padCount];
Adafruit_USBD_HID usbSteam;
BlePadReport steamReport = BLE_PAD_NEUTRAL;
bool steamPending;
bool steamNeutralPending = true;
bool initialized;
StaticSemaphore_t mutexStorage;
SemaphoreHandle_t mutex;
uint8_t dialing = noPad;
uint8_t pairing = noPad;
uint32_t deadline;
ble_gap_addr_t candidate;

class BleLock {
    public:
	explicit BleLock(TickType_t wait = portMAX_DELAY)
		: held(xSemaphoreTake(mutex, wait) == pdTRUE)
	{
	}
	~BleLock()
	{
		if (held)
			xSemaphoreGive(mutex);
	}
	explicit operator bool() const
	{
		return held;
	}

    private:
	bool held;
};

struct SavedSlot {
	uint8_t used;
	ble_gap_addr_t address;
};

bool saveSlots()
{
	SavedSlot slots[padCount] = {};
	for (uint8_t i = 0; i < padCount; i++) {
		slots[i].used = pads[i].selected;
		slots[i].address = pads[i].peer.id_addr_info;
	}
	InternalFS._lockFS();
	auto *fs = InternalFS._getFS();
	lfs_file_t file;
	int err = lfs_file_open(fs, &file, slotTemp,
				LFS_O_WRONLY | LFS_O_CREAT | LFS_O_TRUNC);
	if (!err) {
		const auto written =
			lfs_file_write(fs, &file, slots, sizeof slots);
		const int closed = lfs_file_close(fs, &file);
		err = written == sizeof slots ? closed : LFS_ERR_IO;
		if (!err)
			err = lfs_rename(fs, slotTemp, slotFile);
	}
	InternalFS._unlockFS();
	return err == 0;
}

void keyPath(char *path, size_t size, const ble_gap_addr_t &address)
{
	const auto *a = address.addr;
	snprintf(path, size, BOND_DIR_CNTR "/%02X%02X%02X%02X%02X%02X", a[0],
		 a[1], a[2], a[3], a[4], a[5]);
}

bool samePeer(const ble_gap_addr_t &a, const ble_gap_addr_t &b)
{
	return a.addr_type == b.addr_type &&
	       memcmp(a.addr, b.addr, sizeof(a.addr)) == 0;
}

bool readKey(File &file, bond_keys_t &keys)
{
	return file && file.read() == sizeof keys &&
	       file.read(&keys, sizeof keys) == sizeof keys;
}

void loadSlots()
{
	SavedSlot slots[padCount];
	File saved(slotFile, FILE_O_READ, InternalFS);
	if (saved) {
		if (saved.read(slots, sizeof slots) != sizeof slots)
			return;
		for (uint8_t i = 0; i < padCount; i++) {
			if (slots[i].used != 1)
				continue;
			char path[sizeof BOND_DIR_CNTR + 13];
			keyPath(path, sizeof path, slots[i].address);
			File file(path, FILE_O_READ, InternalFS);
			bond_keys_t keys;
			if (readKey(file, keys) &&
			    samePeer(keys.peer_id.id_addr_info,
				     slots[i].address)) {
				pads[i].peer = keys.peer_id;
				pads[i].selected = true;
			}
		}
	} else {
		// The single-pad firmware stored only the Bluefruit central key.
		File dir(BOND_DIR_CNTR, FILE_O_READ, InternalFS);
		for (auto &pad : pads) {
			while (File file = dir.openNextFile(FILE_O_READ)) {
				bond_keys_t keys;
				if (readKey(file, keys)) {
					pad.peer = keys.peer_id;
					pad.selected = true;
					break;
				}
			}
		}
		saveSlots();
	}
	for (auto &pad : pads)
		if (pad.selected)
			pad.status = BlePairStatus::Reconnecting;
}

void fail(Pad &pad)
{
	pad.step = Step::None;
	pad.status = BlePairStatus::Error;
	if (pad.link != BLE_CONN_HANDLE_INVALID)
		sd_ble_gap_disconnect(
			pad.link, BLE_HCI_REMOTE_USER_TERMINATED_CONNECTION);
}

bool matches(Pad &pad, ble_gap_addr_t address)
{
	return pad.selected &&
	       (samePeer(pad.peer.id_addr_info, address) ||
		(address.addr_type ==
			 BLE_GAP_ADDR_TYPE_RANDOM_PRIVATE_RESOLVABLE &&
		 Bluefruit.Security.resolveAddress(&address,
						   &pad.peer.id_info)));
}

bool linkSetupInProgress()
{
	for (const auto &pad : pads)
		if (pad.link != BLE_CONN_HANDLE_INVALID &&
		    pad.step != Step::Input)
			return true;
	return false;
}

void scanReport(const ble_gap_evt_adv_report_t *adv)
{
	if (dialing != noPad)
		return;
	if (linkSetupInProgress()) {
		Bluefruit.Scanner.resume();
		return;
	}
	bool xbox = false;
	for (uint16_t pos = 0; pos < adv->data.len;) {
		const uint8_t n = adv->data.p_data[pos++];
		if (!n || n > adv->data.len - pos)
			break;
		const uint8_t type = adv->data.p_data[pos];
		const uint8_t *data = adv->data.p_data + pos + 1;
		constexpr char name[] = "Xbox Wireless Controller";
		if (type == BLE_GAP_AD_TYPE_COMPLETE_LOCAL_NAME &&
		    n == sizeof(name))
			xbox = memcmp(data, name, sizeof(name) - 1) == 0;
		pos += n;
	}
	uint8_t target = xbox && pairing != noPad &&
					 int32_t(millis() - deadline) < 0 ?
				 pairing :
				 noPad;
	for (uint8_t i = 0; i < padCount; i++) {
		if (!matches(pads[i], adv->peer_addr))
			continue;
		target = pads[i].link == BLE_CONN_HANDLE_INVALID &&
					 pads[i].status ==
						 BlePairStatus::Reconnecting ?
				 i :
				 noPad;
		break;
	}
	if (target == noPad) {
		Bluefruit.Scanner.resume();
		return;
	}
	// The wrapper otherwise keeps its running flag set on a failed dial.
	Bluefruit.Scanner.stop();
	if (Bluefruit.Central.connect(adv)) {
		candidate = adv->peer_addr;
		dialing = target;
	}
}

uint32_t discoverReports(Pad &pad)
{
	while (pad.reportIndex < pad.reportCount) {
		const auto &report = pad.reports[pad.reportIndex];
		if (report.start <= report.end) {
			pad.step = Step::Descriptors;
			const ble_gattc_handle_range_t range = { report.start,
								 report.end };
			return sd_ble_gattc_descriptors_discover(pad.link,
								 &range);
		}
		pad.reportIndex++;
	}
	return NRF_ERROR_NOT_FOUND;
}

uint32_t gattEvent(Pad &pad, const ble_gattc_evt_t &evt, uint16_t id)
{
	if (id == BLE_GATTC_EVT_EXCHANGE_MTU_RSP || id == BLE_GATTC_EVT_HVX)
		if (pad.step != Step::Input)
			return NRF_SUCCESS;
	const bool ok = evt.gatt_status == BLE_GATT_STATUS_SUCCESS;
	switch (pad.step) {
	case Step::Service: {
		if (id != BLE_GATTC_EVT_PRIM_SRVC_DISC_RSP || !ok ||
		    !evt.params.prim_srvc_disc_rsp.count)
			break;
		const auto &service = evt.params.prim_srvc_disc_rsp.services[0];
		pad.serviceEnd = service.handle_range.end_handle;
		pad.step = Step::Characteristics;
		return sd_ble_gattc_characteristics_discover(
			pad.link, &service.handle_range);
	}
	case Step::Characteristics: {
		if (id != BLE_GATTC_EVT_CHAR_DISC_RSP)
			break;
		if (ok) {
			const auto &response = evt.params.char_disc_rsp;
			if (!response.count)
				break;
			for (uint16_t i = 0; i < response.count; i++) {
				const auto &chr = response.chars[i];
				if (pad.reportCount &&
				    pad.reports[pad.reportCount - 1].end ==
					    pad.serviceEnd)
					pad.reports[pad.reportCount - 1].end =
						chr.handle_decl - 1;
				if (chr.uuid.uuid == reportMapUuid)
					pad.mapHandle = chr.handle_value;
				if (chr.uuid.uuid == reportUuid &&
				    chr.char_props.notify) {
					if (pad.reportCount ==
					    sizeof(pad.reports) /
						    sizeof(pad.reports[0]))
						return NRF_ERROR_DATA_SIZE;
					pad.reports[pad.reportCount++] = {
						chr.handle_value,
						uint16_t(chr.handle_value + 1),
						pad.serviceEnd, 0, 0
					};
				}
			}
			const uint16_t last =
				response.chars[response.count - 1].handle_value;
			if (last < pad.serviceEnd) {
				const ble_gattc_handle_range_t range = {
					uint16_t(last + 1), pad.serviceEnd
				};
				return sd_ble_gattc_characteristics_discover(
					pad.link, &range);
			}
		} else if (evt.gatt_status !=
			   BLE_GATT_STATUS_ATTERR_ATTRIBUTE_NOT_FOUND) {
			break;
		}
		if (!pad.mapHandle || !pad.reportCount)
			break;
		pad.step = Step::Map;
		return sd_ble_gattc_read(pad.link, pad.mapHandle, 0);
	}
	case Step::Map: {
		if (id != BLE_GATTC_EVT_READ_RSP)
			break;
		if (ok) {
			const auto &rsp = evt.params.read_rsp;
			if (rsp.handle != pad.mapHandle ||
			    rsp.offset != pad.mapLength ||
			    rsp.len > sizeof(pad.mapBytes) - pad.mapLength)
				break;
			memcpy(pad.mapBytes + pad.mapLength, rsp.data, rsp.len);
			pad.mapLength += rsp.len;
			if (rsp.len ==
			    Bluefruit.Connection(pad.link)->getMtu() - 1)
				return sd_ble_gattc_read(
					pad.link, pad.mapHandle, pad.mapLength);
		} else if (evt.gatt_status !=
			   BLE_GATT_STATUS_ATTERR_INVALID_OFFSET) {
			break;
		}
		if (blePadParseMap(pad.mapBytes, pad.mapLength, pad.layout))
			return discoverReports(pad);
		break;
	}
	case Step::Descriptors: {
		if (id != BLE_GATTC_EVT_DESC_DISC_RSP)
			break;
		auto &report = pad.reports[pad.reportIndex];
		if (ok) {
			const auto &rsp = evt.params.desc_disc_rsp;
			if (!rsp.count)
				break;
			for (uint16_t i = 0; i < rsp.count; i++) {
				const auto &desc = rsp.descs[i];
				if (desc.uuid.uuid == reportRefUuid)
					report.reference = desc.handle;
				if (desc.uuid.uuid == cccdUuid)
					report.cccd = desc.handle;
			}
			const uint16_t last = rsp.descs[rsp.count - 1].handle;
			if (last < report.end &&
			    (!report.reference || !report.cccd)) {
				const ble_gattc_handle_range_t range = {
					uint16_t(last + 1), report.end
				};
				return sd_ble_gattc_descriptors_discover(
					pad.link, &range);
			}
		} else if (evt.gatt_status !=
			   BLE_GATT_STATUS_ATTERR_ATTRIBUTE_NOT_FOUND) {
			break;
		}
		if (report.reference && report.cccd) {
			pad.step = Step::Reference;
			return sd_ble_gattc_read(pad.link, report.reference, 0);
		}
		pad.reportIndex++;
		return discoverReports(pad);
	}
	case Step::Reference: {
		if (id != BLE_GATTC_EVT_READ_RSP || !ok)
			break;
		const auto &rsp = evt.params.read_rsp;
		const auto &report = pad.reports[pad.reportIndex];
		if (rsp.handle != report.reference || rsp.len != 2)
			break;
		if (rsp.data[0] != pad.layout.id || rsp.data[1] != 1) {
			pad.reportIndex++;
			return discoverReports(pad);
		}
		const uint8_t notify[] = { 1, 0 };
		ble_gattc_write_params_t write = {};
		write.write_op = BLE_GATT_OP_WRITE_REQ;
		write.handle = report.cccd;
		write.len = sizeof(notify);
		write.p_value = notify;
		pad.inputHandle = report.value;
		pad.step = Step::Subscribe;
		return sd_ble_gattc_write(pad.link, &write);
	}
	case Step::Subscribe:
		if (id != BLE_GATTC_EVT_WRITE_RSP || !ok ||
		    evt.params.write_rsp.handle !=
			    pad.reports[pad.reportIndex].cccd)
			break;
		{
			bond_keys_t keys;
			if (!Bluefruit.Connection(pad.link)->loadBondKey(&keys))
				return NRF_ERROR_NOT_FOUND;
			if (pad.selected) {
				if (!samePeer(pad.peer.id_addr_info,
					      keys.peer_id.id_addr_info))
					return NRF_ERROR_INVALID_DATA;
			} else {
				for (const auto &other : pads)
					if (other.selected &&
					    samePeer(other.peer.id_addr_info,
						     keys.peer_id.id_addr_info))
						return NRF_ERROR_INVALID_DATA;
				pad.peer = keys.peer_id;
				pad.selected = true;
				if (!saveSlots()) {
					pad.selected = false;
					return NRF_ERROR_INTERNAL;
				}
			}
			if (pairing != noPad && &pad == &pads[pairing])
				pairing = noPad;
		}
		pad.step = Step::Input;
		pad.status = BlePairStatus::Ready;
		return NRF_SUCCESS;
	case Step::Input:
		if (id == BLE_GATTC_EVT_HVX && ok) {
			const auto &notification = evt.params.hvx;
			if (notification.handle == pad.inputHandle &&
			    notification.type == BLE_GATT_HVX_NOTIFICATION) {
				BlePadReport decoded;
				if (blePadDecode(pad.layout, notification.data,
						 notification.len, decoded)) {
					pad.latest = decoded;
					pad.inputPending = true;
				}
			}
		}
		return NRF_SUCCESS;
	default:
		return NRF_SUCCESS;
	}
	return NRF_ERROR_INVALID_DATA;
}

void onEvent(ble_evt_t *event)
{
	BleLock lock;
	const uint16_t id = event->header.evt_id;
	const auto &gap = event->evt.gap_evt;
	if (id == BLE_GAP_EVT_ADV_REPORT) {
		scanReport(&gap.params.adv_report);
		return;
	}
	if (id == BLE_GAP_EVT_CONNECTED) {
		const uint8_t target = dialing;
		dialing = noPad;
		if (target == noPad ||
		    (!pads[target].selected && target != pairing) ||
		    !samePeer(candidate, gap.params.connected.peer_addr)) {
			sd_ble_gap_disconnect(
				gap.conn_handle,
				BLE_HCI_REMOTE_USER_TERMINATED_CONNECTION);
			return;
		}
		auto &pad = pads[target];
		pad.link = gap.conn_handle;
		pad.mapHandle = pad.mapLength = pad.reportCount =
			pad.reportIndex = 0;
		pad.step = Step::Security;
		pad.setupDeadline = millis() + 10000;
		// Bluefruit starts encryption before dispatching CONNECTED.
		auto *connection = Bluefruit.Connection(pad.link);
		if (!connection->bonded() &&
		    (target != pairing || !connection->requestPairing()))
			fail(pad);
		return;
	}
	if (id == BLE_GAP_EVT_TIMEOUT &&
	    gap.params.timeout.src == BLE_GAP_TIMEOUT_SRC_CONN) {
		dialing = noPad;
		return;
	}
	for (auto &pad : pads) {
		if (pad.link == BLE_CONN_HANDLE_INVALID ||
		    pad.link != event->evt.common_evt.conn_handle)
			continue;
		switch (id) {
		case BLE_GAP_EVT_DISCONNECTED:
			pad.link = BLE_CONN_HANDLE_INVALID;
			pad.step = Step::None;
			pad.inputPending = false;
			pad.neutralPending = true;
			if (pad.status == BlePairStatus::Ready)
				pad.status = BlePairStatus::Reconnecting;
			break;
		case BLE_GAP_EVT_AUTH_STATUS:
			if (pad.step == Step::Security &&
			    gap.params.auth_status.auth_status !=
				    BLE_GAP_SEC_STATUS_SUCCESS)
				fail(pad);
			break;
		case BLE_GAP_EVT_CONN_SEC_UPDATE: {
			if (pad.step != Step::Security)
				break;
			const auto &security =
				gap.params.conn_sec_update.conn_sec.sec_mode;
			if (security.sm != 1 || security.lv < 2) {
				if ((pairing == noPad ||
				     &pad != &pads[pairing]) ||
				    !Bluefruit.Connection(pad.link)
					     ->requestPairing())
					fail(pad);
				break;
			}
			const ble_uuid_t uuid = { hidService,
						  BLE_UUID_TYPE_BLE };
			pad.step = Step::Service;
			if (sd_ble_gattc_primary_services_discover(
				    pad.link, 1, &uuid) != NRF_SUCCESS)
				fail(pad);
			break;
		}
		default:
			if (id >= BLE_GATTC_EVT_BASE &&
			    id <= BLE_GATTC_EVT_LAST &&
			    Bluefruit.Connection(pad.link)->secured() &&
			    gattEvent(pad, event->evt.gattc_evt, id) !=
				    NRF_SUCCESS)
				fail(pad);
			break;
		}
		return;
	}
}

void drainUsb()
{
	if ((steamNeutralPending || steamPending) && usbSteam.ready()) {
		const auto &report = steamNeutralPending ? BLE_PAD_NEUTRAL :
							   steamReport;
		if (usbSteam.sendReport(0, &report, sizeof(report))) {
			if (steamNeutralPending)
				steamNeutralPending = false;
			else
				steamPending = false;
		}
	}

	BleLock lock(0);
	if (!lock)
		return;
	for (auto &pad : pads) {
		if ((!pad.neutralPending && !pad.inputPending) ||
		    !pad.usb.ready())
			continue;
		const auto &report = pad.neutralPending ? BLE_PAD_NEUTRAL :
							  pad.latest;
		if (pad.usb.sendReport(0, &report, sizeof report)) {
			if (pad.neutralPending)
				pad.neutralPending = false;
			else
				pad.inputPending = false;
		}
	}
}

class BleController : public IController {
	void begin() override
	{
		USBDevice.setID(0x1209, 0x4F51);
		USBDevice.setManufacturerDescriptor("OpenPuck");
		USBDevice.setProductDescriptor("OpenPuck BLE Gamepad");
		pads[0].usb.setReportDescriptor(usbReportMap,
						sizeof(usbReportMap));
		pads[0].usb.setPollInterval(1);
		pads[0].usb.begin();
		usbSteam.setStringDescriptor("Steam RF Gamepad");
		usbSteam.setReportDescriptor(usbReportMap,
					     sizeof(usbReportMap));
		usbSteam.setPollInterval(1);
		usbSteam.begin();
		pads[1].usb.setStringDescriptor("Xbox BLE Gamepad 2");
		pads[1].usb.setReportDescriptor(usbReportMap,
						sizeof(usbReportMap));
		pads[1].usb.setPollInterval(1);
		pads[1].usb.begin();
		usbTxRegisterDrain(drainUsb);
	}

	void onReport45(int slot, const uint8_t *report, bool, uint8_t) override
	{
		if (!report) {
			steamPending = false;
			steamNeutralPending = true;
			return;
		}
		const auto &in = g_in[slot];
		constexpr uint32_t buttons[] = {
			TB_A,	 TB_B,	  TB_X,	 TB_Y,	TB_LB,	  TB_RB,
			TB_MENU, TB_VIEW, TB_L3, TB_R3, TB_STEAM, TB_QAM,
		};
		steamReport.axes[0] = uint16_t(32768 + in.lx);
		steamReport.axes[1] = uint16_t(32767 - in.ly);
		steamReport.axes[2] = uint16_t(32768 + in.rx);
		steamReport.axes[3] = uint16_t(32767 - in.ry);
		steamReport.triggers[0] = uint16_t(in.lt * 1023u / 255u);
		steamReport.triggers[1] = uint16_t(in.rt * 1023u / 255u);
		steamReport.buttons = 0;
		for (unsigned i = 0; i < sizeof(buttons) / sizeof(buttons[0]);
		     i++)
			if (in.buttons & buttons[i])
				steamReport.buttons |= 1u << i;
		steamReport.hat = (psHatNibble(in.buttons) + 1) % 9;
		steamPending = true;
	}

	void task() override
	{
		if (!initialized)
			return;
		BleLock lock;
		if (pairing != noPad && int32_t(millis() - deadline) >= 0) {
			auto &pad = pads[pairing];
			pad.status = BlePairStatus::Expired;
			if (dialing == pairing &&
			    sd_ble_gap_connect_cancel() == NRF_SUCCESS)
				dialing = noPad;
			if (pad.link != BLE_CONN_HANDLE_INVALID) {
				pad.step = Step::None;
				sd_ble_gap_disconnect(
					pad.link,
					BLE_HCI_REMOTE_USER_TERMINATED_CONNECTION);
			}
			pairing = noPad;
		}
		bool scan = pairing != noPad;
		for (auto &pad : pads) {
			if (pad.link != BLE_CONN_HANDLE_INVALID &&
			    pad.step != Step::None && pad.step != Step::Input &&
			    int32_t(millis() - pad.setupDeadline) >= 0)
				fail(pad);
			scan |= pad.status == BlePairStatus::Reconnecting;
		}
		if (dialing != noPad || linkSetupInProgress())
			return;
		if (scan && !Bluefruit.Scanner.isRunning())
			Bluefruit.Scanner.start(scanTimeout);
		else if (!scan && Bluefruit.Scanner.isRunning())
			Bluefruit.Scanner.stop();
	}
};

BleController controller;
}

IController &g_bleCtl = controller;

void bleBegin()
{
	mutex = xSemaphoreCreateMutexStatic(&mutexStorage);
	initialized = Bluefruit.begin(0, padCount);
	if (!initialized)
		return;
	loadSlots();
	rfSharedBegin();
	Bluefruit.autoConnLed(false);
	Bluefruit.setEventCallback(onEvent);
	// Short scan windows leave gaps for Steam exchanges during pairing.
	Bluefruit.Scanner.setIntervalMS(50, 10);
	Bluefruit.Scanner.useActiveScan(true);
	Bluefruit.Scanner.restartOnDisconnect(false);
}

BlePairInfo blePairInfo()
{
	BlePairInfo info = {};
	if (!mutex)
		return info;
	BleLock lock;
	info.status = initialized ? pads[0].status : BlePairStatus::Error;
	for (uint8_t i = 0; i < padCount; i++) {
		info.slotStatus[i] = initialized ? pads[i].status :
						   BlePairStatus::Error;
		if (pads[i].selected)
			info.saved |= 1u << i;
	}
	const auto &pad = pads[0];
	if (pad.status == BlePairStatus::Ready) {
		info.reportId = pad.layout.id;
		info.reportSize = pad.layout.size;
		info.mapHandle = pad.mapHandle;
		info.inputHandle = pad.inputHandle;
		info.referenceHandle = pad.reports[pad.reportIndex].reference;
		info.cccdHandle = pad.reports[pad.reportIndex].cccd;
		info.mapSize = pad.mapLength;
		memcpy(info.offsets, pad.layout.offsets, sizeof info.offsets);
	}
	return info;
}

void bleStartPairing(uint8_t slot)
{
	if (!initialized || slot >= padCount)
		return;
	BleLock lock;
	auto &pad = pads[slot];
	if (pairing != noPad || pad.selected ||
	    pad.link != BLE_CONN_HANDLE_INVALID)
		return;
	deadline = millis() + pairWindowMs;
	pairing = slot;
	pad.status = BlePairStatus::Active;
}

bool bleForget(uint8_t slot)
{
	if (!initialized || slot >= padCount)
		return false;
	BleLock lock;
	auto &pad = pads[slot];
	if (dialing == slot || pairing == slot ||
	    (pad.link != BLE_CONN_HANDLE_INVALID && pad.step != Step::Input))
		return false;
	if (pad.selected) {
		char path[sizeof BOND_DIR_CNTR + 13];
		keyPath(path, sizeof path, pad.peer.id_addr_info);
		InternalFS._lockFS();
		const int err = lfs_remove(InternalFS._getFS(), path);
		InternalFS._unlockFS();
		if (err != 0 && err != LFS_ERR_NOENT)
			return false;
	}
	pad.selected = false;
	pad.status = BlePairStatus::Idle;
	pad.step = Step::None;
	pad.inputPending = false;
	pad.neutralPending = true;
	if (pad.link != BLE_CONN_HANDLE_INVALID)
		sd_ble_gap_disconnect(
			pad.link, BLE_HCI_REMOTE_USER_TERMINATED_CONNECTION);
	// Startup treats an absent key as an empty slot even after power loss
	// between key deletion and updating the slot index.
	return saveSlots();
}
