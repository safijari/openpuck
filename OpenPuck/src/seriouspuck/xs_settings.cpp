// On Arduino only in the SeriousPuck XS build (make xs-nrf, C++17).
#if !defined(ARDUINO) || SERIOUSPUCK
#include "xs_settings.hpp"

namespace seriouspuck
{

namespace
{

struct Range {
	uint8_t lo, hi;
};

Range range(uint8_t field)
{
	switch (field) {
	case XsGyroMode:
		return { 0, 3 };
	case XsGyroAxis:
		return { 0, 1 };
	case XsGyroSensitivity:
	case XsMouseSensitivity:
		return { 1, 100 };
	case XsGyroCurve:
	case XsMouseCurve:
		return { 20, 200 };
	case XsGyroDeadzone:
	case XsMouseDeadzone:
		return { 0, 60 };
	case XsGyroSmoothing:
	case XsMouseSmoothing:
		return { 0, 100 };
	case XsGyroInvert:
	case XsPadSticks:
		return { 0, 3 };
	case XsRumbleToPad:
		return { 0, 1 };
	case XsPaddleL4:
	case XsPaddleL5:
	case XsPaddleR4:
	case XsPaddleR5:
		return { 0, ActGuide };
	default:
		break;
	}
	// HID usages up to the last modifier
	if (field >= XsKeyFirst && field < XsMouseFirst)
		return { 0, 0xE7 };
	return { 0, ActCount - 1 }; // mouse buttons
}

uint32_t paddle(uint8_t action)
{
	return action >= ActA && action <= ActGuide ? 1u << (action - ActA) : 0;
}

} // namespace

Binding action_binding(uint8_t action)
{
	if (action >= ActA && action <= ActGuide)
		return { KeyTarget::Button, 1u << (action - ActA) };
	switch (action) {
	case ActLeftUp:
		return { KeyTarget::LeftUp, 0 };
	case ActLeftDown:
		return { KeyTarget::LeftDown, 0 };
	case ActLeftLeft:
		return { KeyTarget::LeftLeft, 0 };
	case ActLeftRight:
		return { KeyTarget::LeftRight, 0 };
	case ActLT:
		return { KeyTarget::LeftTrigger, 0 };
	case ActRT:
		return { KeyTarget::RightTrigger, 0 };
	case ActMenuToggle:
		return { KeyTarget::MenuToggle, 0 };
	default:
		return {};
	}
}

XsSettings XsSettings::defaults()
{
	XsSettings s;
	s.v[XsGyroMode] = (uint8_t)GyroMode::AimTrigger;
	s.v[XsGyroAxis] = (uint8_t)GyroAxis::Yaw;
	s.v[XsGyroSensitivity] = 10;
	s.v[XsGyroCurve] = 70;
	s.v[XsGyroDeadzone] = 20;
	s.v[XsGyroSmoothing] = 70;
	s.v[XsPadSticks] = 3;
	s.v[XsMouseSensitivity] = 50;
	s.v[XsMouseCurve] = 70;
	s.v[XsMouseDeadzone] = 20;
	s.v[XsMouseSmoothing] = 70;
	s.v[XsRumbleToPad] = 1;

	struct Key {
		uint8_t action, usage;
	};
	static const Key kKeys[] = {
		{ ActA, hid::Space },	   { ActB, hid::C },
		{ ActX, hid::E },	   { ActY, hid::N1 },
		{ ActLB, hid::Q },	   { ActRB, hid::T },
		{ ActL3, hid::LeftShift }, { ActR3, hid::X },
		{ ActMenu, hid::Esc },	   { ActView, hid::Tab },
		{ ActDpadUp, hid::G },	   { ActDpadDown, hid::B },
		{ ActDpadLeft, hid::N3 },  { ActDpadRight, hid::F },
		{ ActGuide, hid::Grave },  { ActLeftUp, hid::W },
		{ ActLeftDown, hid::S },   { ActLeftLeft, hid::A },
		{ ActLeftRight, hid::D },  { ActMenuToggle, hid::Backspace },
	};
	for (const Key &k : kKeys)
		s.v[xs_key_field(k.action)] = k.usage;

	s.v[XsMouseFirst + 0] = ActRT; // left: fire
	s.v[XsMouseFirst + 1] = ActLT; // right: aim
	s.v[XsMouseFirst + 2] = ActRB; // middle
	s.v[XsMenuMouseFirst + 0] = ActA;
	s.v[XsMenuMouseFirst + 1] = ActX;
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
	c.left_pad_stick = v[XsPadSticks] & 1;
	c.right_pad_stick = v[XsPadSticks] & 2;
	c.paddle_l4 = paddle(v[XsPaddleL4]);
	c.paddle_l5 = paddle(v[XsPaddleL5]);
	c.paddle_r4 = paddle(v[XsPaddleR4]);
	c.paddle_r5 = paddle(v[XsPaddleR5]);
	return c;
}

KbmConfig XsSettings::kbm() const
{
	KbmConfig c;
	for (uint8_t a = ActA; a < ActCount && c.key_count < kMaxKeyBindings;
	     a++) {
		const uint8_t key = v[xs_key_field(a)];
		if (key)
			c.keys[c.key_count++] = { key, action_binding(a) };
	}
	for (int i = 0; i < 5; i++)
		c.mouse[i] = action_binding(v[XsMouseFirst + i]);
	for (int i = 0; i < 2; i++)
		c.menu_mouse[i] = action_binding(v[XsMenuMouseFirst + i]);
	c.mouse_sensitivity = v[XsMouseSensitivity];
	c.mouse_curve = v[XsMouseCurve];
	c.mouse_deadzone = v[XsMouseDeadzone];
	c.mouse_smoothing = v[XsMouseSmoothing];
	return c;
}

} // namespace seriouspuck

#endif
