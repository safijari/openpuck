#include "seriouspuck/xs_settings.hpp"

#include <cstring>

#include "check.hpp"

using namespace seriouspuck;

namespace
{

void test_defaults_match_previous_gyro()
{
	const MapperConfig m = XsSettings::defaults().mapper();
	CHECK(m.gyro_mode == GyroMode::AimTrigger);
	CHECK(m.gyro_horizontal == GyroAxis::Yaw);
	CHECK(m.gyro_full_scale_dps == 360.0f);
	CHECK(m.gyro_curve > 0.69f && m.gyro_curve < 0.71f);
	CHECK(m.gyro_deadzone_offset > 0.19f && m.gyro_deadzone_offset < 0.21f);
	CHECK(m.gyro_smoothing > 0.36f && m.gyro_smoothing < 0.38f);
	CHECK(m.left_pad_stick && m.right_pad_stick);
	CHECK(!m.gyro_invert_x && !m.gyro_invert_y);
	CHECK_EQ(m.paddle_l4, 0u);
	CHECK(XsSettings::defaults().rumble_to_pad());
}

void test_set_clamps_and_rejects()
{
	XsSettings s = XsSettings::defaults();
	CHECK(s.set(XsGyroSensitivity, 0));
	CHECK_EQ(s.v[XsGyroSensitivity], 1);
	CHECK(s.set(XsGyroMode, 9));
	CHECK_EQ(s.v[XsGyroMode], 3);
	CHECK(s.set(XsPaddleL4, ActCount)); // not a button
	CHECK_EQ(s.v[XsPaddleL4], ActGuide);
	CHECK(!s.set(XsFieldCount, 1));

	std::memset(s.v, 0xFF, sizeof(s.v));
	s.sanitize();
	CHECK_EQ(s.v[XsGyroCurve], 200);
	CHECK_EQ(s.v[XsRumbleToPad], 1);
	CHECK_EQ(s.v[XsPaddleR5], ActGuide);
}

void test_rebinding()
{
	XsSettings s = XsSettings::defaults();
	s.set(XsPaddleR5, ActDpadDown);
	s.set(XsPadSticks, 1);
	s.set(XsGyroInvert, 2);

	const MapperConfig m = s.mapper();
	CHECK_EQ(m.paddle_r5, (uint32_t)XboxDpadDown);
	CHECK(m.left_pad_stick && !m.right_pad_stick);
	CHECK(!m.gyro_invert_x && m.gyro_invert_y);
}

} // namespace

int main()
{
	test_defaults_match_previous_gyro();
	test_set_clamps_and_rejects();
	test_rebinding();
	return test_result("xs_settings_test");
}
