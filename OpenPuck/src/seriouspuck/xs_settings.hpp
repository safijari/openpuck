#pragma once
// User settings of the SeriousPuck XS mode as a flat byte table: the WebUSB panel edits one byte at
// a time (field, value) and the nRF stores the table as is. Turned into the mapper and
// keyboard/mouse configurations here so the host tests cover the conversion.
#include <cstdint>

#include "kbm.hpp"
#include "mapper.hpp"

namespace seriouspuck
{

// Actions a key, a mouse button or a paddle can trigger. 1..15 are the XboxButton bits 0..14.
enum XsAction : uint8_t {
	ActNone = 0,
	ActA = 1,
	ActB,
	ActX,
	ActY,
	ActLB,
	ActRB,
	ActL3,
	ActR3,
	ActMenu,
	ActView,
	ActDpadUp,
	ActDpadDown,
	ActDpadLeft,
	ActDpadRight,
	ActGuide, // 15
	ActLeftUp,
	ActLeftDown,
	ActLeftLeft,
	ActLeftRight,
	ActLT,
	ActRT,
	ActMenuToggle, // 22
	ActCount
};

enum XsField : uint8_t {
	XsGyroMode = 0, // GyroMode
	XsGyroAxis, // GyroAxis
	XsGyroSensitivity, // 1..100: full stick at 3600 / value deg/s
	XsGyroCurve, // 20..200 percent
	XsGyroDeadzone, // 0..60 percent
	XsGyroSmoothing, // 0..100 percent
	XsGyroInvert, // bit 0 x, bit 1 y
	XsPadSticks, // bit 0 left trackpad, bit 1 right trackpad act as sticks
	XsMouseSensitivity, // 1..100
	XsMouseCurve, // 20..200 percent
	XsMouseDeadzone, // 0..60 percent
	XsMouseSmoothing, // 0..100 percent
	XsRumbleToPad, // 0/1: console rumble also to the real controller
	XsPaddleL4, // XsAction 0..15
	XsPaddleL5,
	XsPaddleR4,
	XsPaddleR5,
	// HID usage of the key for action a is at XsKeyFirst + a - 1 (0 = no key).
	XsKeyFirst = 17,
	// Mouse left, right, middle, back, forward: XsAction.
	XsMouseFirst = XsKeyFirst + (int)ActCount - 1,
	// Mouse left / right in menu mode: XsAction.
	XsMenuMouseFirst = XsMouseFirst + 5,
	XsFieldCount = XsMenuMouseFirst + 2
};

constexpr uint8_t kXsSettingsVersion = 1;

constexpr uint8_t xs_key_field(uint8_t action)
{
	return (uint8_t)(XsKeyFirst + action - 1);
}

struct XsSettings {
	uint8_t v[XsFieldCount]{};

	static XsSettings defaults();
	// Stores `value` clamped to the field's range. False for an unknown field.
	bool set(uint8_t field, uint8_t value);
	// Brings every field into its range (after loading from flash).
	void sanitize();

	MapperConfig mapper() const;
	KbmConfig kbm() const;
	bool rumble_to_pad() const
	{
		return v[XsRumbleToPad] != 0;
	}
};

Binding action_binding(uint8_t action);

} // namespace seriouspuck
