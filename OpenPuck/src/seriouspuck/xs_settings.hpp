#pragma once
// User settings of the SeriousPuck XS mode as a flat byte table: the WebUSB panel edits one byte at
// a time (field, value) and the nRF stores the table as is. Turned into the mapper configuration
// here so the host tests cover the conversion.
#include <cstdint>

#include "mapper.hpp"

namespace seriouspuck
{

// Buttons a paddle or QAM can press: action n is XboxButton bit n - 1.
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
	ActShare,
	ActLT,
	ActRT,
	ActCount,
	// XsRemapFirst fields only, where ActNone keeps the button's own function
	ActNothing = 63,
};

enum XsPadBits : uint8_t {
	XsLeftPadLeftStick = 1,
	XsRightPadRightStick = 2,
	XsLeftPadDpad8 = 4,
	XsLeftPadRightStick = 8,
	XsRightPadLeftStick = 16,
	XsLeftPadDpad4 = 32,
	XsRightPadMouseStick = 64, // PadUse::MouseStick
};

enum XsField : uint8_t {
	XsGyroMode = 0, // GyroMode
	XsGyroAxis, // GyroAxis
	XsGyroSensitivity, // 1..100: full stick at 3600 / value deg/s
	XsGyroCurve, // 20..200 percent
	XsGyroDeadzone, // 0..60 percent
	XsGyroSmoothing, // 0..100 percent
	XsGyroInvert, // bit 0 x, bit 1 y
	// XsPadBits; no bit set for a trackpad = it does nothing
	XsPadSticks,
	XsRumbleToPad, // 0/1: console rumble also to the real controller
	XsPaddleL4, // XsAction
	XsPaddleL5,
	XsPaddleR4,
	XsPaddleR5,
	XsQam, // XsAction; ActNone is the mode's default, Share
	XsSwapAbXy, // 0/1
	XsPadHaptics, // 0/1: the controller's own trackpad ticks
	XsLedBright, // 0 controller default, 1..100 percent
	XsSteamRumble, // 0/1: console rumble on the Steam Controller
	XsPadMouseSpeed, // no longer used, XsPadMouseDiv replaced it
	XsPadMouseDeadzone, // 0..60 percent
	XsLeftPadClick, // 20: XsAction
	XsRightPadClick,
	XsLeftPadZones, // 0/1: the four fields below instead of XsLeftPadClick
	XsZoneUp, // XsAction
	XsZoneRight,
	XsZoneDown,
	XsZoneLeft,
	// 0 none, L4, L5, R4, R5, QAM, left trackpad click, right trackpad click
	XsGyroButton,
	XsGyroButtonMode, // GyroButtonMode
	XsLeftStickDeadzone, // 0..50 percent
	XsLeftStickCurve, // 50..200 percent
	XsRightStickDeadzone,
	XsRightStickCurve,
	XsLeftTriggerStart, // 0..50 percent of the travel
	XsLeftTriggerFull, // 5..100 percent of the travel
	XsRightTriggerStart,
	XsRightTriggerFull,
	XsProfileChord, // 0/1: QAM + D-pad picks a profile
	// Tell the console the Steam Controller's battery level: 0 no, 1 as a
	// rechargeable pack, 2 as plain cells
	XsBattery,
	// 0..99: percent of the swipe speed kept every 4 ms, like the trackpad mouse
	XsPadMouseGlide,
	XsPadMouseDiv, // 40: 4..200, the trackpad mouse's divisor: lower = faster
	// 41..57: XsAction or ActNothing for each RemapButton
	XsRemapFirst,
	XsFieldCount = XsRemapFirst + RemapCount
};

// Version 1 tables carried keyboard and mouse fields in the middle and are not read. New fields
// go at the end without a new version: a shorter stored table keeps their defaults.
constexpr uint8_t kXsSettingsVersion = 2;
// Independent tables, one of them in use.
constexpr uint8_t kXsProfiles = 4;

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
