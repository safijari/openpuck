#include "seriouspuck/mapper.hpp"

#include "check.hpp"

using namespace seriouspuck;

namespace
{

void test_stale_uses_receiver_clock()
{
	Mapper m;
	Input in;
	in.lx = 1000;
	in.timestamp_us = 5000000; // sender clock far from the receiver's
	m.push(in, 100);
	CHECK_EQ(m.map(100 + 10000).lx, 1000);
	CHECK(m.connected(100 + 30000));
	CHECK_EQ(m.map(100 + 30001).lx, 0);
	CHECK(!m.connected(100 + 30001));
}

void test_no_input_is_neutral()
{
	Mapper m;
	const XboxState s = m.map(123);
	CHECK_EQ(s.buttons, 0u);
	CHECK_EQ(s.lx, 0);
	CHECK_EQ(s.lt, 0);
}

void test_button_translation()
{
	CHECK_EQ(translate_buttons(A | Y | Menu | DpadLeft | Guide),
		 XboxA | XboxY | XboxMenu | XboxDpadLeft | XboxGuide);
	// Steam-only bits never leak into the Xbox mask.
	CHECK_EQ(translate_buttons(L4 | L5 | R4 | R5 | LPadTouch | RPadClick |
				   LGripTouch),
		 0u);
}

void test_paddles()
{
	MapperConfig cfg;
	cfg.paddle_l4 = XboxA;
	cfg.paddle_r5 = XboxX | XboxY;
	Mapper m(cfg);
	Input in;
	in.buttons = L4 | R5 | L5;
	m.push(in, 0);
	CHECK_EQ(m.map(0).buttons, XboxA | XboxX | XboxY);
}

void test_trigger_click()
{
	Mapper m;
	Input in;
	in.lt = 1000;
	in.rt = 2000;
	in.buttons = RTClick;
	m.push(in, 0);
	const XboxState s = m.map(0);
	CHECK_EQ(s.lt, 1000);
	CHECK_EQ(s.rt, 0xffff);
}

void test_touchpad_as_stick()
{
	MapperConfig cfg;
	cfg.right_pad_sensitivity = 2.0f;
	Mapper m(cfg);
	Input in;
	in.rx = 50;
	in.rpad_x = 20000;
	in.rpad_y = -100;
	in.buttons = RPadTouch;
	m.push(in, 0);
	XboxState s = m.map(0);
	CHECK_EQ(s.rx, 32767); // clamped
	CHECK_EQ(s.ry, -200);
	in.buttons = 0;
	m.push(in, 0);
	s = m.map(0);
	CHECK_EQ(s.rx, 50); // stick passes through when the pad is not touched
}

constexpr float kCpd = 16.384f; // default sensor counts per dps

// Feeds `frames` identical frames 4 ms apart starting at *t (sender and receiver clocks).
void feed(Mapper &m, Input in, int frames, uint32_t *t)
{
	for (int i = 0; i < frames; i++) {
		in.timestamp_us = *t;
		m.push(in, *t);
		*t += 4000;
	}
}

MapperConfig linear_gyro(GyroMode mode)
{
	MapperConfig cfg;
	cfg.gyro_mode = mode;
	cfg.gyro_smoothing = 1.0f;
	cfg.gyro_curve = 1.0f;
	cfg.gyro_deadzone_offset = 0.0f;
	cfg.gyro_full_scale_dps = 360.0f;
	return cfg;
}

void test_gyro_needs_calibration_first()
{
	Mapper m(linear_gyro(GyroMode::Always));
	Input in;
	uint32_t t = 0;
	// turning from the first frame on
	in.gyro_z = static_cast<int16_t>(180 * kCpd);
	feed(m, in, 50, &t);
	CHECK(!m.gyro_calibrated());
	CHECK_EQ(m.map(t - 4000).rx, 0);
}

void test_gyro_turns_with_the_controller()
{
	Mapper m(linear_gyro(GyroMode::Always));
	Input in;
	uint32_t t = 0;
	in.gyro_z = 100; // sensor offset while lying still
	in.gyro_x = -40;
	feed(m, in, 150, &t); // 0.6 s still
	CHECK(m.gyro_calibrated());
	CHECK_EQ(m.map(t - 4000).rx, 0);

	// 180 dps yaw to the left (right-hand rule about up) -> stick half left.
	in.gyro_z = static_cast<int16_t>(100 + 180 * kCpd);
	feed(m, in, 1, &t);
	XboxState s = m.map(t - 4000);
	CHECK(s.rx < -16000 && s.rx > -16800);
	CHECK_EQ(s.ry, 0);

	// 90 dps nose up (pitch = -gx) -> stick a quarter up.
	in.gyro_z = 100;
	in.gyro_x = static_cast<int16_t>(-40 - 90 * kCpd);
	feed(m, in, 1, &t);
	s = m.map(t - 4000);
	CHECK_EQ(s.rx, 0);
	CHECK(s.ry > 8000 && s.ry < 8400);

	// Below the noise threshold nothing moves.
	in.gyro_x = static_cast<int16_t>(-40 - 0.5f * kCpd);
	feed(m, in, 1, &t);
	CHECK_EQ(m.map(t - 4000).ry, 0);
}

void test_gyro_invert_and_roll()
{
	MapperConfig cfg = linear_gyro(GyroMode::Always);
	cfg.gyro_horizontal = GyroAxis::Roll;
	cfg.gyro_invert_x = true;
	Mapper m(cfg);
	Input in;
	uint32_t t = 0;
	feed(m, in, 150, &t);
	in.gyro_y = static_cast<int16_t>(180 * kCpd); // roll, inverted -> right
	feed(m, in, 1, &t);
	CHECK(m.map(t - 4000).rx > 16000);
}

void test_gyro_modes()
{
	Input in;
	uint32_t t = 0;
	const auto turning = static_cast<int16_t>(180 * kCpd);

	Mapper aim(linear_gyro(GyroMode::AimTrigger));
	feed(aim, in, 150, &t);
	in.gyro_z = turning;
	feed(aim, in, 1, &t);
	CHECK_EQ(aim.map(t - 4000).rx, 0); // not aiming
	in.lt = 0x8000;
	feed(aim, in, 1, &t);
	CHECK(aim.map(t - 4000).rx < 0);

	// RightPadTouch: the touch enables the gyro and the pad position no longer drives the stick.
	Mapper pad(linear_gyro(GyroMode::RightPadTouch));
	in = Input{};
	t = 0;
	feed(pad, in, 150, &t);
	in.gyro_z = turning;
	feed(pad, in, 1, &t);
	CHECK_EQ(pad.map(t - 4000).rx, 0);
	in.buttons = RPadTouch;
	in.rpad_x = 30000;
	feed(pad, in, 1, &t);
	const XboxState s = pad.map(t - 4000);
	CHECK(s.rx < -16000 && s.rx > -16800);

	Mapper off(linear_gyro(GyroMode::Off));
	in = Input{};
	t = 0;
	feed(off, in, 150, &t);
	in.gyro_z = turning;
	feed(off, in, 1, &t);
	CHECK_EQ(off.map(t - 4000).rx, 0);
}

void test_gyro_deadzone_offset_and_curve()
{
	MapperConfig cfg = linear_gyro(GyroMode::Always);
	cfg.gyro_deadzone_offset = 0.2f;
	Mapper m(cfg);
	Input in;
	uint32_t t = 0;
	feed(m, in, 150, &t);
	in.gyro_z = static_cast<int16_t>(-2 * kCpd); // slow turn right
	feed(m, in, 1, &t);
	const int16_t rx = m.map(t - 4000).rx;
	// lifted over the game's dead zone
	CHECK(rx > 0.2f * 32767 && rx < 0.21f * 32767);
}

void test_smoothing_scales_with_frame_interval()
{
	MapperConfig cfg = linear_gyro(GyroMode::Always);
	cfg.gyro_smoothing = 0.25f;
	Mapper a(cfg), b(cfg);
	Input in;
	uint32_t ta = 0, tb = 0;
	feed(a, in, 150, &ta);
	feed(b, in, 150, &tb);
	in.gyro_z = static_cast<int16_t>(-180 * kCpd);
	// Next frame after 4 ms vs after 8 ms: the longer gap must move further.
	in.timestamp_us = ta;
	a.push(in, ta);
	in.timestamp_us = tb + 4000;
	b.push(in, tb + 4000);
	CHECK(b.map(tb + 4000).rx > a.map(ta).rx);
	CHECK(a.map(ta).rx > 0);
}

} // namespace

int main()
{
	test_stale_uses_receiver_clock();
	test_no_input_is_neutral();
	test_button_translation();
	test_paddles();
	test_trigger_click();
	test_touchpad_as_stick();
	test_gyro_needs_calibration_first();
	test_gyro_turns_with_the_controller();
	test_gyro_invert_and_roll();
	test_gyro_modes();
	test_gyro_deadzone_offset_and_curve();
	test_smoothing_scales_with_frame_interval();
	return test_result("mapper_test");
}
