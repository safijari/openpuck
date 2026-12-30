// On Arduino only in the SeriousPuck XS build (make xs-nrf, C++17).
#if !defined(ARDUINO) || SERIOUSPUCK
#include "xs_settings.hpp"

namespace seriouspuck
{

namespace
{

constexpr uint32_t kGyroButtons[] = { 0,  L4,  L5,	  R4,
				      R5, QAM, LPadClick, RPadClick };

struct Range {
	uint8_t lo, hi;
};

Range range(uint8_t field)
{
	if (field >= XsRemapFirst)
		return { 0, ActNothing };
	switch (field) {
	case XsGyroMode:
		return { 0, 7 };
	case XsPadSticks:
		return { 0, 127 };
	case XsGyroAxis:
		return { 0, 1 };
	case XsGyroSensitivity:
		return { 1, 100 };
	case XsGyroCurve:
		return { 20, 200 };
	case XsGyroDeadzone:
	case XsPadMouseDeadzone:
		return { 0, 60 };
	case XsGyroSmoothing:
		return { 0, 100 };
	case XsPadMouseGlide:
		return { 0, 99 };
	case XsPadMouseDiv:
		return { 4, 200 };
	case XsGyroInvert:
		return { 0, 3 };
	case XsRumbleToPad:
	case XsSwapAbXy:
	case XsPadHaptics:
	case XsSteamRumble:
		return { 0, 1 };
	case XsLeftPadZones:
	case XsProfileChord:
		return { 0, 1 };
	case XsBattery:
		return { 0, 2 };
	case XsGyroButton:
		return { 0, sizeof kGyroButtons / sizeof kGyroButtons[0] - 1 };
	case XsGyroButtonMode:
		return { 0, 2 };
	case XsLeftStickDeadzone:
	case XsRightStickDeadzone:
	case XsLeftTriggerStart:
	case XsRightTriggerStart:
		return { 0, 50 };
	case XsLeftStickCurve:
	case XsRightStickCurve:
		return { 50, 200 };
	case XsLeftTriggerFull:
	case XsRightTriggerFull:
		return { 5, 100 };
	case XsPadMouseSpeed:
		return { 10, 250 };
	case XsLedBright:
		return { 0, 100 };
	case XsPaddleL4:
	case XsPaddleL5:
	case XsPaddleR4:
	case XsPaddleR5:
	case XsQam:
	default:
		return { 0, ActCount - 1 };
	}
}

uint32_t target(uint8_t action)
{
	return action >= ActA && action < ActCount ? 1u << (action - ActA) : 0;
}

uint16_t travel(uint8_t percent)
{
	return static_cast<uint16_t>(percent * 65535u / 100u);
}

} // namespace

XsSettings XsSettings::defaults()
{
	XsSettings s;
	s.v[XsGyroMode] = (uint8_t)GyroMode::Off;
	s.v[XsGyroAxis] = (uint8_t)GyroAxis::Yaw;
	s.v[XsGyroSensitivity] = 10;
	s.v[XsGyroCurve] = 70;
	s.v[XsGyroDeadzone] = 20;
	s.v[XsGyroSmoothing] = 70;
	s.v[XsPadSticks] = 0;
	s.v[XsRumbleToPad] = 0;
	s.v[XsQam] = ActNone;
	s.v[XsPadHaptics] = 1;
	s.v[XsSteamRumble] = 1;
	s.v[XsPadMouseSpeed] = 100;
	s.v[XsPadMouseDeadzone] = 20;
	s.v[XsPadMouseGlide] = 94;
	s.v[XsPadMouseDiv] = 64;
	s.v[XsLeftStickCurve] = s.v[XsRightStickCurve] = 100;
	s.v[XsLeftTriggerFull] = s.v[XsRightTriggerFull] = 100;
	s.v[XsProfileChord] = 1;
	return s;
}

bool XsSettings::set(uint8_t field, uint8_t value)
{
	if (field >= XsFieldCount)
		return false;
	const Range r = range(field);
	v[field] = value < r.lo ? r.lo : value > r.hi ? r.hi : value;
	return true;
}

void XsSettings::sanitize()
{
	for (uint8_t f = 0; f < XsFieldCount; f++)
		set(f, v[f]);
}

MapperConfig XsSettings::mapper() const
{
	MapperConfig c;
	c.gyro_mode = (GyroMode)v[XsGyroMode];
	c.gyro_horizontal = (GyroAxis)v[XsGyroAxis];
	c.gyro_full_scale_dps = 3600.0f / v[XsGyroSensitivity];
	c.gyro_curve = v[XsGyroCurve] / 100.0f;
	c.gyro_deadzone_offset = v[XsGyroDeadzone] / 100.0f;
	c.gyro_smoothing = 1.0f - 0.9f * v[XsGyroSmoothing] / 100.0f;
	c.gyro_invert_x = v[XsGyroInvert] & 1;
	c.gyro_invert_y = v[XsGyroInvert] & 2;
	const uint8_t pads = v[XsPadSticks];
	c.left_pad = pads & XsLeftPadDpad4	? PadUse::Dpad4 :
		     pads & XsLeftPadDpad8	? PadUse::Dpad8 :
		     pads & XsLeftPadRightStick ? PadUse::RightStick :
		     pads & XsLeftPadLeftStick	? PadUse::LeftStick :
						  PadUse::Off;
	c.right_pad = pads & XsRightPadMouseStick ? PadUse::MouseStick :
		      pads & XsRightPadLeftStick  ? PadUse::LeftStick :
		      pads & XsRightPadRightStick ? PadUse::RightStick :
						    PadUse::Off;
	c.pad_mouse_div = v[XsPadMouseDiv];
	c.pad_mouse_friction = v[XsPadMouseGlide] / 100.0f;
	c.pad_mouse_deadzone_offset = v[XsPadMouseDeadzone] / 100.0f;
	c.swap_ab_xy = v[XsSwapAbXy];
	c.paddle_l4 = target(v[XsPaddleL4]);
	c.paddle_l5 = target(v[XsPaddleL5]);
	c.paddle_r4 = target(v[XsPaddleR4]);
	c.paddle_r5 = target(v[XsPaddleR5]);
	for (uint8_t i = 0; i < RemapCount; i++) {
		const uint8_t action = v[XsRemapFirst + i];
		c.remap[i] = action == ActNone ? 0 :
			     target(action)    ? target(action) :
						 kRemapNothing;
	}
	c.qam = v[XsQam] == ActNone ? XboxShare : target(v[XsQam]);
	c.left_pad_click = target(v[XsLeftPadClick]);
	c.right_pad_click = target(v[XsRightPadClick]);
	c.left_pad_zones = v[XsLeftPadZones];
	for (uint8_t i = 0; i < 4; i++)
		c.left_pad_zone[i] = target(v[XsZoneUp + i]);
	c.gyro_button = kGyroButtons[v[XsGyroButton]];
	c.gyro_button_mode = (GyroButtonMode)v[XsGyroButtonMode];
	c.left_stick = { v[XsLeftStickDeadzone] / 100.0f,
			 v[XsLeftStickCurve] / 100.0f };
	c.right_stick = { v[XsRightStickDeadzone] / 100.0f,
			  v[XsRightStickCurve] / 100.0f };
	c.left_trigger = { travel(v[XsLeftTriggerStart]),
			   travel(v[XsLeftTriggerFull]) };
	c.right_trigger = { travel(v[XsRightTriggerStart]),
			    travel(v[XsRightTriggerFull]) };
	c.profile_chord = v[XsProfileChord];
	return c;
}

} // namespace seriouspuck

#endif
