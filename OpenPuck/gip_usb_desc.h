// gip_usb_desc.h -- USB descriptors of the Xbox Series X mode, pure C++ so
// that tests/gip validates the exact bytes the firmware serves.
//
// The mode enumerates as the genuine wired controller does (Series X|S Model
// 1914, 045E:0B12 bcdDevice 0x0509): bcdUSB 2.00, device class FF/47/D0,
// three FF/47/D0 interfaces with two alternate settings each,
//   IF0 GIP data:  interrupt OUT 0x02 + IN 0x82, 64 B (alt 1: IN bInterval 2)
//   IF1 audio:     alt 1 isochronous OUT 228 B + IN 64 B (headset jack,
//                  selected only while a headset client is announced)
//   IF2:           alt 1 bulk OUT 0x04 + IN 0x84, 64 B
// MS OS 1.0 string 0xEE "MSFT100" vendor 0x90, no BOS. dc1-controller binds
// the whole device on usbhub3's PDO, the stack a genuine controller gets.
//
// The one difference: the nRF52840 has isochronous only on EP8, so IF1 uses
// 0x08 / 0x88 where the genuine pad uses 0x03 / 0x83. Hosts take endpoint
// addresses from the descriptors.
//
// NEVER make this a 00/00/00 composite with XGIP10 on one function, for
// example to add WebUSB or the wake mouse: usbccgp then splits IF0 off and
// dc1-controller starts on its child PDO, which bugchecks Windows (0x7E in
// Wdf01000) every time the device enumerates.
#pragma once
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define GIP_USB_VID 0x045Eu
#define GIP_USB_PID 0x0B12u
#define GIP_USB_BCD 0x0200u
#define GIP_USB_BCD_DEVICE 0x0509u
#define GIP_DEV_CLASS 0xFFu
#define GIP_DEV_SUBCLASS 0x47u
#define GIP_DEV_PROTOCOL 0xD0u
#define GIP_NUM_ITF 3u
#define GIP_USB_POWER_MA 500u

#define GIP_EP_DATA_OUT 0x02u
#define GIP_EP_DATA_IN 0x82u
#define GIP_EP_AUDIO_OUT 0x08u
#define GIP_EP_AUDIO_IN 0x88u
#define GIP_EP_BULK_OUT 0x04u
#define GIP_EP_BULK_IN 0x84u
#define GIP_AUDIO_OUT_SIZE 228u
#define GIP_AUDIO_IN_SIZE 64u

// MS OS 1.0 string 0xEE vendor code (MS-GIPUSB 2.2.3)
#define GIP_MSOS1_VENDOR 0x90u

// The string itself: bLength 18, type 3, "MSFT100", vendor code
static const uint16_t GIP_MSOS1_STRING[9] = { 0x0312, 'M', 'S',
					      'F',    'T', '1',
					      '0',    '0', GIP_MSOS1_VENDOR };

// MS OS 1.0 Extended Compatible ID descriptor (40 B): XGIP10 on IF0.
static const uint8_t GIP_MS_OS_10_COMPAT[40] = {
	0x28, 0x00, 0x00, 0x00, // dwLength = 40
	0x00, 0x01, // bcdVersion = 1.00
	0x04, 0x00, // wIndex = Extended Compat ID
	0x01, // bCount = 1 function
	0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, // reserved
	0x00, // bFirstInterfaceNumber = 0
	0x01, // reserved
	'X',  'G',  'I',  'P',	'1',  '0',  0x00, 0x00, // compatibleID
	0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, // subCompatibleID
	0x00, 0x00, 0x00, 0x00, 0x00, 0x00 // reserved
};

// The device descriptor as the core builds it (strings 1, 2, 3)
static const uint8_t GIP_DEVICE_DESC[18] = { 18,   1,	 0x00, 0x02, 0xFF, 0x47,
					     0xD0, 64,	 0x5E, 0x04, 0x12, 0x0B,
					     0x09, 0x05, 1,    2,    3,	   1 };

// Everything after the 9-byte configuration header (wTotalLength 119).
#define GIP_FUNC_DESC_LEN 110u

// The configuration header: 3 interfaces, remote wakeup, 500 mA
static const uint8_t GIP_CONFIG_HEADER[9] = {
	9, 2, 9u + GIP_FUNC_DESC_LEN, 0, GIP_NUM_ITF, 1, 0, 0xA0, 250
};

// clang-format off
static const uint8_t GIP_FUNC_DESC[GIP_FUNC_DESC_LEN] = {
	9, 4, 0, 0, 2, 0xFF, 0x47, 0xD0, 0,
	7, 5, GIP_EP_DATA_OUT, 3, 64, 0, 4,
	7, 5, GIP_EP_DATA_IN, 3, 64, 0, 4,
	9, 4, 0, 1, 2, 0xFF, 0x47, 0xD0, 0,
	7, 5, GIP_EP_DATA_OUT, 3, 64, 0, 4,
	7, 5, GIP_EP_DATA_IN, 3, 64, 0, 2,
	9, 4, 1, 0, 0, 0xFF, 0x47, 0xD0, 0,
	9, 4, 1, 1, 2, 0xFF, 0x47, 0xD0, 0,
	7, 5, GIP_EP_AUDIO_OUT, 1, GIP_AUDIO_OUT_SIZE, 0, 1,
	7, 5, GIP_EP_AUDIO_IN, 1, GIP_AUDIO_IN_SIZE, 0, 1,
	9, 4, 2, 0, 0, 0xFF, 0x47, 0xD0, 0,
	9, 4, 2, 1, 2, 0xFF, 0x47, 0xD0, 0,
	7, 5, GIP_EP_BULK_OUT, 2, 64, 0, 0,
	7, 5, GIP_EP_BULK_IN, 2, 64, 0, 0,
};
// clang-format on

// What the firmware is about to enumerate with, compared byte for byte with
// the layout above. Anything else is refused before the host sees it (see
// the composite warning at the top). A BOS must be absent: at bcdUSB 2.00 the
// genuine pad has none, and an MS OS 2.0 set in one is how the bugchecking
// build got XGIP10 onto a composite function.
static inline bool gipUsbLayoutOk(const uint8_t *dev, const uint8_t *cfg,
				  const uint8_t *bos, const uint16_t *msos1)
{
	return dev && cfg && msos1 && !bos &&
	       memcmp(dev, GIP_DEVICE_DESC, sizeof GIP_DEVICE_DESC) == 0 &&
	       memcmp(cfg, GIP_CONFIG_HEADER, sizeof GIP_CONFIG_HEADER) == 0 &&
	       memcmp(cfg + sizeof GIP_CONFIG_HEADER, GIP_FUNC_DESC,
		      sizeof GIP_FUNC_DESC) == 0 &&
	       memcmp(msos1, GIP_MSOS1_STRING, sizeof GIP_MSOS1_STRING) == 0;
}

// Genuine iSerialNumber: 14 decimal digits written as their ASCII hex, 28
// characters ("01020304050607" -> "3031303230333034303530363037"). Ours are
// 14 digits hashed from the unit name.
static inline void gipSerialDigits(char dig[14], const char *unit)
{
	uint64_t h = 0xCBF29CE484222325ull;
	for (const char *p = unit; p && *p; p++)
		h = (h ^ (uint8_t)*p) * 0x100000001B3ull;
	uint64_t v = h % 100000000000000ull;
	for (int i = 13; i >= 0; i--) {
		dig[i] = (char)('0' + v % 10u);
		v /= 10u;
	}
}

static inline void gipBuildSerial(char out[29], const char *unit)
{
	char dig[14];
	gipSerialDigits(dig, unit);
	for (int i = 0; i < 14; i++) {
		out[2 * i] = '3';
		out[2 * i + 1] = dig[i];
	}
	out[28] = 0;
}
