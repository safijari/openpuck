#pragma once
// User settings of the SeriousPuck XS mode as a flat byte table: the WebUSB panel edits one byte at
// a time (field, value) and the nRF stores the table as is. Turned into the mapper configuration
// here so the host tests cover the conversion.
#include <cstdint>

#include "mapper.hpp"

namespace seriouspuck
{

// Buttons a paddle can press: 1..15 are the XboxButton bits 0..14.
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
	XsRumbleToPad, // 0/1: console rumble also to the real controller
	XsPaddleL4, // XsAction 0..15
	XsPaddleL5,
	XsPaddleR4,
	XsPaddleR5,
	XsFieldCount
};

// Version 1 tables carried keyboard and mouse fields in the middle and are not read.
constexpr uint8_t kXsSettingsVersion = 2;

struct XsSettings {
	uint8_t v[XsFieldCount]{};

	static XsSettings defaults();
	// Stores `value` clamped to the field's range. False for an unknown field.
	bool set(uint8_t field, uint8_t value);
	// Brings every field into its range (after loading from flash).
	void sanitize();

	MapperConfig mapper() const;
	bool rumble_to_pad() const
	{
		return v[XsRumbleToPad] != 0;
	}
};

} // namespace seriouspuck
