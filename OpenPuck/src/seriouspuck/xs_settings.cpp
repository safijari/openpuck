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
		return { 1, 100 };
	case XsGyroCurve:
		return { 20, 200 };
	case XsGyroDeadzone:
		return { 0, 60 };
	case XsGyroSmoothing:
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
	default:
		return { 0, ActCount - 1 };
	}
}

uint32_t paddle(uint8_t action)
{
	return action >= ActA && action <= ActGuide ? 1u << (action - ActA) : 0;
}

} // namespace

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
	s.v[XsRumbleToPad] = 1;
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

} // namespace seriouspuck

#endif
