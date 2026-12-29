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

void test_remapped_triggers_and_qam()
{
	MapperConfig cfg = {};
	cfg.gyro_mode = GyroMode::AimTrigger;
	cfg.paddle_l4 = XboxLT;
	cfg.paddle_r4 = XboxRT;
	cfg.qam = XboxShare;
	Mapper m(cfg);
	Input in;
	in.lt = 1000;
	in.buttons = L4 | R4 | QAM;
	m.push(in, 0);
	const XboxState s = m.map(0);
	CHECK_EQ(s.lt, 0xffff);
	CHECK_EQ(s.rt, 0xffff);
	// the virtual trigger bits stay out of the button mask
	CHECK_EQ(s.buttons, (uint32_t)XboxShare);
	// a paddle on LT aims like the trigger does
	CHECK(aim_held(cfg, L4, 0));
	CHECK(!aim_held(cfg, R4, 0));
}

void test_face_swap_leaves_paddles()
{
	MapperConfig cfg;
	cfg.swap_ab_xy = true;
	cfg.paddle_l4 = XboxA;
	Mapper m(cfg);
	Input in;
	in.buttons = A | Y | LB;
	m.push(in, 0);
	CHECK_EQ(m.map(0).buttons, XboxB | XboxX | XboxLB);
	in.buttons = B | X;
	m.push(in, 0);
	CHECK_EQ(m.map(0).buttons, XboxA | XboxY);
	in.buttons = L4;
	m.push(in, 0);
	CHECK_EQ(m.map(0).buttons, (uint32_t)XboxA);
}

void test_left_pad_as_dpad()
{
	MapperConfig cfg;
	cfg.left_pad = PadUse::Dpad8;
	Mapper m(cfg);
	Input in;
	in.lx = 50;
	const auto at = [&](int16_t x, int16_t y, uint32_t buttons) {
		in.lpad_x = x;
		in.lpad_y = y;
		in.buttons = buttons;
		m.push(in, 0);
		return m.map(0);
	};
	CHECK_EQ(at(0, 30000, LPadTouch).buttons, (uint32_t)XboxDpadUp);
	CHECK_EQ(at(0, -32768, LPadTouch).buttons, (uint32_t)XboxDpadDown);
	CHECK_EQ(at(-30000, 5000, LPadTouch).buttons, (uint32_t)XboxDpadLeft);
	CHECK_EQ(at(20000, 20000, LPadTouch).buttons,
		 XboxDpadRight | XboxDpadUp);
	CHECK_EQ(at(3000, -3000, LPadTouch).buttons, 0u); // centre
	const XboxState released = at(30000, 0, 0);
	CHECK_EQ(released.buttons, 0u);
	// the physical stick keeps working, touched or not
	CHECK_EQ(released.lx, 50);
	CHECK_EQ(at(30000, 0, LPadTouch).lx, 50);

	// four-way: never two directions, not even on an exact diagonal
	cfg.left_pad = PadUse::Dpad4;
	m = Mapper(cfg);
	CHECK_EQ(at(20000, 19000, LPadTouch).buttons, (uint32_t)XboxDpadRight);
	CHECK_EQ(at(-19000, -20000, LPadTouch).buttons, (uint32_t)XboxDpadDown);
	CHECK_EQ(at(20000, 20000, LPadTouch).buttons, (uint32_t)XboxDpadUp);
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

	cfg = MapperConfig{};
	cfg.left_pad = PadUse::RightStick;
	cfg.right_pad = PadUse::Off;
	Mapper crossed(cfg);
	in.lpad_x = 7000;
	in.buttons = LPadTouch | RPadTouch;
	crossed.push(in, 0);
	s = crossed.map(0);
	CHECK_EQ(s.lx, 0);
	CHECK_EQ(s.rx, 7000);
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

// Slides a finger along x at `mm_s` for `frames` frames of 4 ms.
void swipe(Mapper &m, Input &in, float mm_s, int frames, uint32_t *t)
{
	for (int i = 0; i < frames; i++) {
		*t += 4000;
		in.rpad_x = (int16_t)(in.rpad_x + mm_s * 2048 * 0.004f);
		in.timestamp_us = *t;
		m.push(in, *t);
	}
}

void test_pad_mouse_stick()
{
	MapperConfig cfg;
	cfg.right_pad = PadUse::MouseStick;
	Mapper m(cfg);
	uint32_t t = 0;
	Input in;
	in.buttons = RPadTouch;
	in.rpad_x = -20000;
	in.rpad_y = 15000;
	// Position alone does nothing.
	swipe(m, in, 0, 20, &t);
	CHECK_EQ(m.map(t).rx, 0);
	CHECK_EQ(m.map(t).ry, 0);

	// Half the full speed: 20 % offset + half of the remaining 80 %.
	swipe(m, in, 75, 25, &t);
	const XboxState half = m.map(t);
	CHECK(half.rx > 0.57f * 32767 && half.rx < 0.63f * 32767);
	CHECK_EQ(half.ry, 0);

	// The finger rests: the camera stops within 60 ms.
	swipe(m, in, 0, 15, &t);
	CHECK_EQ(m.map(t).rx, 0);
	// Noise of a resting finger moves nothing.
	for (int i = 0; i < 50; i++) {
		in.rpad_x = (int16_t)(in.rpad_x + (i & 1 ? 200 : -200));
		swipe(m, in, 0, 1, &t);
		CHECK_EQ(m.map(t).rx, 0);
	}

	swipe(m, in, -400, 8, &t);
	CHECK(m.map(t).rx < -32000);
	in.buttons = 0;
	swipe(m, in, 0, 1, &t);
	CHECK_EQ(m.map(t).rx, 0);

	// Landing somewhere else is not a movement, nor is a gap in the link.
	in.buttons = RPadTouch;
	in.rpad_x = 30000;
	swipe(m, in, 0, 10, &t);
	CHECK_EQ(m.map(t).rx, 0);
	t += 100000;
	in.rpad_x = -30000;
	swipe(m, in, 0, 1, &t);
	CHECK_EQ(m.map(t).rx, 0);

	// It adds to the physical stick instead of replacing it.
	in.rx = 5000;
	swipe(m, in, 0, 1, &t);
	CHECK_EQ(m.map(t).rx, 5000);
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

	struct {
		GyroMode mode;
		bool left, right, both;
	} const grips[] = {
		{ GyroMode::AnyGrip, true, true, true },
		{ GyroMode::LeftGrip, true, false, true },
		{ GyroMode::RightGrip, false, true, true },
		{ GyroMode::BothGrips, false, false, true },
	};
	for (const auto &g : grips) {
		Mapper m(linear_gyro(g.mode));
		in = Input{};
		t = 0;
		feed(m, in, 150, &t);
		in.gyro_z = turning;
		const auto active = [&](uint32_t buttons) {
			in.buttons = buttons;
			feed(m, in, 1, &t);
			return m.map(t - 4000).rx != 0;
		};
		CHECK(!active(0));
		CHECK_EQ(active(LGripTouch), g.left);
		CHECK_EQ(active(RGripTouch), g.right);
		CHECK_EQ(active(LGripTouch | RGripTouch), g.both);
	}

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
	test_remapped_triggers_and_qam();
	test_face_swap_leaves_paddles();
	test_left_pad_as_dpad();
	test_trigger_click();
	test_touchpad_as_stick();
	test_pad_mouse_stick();
	test_gyro_needs_calibration_first();
	test_gyro_turns_with_the_controller();
	test_gyro_invert_and_roll();
	test_gyro_modes();
	test_gyro_deadzone_offset_and_curve();
	test_smoothing_scales_with_frame_interval();
	return test_result("mapper_test");
}
