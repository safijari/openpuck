#pragma once
#include <Arduino.h>
#include <stddef.h>
#include <stdint.h>
#include <class/hid/hid.h>

#define CFG_TUD_MEM_ALIGN __attribute__((aligned(4)))
#define CFG_TUSB_DEBUG 0

// Must match the Makefile's CFG_TUD_HID: modes size their slot pools from it.
#define CFG_TUD_HID 6
#define CFG_TUD_VENDOR_TX_BUFSIZE 256

enum xfer_result_t {
	XFER_RESULT_SUCCESS,
	XFER_RESULT_FAILED,
	XFER_RESULT_STALLED,
	XFER_RESULT_TIMEOUT,
	XFER_RESULT_INVALID,
};

enum {
	TUSB_DESC_STRING = 3,
	TUSB_DESC_INTERFACE = 4,
	TUSB_DESC_ENDPOINT = 5,
	TUSB_DESC_INTERFACE_ASSOCIATION = 11,
	TUSB_XFER_INTERRUPT = 3,
	TUSB_DIR_OUT = 0,
	TUSB_DIR_IN = 1,
};

struct __attribute__((packed)) tusb_desc_interface_t {
	uint8_t bLength, bDescriptorType, bInterfaceNumber, bAlternateSetting;
	uint8_t bNumEndpoints, bInterfaceClass, bInterfaceSubClass;
	uint8_t bInterfaceProtocol, iInterface;
};

struct __attribute__((packed)) tusb_desc_endpoint_t {
	uint8_t bLength, bDescriptorType, bEndpointAddress;
	struct __attribute__((packed)) {
		uint8_t xfer : 2;
		uint8_t sync : 2;
		uint8_t usage : 2;
		uint8_t : 2;
	} bmAttributes;
	uint16_t wMaxPacketSize;
	uint8_t bInterval;
};

struct __attribute__((packed)) tusb_desc_interface_assoc_t {
	uint8_t bLength, bDescriptorType, bFirstInterface, bInterfaceCount;
	uint8_t bFunctionClass, bFunctionSubClass, bFunctionProtocol, iFunction;
};

#define U16_TO_U8S_LE(value) \
	(uint8_t)((value) & 0xFF), (uint8_t)(((value) >> 8) & 0xFF)

static inline uint8_t tu_edpt_number(uint8_t address)
{
	return address & 0x7F;
}

static inline uint8_t tu_edpt_dir(uint8_t address)
{
	return address & 0x80 ? TUSB_DIR_IN : TUSB_DIR_OUT;
}

static inline uint16_t tu_le16toh(uint16_t value)
{
	return value;
}

struct __attribute__((packed)) tusb_desc_device_t {
	uint8_t bLength, bDescriptorType;
	uint16_t bcdUSB;
	uint8_t bDeviceClass, bDeviceSubClass, bDeviceProtocol, bMaxPacketSize0;
	uint16_t idVendor, idProduct, bcdDevice;
	uint8_t iManufacturer, iProduct, iSerialNumber, bNumConfigurations;
};

struct tusb_control_request_t {
	uint8_t bmRequestType;
	uint8_t bRequest;
	uint16_t wValue;
	uint16_t wIndex;
	uint16_t wLength;
};

enum {
	CONTROL_STAGE_SETUP,
	CONTROL_STAGE_DATA,
	CONTROL_STAGE_ACK,
};

extern "C" {
bool tud_control_xfer(uint8_t rhport, const tusb_control_request_t *request,
		      void *buffer, uint16_t length);

bool tud_mounted();
uint32_t tud_vendor_write_available();
void tud_sof_cb_enable(bool enable);
const uint8_t *tud_descriptor_device_cb();
}

class Adafruit_USBD_Interface {
    protected:
	uint8_t _strid = 0;

    public:
	virtual ~Adafruit_USBD_Interface() = default;
	virtual uint16_t getInterfaceDescriptor(uint8_t itfnum, uint8_t *buf,
						uint16_t bufsize) = 0;
	void setStringDescriptor(const char *str);
};

// Records what a mode registers so a test can play the USB host against it.
class Adafruit_USBD_HID : public Adafruit_USBD_Interface {
    public:
	typedef uint16_t (*get_report_callback_t)(uint8_t rid,
						  hid_report_type_t type,
						  uint8_t *buf, uint16_t len);
	typedef void (*set_report_callback_t)(uint8_t rid,
					      hid_report_type_t type,
					      uint8_t const *buf, uint16_t len);

	void setPollInterval(uint8_t ms);
	void setReportDescriptor(uint8_t const *desc, uint16_t len);
	void setReportCallback(get_report_callback_t get,
			       set_report_callback_t set);
	void enableOutEndpoint(bool enable);
	bool begin();
	bool ready();
	bool sendReport(uint8_t rid, void const *report, uint8_t len);
	uint16_t getInterfaceDescriptor(uint8_t itfnum, uint8_t *buf,
					uint16_t bufsize) override;

	get_report_callback_t hostGet = nullptr;
	set_report_callback_t hostSet = nullptr;
	uint8_t const *descriptor = nullptr;
	uint16_t descriptorLen = 0;
	bool outEndpoint = false;
	bool begun = false;
	bool isReady = true;
	bool sendFails = false;
	// Runs inside sendReport(), as a USB-task callback could
	void (*duringSend)() = nullptr;
};

// host::panelSend() and host::panelRead() are the browser's end of this pipe.
class Adafruit_USBD_WebUSB {
    public:
	bool connected();
	int available();
	int read();
	size_t write(const uint8_t *data, size_t len);
	void flush();
};

class Adafruit_USBD_Device {
    public:
	uint8_t allocInterface(uint8_t count);
	uint8_t allocEndpoint(uint8_t direction);
	bool addInterface(Adafruit_USBD_Interface &interface);
	void setID(uint16_t vendor, uint16_t product);
	void setVersion(uint16_t version);
	void setDeviceVersion(uint16_t version);
	void setManufacturerDescriptor(const char *str);
	void setProductDescriptor(const char *str);
	void setSerialDescriptor(const char *str);
	void setConfigurationAttribute(uint8_t attributes);
	void setConfigurationMaxPower(uint16_t milliamps);
	bool mounted();
	bool suspended();
};

extern Adafruit_USBD_Device TinyUSBDevice;
#define USBDevice TinyUSBDevice
