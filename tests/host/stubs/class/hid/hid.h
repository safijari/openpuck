#pragma once
#include <stdint.h>

// Values come from the USB HID specification / HID Usage Tables.
enum hid_report_type_t {
	HID_REPORT_TYPE_INVALID,
	HID_REPORT_TYPE_INPUT,
	HID_REPORT_TYPE_OUTPUT,
	HID_REPORT_TYPE_FEATURE,
};

struct __attribute__((packed)) hid_mouse_report_t {
	uint8_t buttons;
	int8_t x, y, wheel, pan;
};

#define HID_KEY_O 0x12
#define HID_KEY_ENTER 0x28
#define HID_KEY_ESCAPE 0x29
#define HID_KEY_TAB 0x2B
#define HID_KEY_PAGE_UP 0x4B
#define HID_KEY_DELETE 0x4C
#define HID_KEY_PAGE_DOWN 0x4E
#define HID_KEY_ARROW_RIGHT 0x4F
#define HID_KEY_ARROW_LEFT 0x50
#define HID_KEY_ARROW_DOWN 0x51
#define HID_KEY_ARROW_UP 0x52
