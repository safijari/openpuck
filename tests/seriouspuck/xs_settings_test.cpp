#include "seriouspuck/xs_settings.hpp"

#include <cstring>

#include "check.hpp"

using namespace seriouspuck;

namespace
{

void test_defaults_match_previous_gyro()
{
	const MapperConfig m = XsSettings::defaults().mapper();
	CHECK(m.gyro_mode == GyroMode::Off);
	CHECK(m.gyro_horizontal == GyroAxis::Yaw);
	CHECK(m.gyro_full_scale_dps == 360.0f);
	CHECK(m.gyro_curve > 0.69f && m.gyro_curve < 0.71f);
	CHECK(m.gyro_deadzone_offset > 0.19f && m.gyro_deadzone_offset < 0.21f);
	CHECK(m.gyro_smoothing > 0.36f && m.gyro_smoothing < 0.38f);
	CHECK(m.left_pad == PadUse::Off && m.right_pad == PadUse::Off);
	CHECK(!m.gyro_invert_x && !m.gyro_invert_y);
	CHECK_EQ(m.paddle_l4, 0u);
	CHECK(!XsSettings::defaults().rumble_to_pad());
	CHECK_EQ(m.qam, (uint32_t)XboxShare);
	CHECK(!m.swap_ab_xy);
	CHECK_EQ(XsSettings::defaults().v[XsPadHaptics], 1);
	CHECK_EQ(XsSettings::defaults().v[XsLedBright], 0);
	CHECK_EQ(XsSettings::defaults().v[XsSteamRumble], 1);
	CHECK(m.pad_mouse_div == 64.0f);
	CHECK(m.pad_mouse_friction > 0.93f && m.pad_mouse_friction < 0.95f);
	CHECK(m.pad_mouse_deadzone_offset > 0.19f &&
	      m.pad_mouse_deadzone_offset < 0.21f);
}

void test_set_clamps_and_rejects()
{
	XsSettings s = XsSettings::defaults();
	CHECK(s.set(XsGyroSensitivity, 0));
	CHECK_EQ(s.v[XsGyroSensitivity], 1);
	CHECK(s.set(XsGyroMode, 9));
	CHECK_EQ(s.v[XsGyroMode], 7);
	CHECK(s.set(XsPaddleL4, ActCount)); // not a button
	CHECK_EQ(s.v[XsPaddleL4], ActRT);
	CHECK(s.set(XsLedBright, 200));
	CHECK_EQ(s.v[XsLedBright], 100);
	CHECK(!s.set(XsFieldCount, 1));

	std::memset(s.v, 0xFF, sizeof(s.v));
	s.sanitize();
	CHECK_EQ(s.v[XsGyroCurve], 200);
	CHECK_EQ(s.v[XsRumbleToPad], 1);
	CHECK_EQ(s.v[XsPaddleR5], ActRT);
}

void test_new_fields_default_to_no_change()
{
	const MapperConfig m = XsSettings::defaults().mapper();
	CHECK_EQ(m.left_pad_click | m.right_pad_click, 0u);
	CHECK(!m.left_pad_zones);
	CHECK_EQ(m.gyro_button, 0u);
	CHECK(m.left_stick.curve == 1.0f && m.right_stick.deadzone == 0.0f);
	CHECK_EQ(m.left_trigger.start, 0);
	CHECK_EQ(m.left_trigger.full, 0xffff);
	CHECK(m.profile_chord);
	CHECK_EQ(XsSettings::defaults().v[XsBattery], 0);

	XsSettings s = XsSettings::defaults();
	s.set(XsGyroButton, 99);
	CHECK_EQ(s.mapper().gyro_button, (uint32_t)RPadClick);
	for (uint32_t to : m.remap)
		CHECK_EQ(to, 0u);
	s.set(XsRemapFirst + RemapLT, ActShare);
	s.set(XsRemapFirst + RemapRT, 200);
	CHECK_EQ(s.mapper().remap[RemapLT], (uint32_t)XboxShare);
	CHECK_EQ(s.mapper().remap[RemapRT], kRemapNothing);
	s.set(XsZoneLeft, ActRT);
	CHECK_EQ(s.mapper().left_pad_zone[3], (uint32_t)XboxRT);
	s.set(XsRightTriggerFull, 0);
	CHECK_EQ(s.v[XsRightTriggerFull], 5);
}

void test_rebinding()
{
	XsSettings s = XsSettings::defaults();
	s.set(XsPaddleR5, ActDpadDown);
	s.set(XsPadSticks, 1);
	s.set(XsGyroInvert, 2);

	const MapperConfig m = s.mapper();
	CHECK_EQ(m.paddle_r5, (uint32_t)XboxDpadDown);
	CHECK(m.left_pad == PadUse::LeftStick && m.right_pad == PadUse::Off);
	s.set(XsPadSticks, XsLeftPadRightStick | XsRightPadLeftStick);
	CHECK(s.mapper().left_pad == PadUse::RightStick);
	CHECK(s.mapper().right_pad == PadUse::LeftStick);
	s.set(XsPadSticks, XsRightPadMouseStick | XsRightPadRightStick);
	CHECK(s.mapper().right_pad == PadUse::MouseStick);
	s.set(XsPadSticks, XsLeftPadDpad4);
	CHECK(s.mapper().left_pad == PadUse::Dpad4);
	s.set(XsPaddleL5, ActLT);
	s.set(XsQam, ActGuide);
	CHECK_EQ(s.mapper().qam, (uint32_t)XboxGuide);
	s.set(XsPadSticks, 4);
	s.set(XsSwapAbXy, 1);
	CHECK_EQ(s.mapper().paddle_l5, (uint32_t)XboxLT);
	CHECK(s.mapper().left_pad == PadUse::Dpad8 && s.mapper().swap_ab_xy);
	CHECK(!m.gyro_invert_x && m.gyro_invert_y);
}

} // namespace

int main()
{
	test_defaults_match_previous_gyro();
	test_set_clamps_and_rejects();
	test_new_fields_default_to_no_change();
	test_rebinding();
	return test_result("xs_settings_test");
}
