#include "seriouspuck/xs_settings.hpp"

#include <cstring>

#include "check.hpp"

using namespace seriouspuck;

namespace
{

// The binding a configuration gives to `key`, or None.
Binding find(const KbmConfig &c, uint8_t key)
{
	for (int i = 0; i < c.key_count; i++)
		if (c.keys[i].key == key)
			return c.keys[i].binding;
	return {};
}

bool same(const Binding &a, const Binding &b)
{
	return a.target == b.target && a.button == b.button;
}

void test_defaults_match_built_in_layout()
{
	const KbmConfig want = KbmConfig::defaults();
	const KbmConfig got = XsSettings::defaults().kbm();
	CHECK_EQ(got.key_count, want.key_count);
	for (int i = 0; i < want.key_count; i++)
		CHECK(same(find(got, want.keys[i].key), want.keys[i].binding));
	for (int i = 0; i < 5; i++)
		CHECK(same(got.mouse[i], want.mouse[i]));
	for (int i = 0; i < 2; i++)
		CHECK(same(got.menu_mouse[i], want.menu_mouse[i]));
	CHECK_EQ(got.mouse_sensitivity, want.mouse_sensitivity);
	CHECK_EQ(got.mouse_curve, want.mouse_curve);
	CHECK_EQ(got.mouse_deadzone, want.mouse_deadzone);
	CHECK_EQ(got.mouse_smoothing, want.mouse_smoothing);
}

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
	CHECK(s.set(XsPaddleL4, ActMenuToggle)); // not a button
	CHECK_EQ(s.v[XsPaddleL4], ActGuide);
	CHECK(!s.set(XsFieldCount, 1));

	std::memset(s.v, 0xFF, sizeof(s.v));
	s.sanitize();
	CHECK_EQ(s.v[XsGyroCurve], 200);
	CHECK_EQ(s.v[XsMouseFirst], ActCount - 1);
	CHECK_EQ(s.v[XsKeyFirst], 0xE7);
}

void test_rebinding()
{
	XsSettings s = XsSettings::defaults();
	s.set(xs_key_field(ActA), hid::Enter); // A on Enter
	s.set(xs_key_field(ActLT), hid::LeftCtrl); // LT on Ctrl
	s.set(xs_key_field(ActGuide), 0); // no Guide key
	s.set(XsMouseFirst + 3, ActY); // mouse back = Y
	s.set(XsPaddleR5, ActDpadDown);
	s.set(XsPadSticks, 1);
	s.set(XsGyroInvert, 2);

	const KbmConfig k = s.kbm();
	CHECK(same(find(k, hid::Enter), { KeyTarget::Button, XboxA }));
	CHECK(same(find(k, hid::Space), {}));
	CHECK(same(find(k, hid::LeftCtrl), { KeyTarget::LeftTrigger, 0 }));
	CHECK(same(find(k, hid::Grave), {}));
	CHECK(same(k.mouse[3], { KeyTarget::Button, XboxY }));

	const MapperConfig m = s.mapper();
	CHECK_EQ(m.paddle_r5, (uint32_t)XboxDpadDown);
	CHECK(m.left_pad_stick && !m.right_pad_stick);
	CHECK(!m.gyro_invert_x && m.gyro_invert_y);
}

} // namespace

int main()
{
	test_defaults_match_built_in_layout();
	test_defaults_match_previous_gyro();
	test_set_clamps_and_rejects();
	test_rebinding();
	return test_result("xs_settings_test");
}
