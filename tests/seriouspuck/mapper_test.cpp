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
	CHECK(aim_held(cfg, L4, 0, 0));
	CHECK(!aim_held(cfg, R4, 0, 0));
}

void test_remapped_buttons()
{
	MapperConfig cfg;
	cfg.swap_ab_xy = true;
	cfg.remap[RemapA] = XboxLB;
	cfg.remap[RemapGuide] = kRemapNothing;
	cfg.remap[RemapDpadUp] = XboxLT;
	Mapper m(cfg);
	Input in;
	in.buttons = A | B | Guide;
	m.push(in, 0);
	// A gives up its own function, B is still swapped, Guide is off
	CHECK_EQ(m.map(0).buttons, XboxLB | XboxA);
	in.buttons = DpadUp;
	m.push(in, 0);
	CHECK_EQ(m.map(0).buttons, 0u);
	CHECK_EQ(m.map(0).lt, 0xffff);
}

void test_remapped_triggers()
{
	MapperConfig cfg;
	cfg.remap[RemapLT] = XboxRT;
	cfg.remap[RemapRT] = XboxLT;
	Mapper m(cfg);
	Input in;
	in.lt = 1000;
	in.rt = 30000;
	m.push(in, 0);
	CHECK_EQ(m.map(0).lt, 30000);
	CHECK_EQ(m.map(0).rt, 1000);
	CHECK(aim_held(cfg, 0, 0, 30000));
	CHECK(!aim_held(cfg, 0, 30000, 0));

	cfg.remap[RemapLT] = XboxA;
	cfg.remap[RemapRT] = kRemapNothing;
	m = Mapper(cfg);
	const auto pull = [&](uint16_t lt) {
		in.lt = lt;
		m.push(in, 0);
		CHECK_EQ(m.map(0).lt, 0);
		CHECK_EQ(m.map(0).rt, 0);
		return m.map(0).buttons;
	};
	CHECK_EQ(pull(0x3800), 0u);
	CHECK_EQ(pull(0x4800), (uint32_t)XboxA);
	CHECK_EQ(pull(0x3800), (uint32_t)XboxA);
	CHECK_EQ(pull(0x2000), 0u);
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
	cfg.pad_mouse_div = 10.24f; // no glide: 75 mm/s * 2048 / 102.4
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

	// Half the full speed, 1500 px/s: 20 % offset + half of the remaining 80 %.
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
	// What the stick was too slow for follows within 150 ms.
	swipe(m, in, 0, 45, &t);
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

void test_pad_mouse_glide()
{
	MapperConfig cfg;
	cfg.right_pad = PadUse::MouseStick;
	cfg.pad_mouse_div = 200;
	cfg.pad_mouse_friction = 0.94f;
	cfg.pad_mouse_deadzone_offset = 0;
	Mapper m(cfg);
	uint32_t t = 0;
	Input in;
	in.buttons = RPadTouch;
	in.rpad_x = -20000;
	swipe(m, in, 0, 10, &t);
	swipe(m, in, 120, 100, &t);
	const int moving = m.map(t).rx;
	in.buttons = 0;
	swipe(m, in, 0, 1, &t);
	CHECK(std::abs(m.map(t).rx - 0.94f * moving) < 200);
	swipe(m, in, 0, 15, &t); // 0.94^16 = 0.37
	CHECK(std::abs(m.map(t).rx - 0.37f * moving) < 300);
	swipe(m, in, 0, 60, &t); // it ends
	CHECK_EQ(m.map(t).rx, 0);

	// A touch stops it.
	in.buttons = RPadTouch;
	in.rpad_x = -20000;
	swipe(m, in, 0, 10, &t);
	swipe(m, in, 120, 40, &t);
	in.buttons = 0;
	swipe(m, in, 0, 5, &t);
	CHECK(m.map(t).rx > 0);
	in.buttons = RPadTouch;
	swipe(m, in, 0, 1, &t);
	CHECK_EQ(m.map(t).rx, 0);

	// A finger that came to rest leaves nothing to glide.
	swipe(m, in, 120, 20, &t);
	swipe(m, in, 0, 80, &t);
	CHECK_EQ(m.map(t).rx, 0);
	in.buttons = 0;
	swipe(m, in, 0, 1, &t);
	CHECK_EQ(m.map(t).rx, 0);
}

// The camera turns as far as the trackpad mouse would move the cursor. The
// reference is the loop of rfLizard().
void test_pad_mouse_is_the_trackpad_mouse()
{
	for (const float mm_s : { 20.0f, 100.0f, 250.0f }) {
		MapperConfig cfg;
		cfg.right_pad = PadUse::MouseStick;
		cfg.pad_mouse_div = 153;
		cfg.pad_mouse_friction = 0.94f;
		cfg.pad_mouse_deadzone_offset = 0;
		Mapper m(cfg);
		uint32_t t = 0;
		Input in;
		in.buttons = RPadTouch;
		in.rpad_x = -30000;
		swipe(m, in, 0, 10, &t);
		float turned = 0, cursor = 0, v = 0;
		for (int i = 0; i < 300; i++) {
			const int16_t before = in.rpad_x;
			if (i == 20)
				in.buttons = 0;
			swipe(m, in, i < 20 ? mm_s : 0, 1, &t);
			turned += m.map(t).rx / 32767.0f * 3000 * 0.004f;
			v += in.rpad_x - before;
			cursor += v / (153 * 10);
			v *= 0.94f;
		}
		// The noise radius takes 260 counts, the end of the glide a bit.
		CHECK(turned < cursor);
		CHECK(turned > cursor - 260 / 0.06f / 1530 - 8);
	}
}

// Pushes `buttons` for `ms` and returns every Xbox button seen meanwhile.
uint32_t hold(Mapper &m, uint32_t buttons, int ms, uint32_t *t)
{
	Input in;
	uint32_t seen = 0;
	in.buttons = buttons;
	for (int i = 0; i < ms; i += 4) {
		*t += 4000;
		in.timestamp_us = *t;
		m.push(in, *t);
		seen |= m.map(*t).buttons;
	}
	return seen;
}

void test_profile_chord()
{
	MapperConfig cfg;
	cfg.qam = XboxShare;
	cfg.profile_chord = true;
	Mapper m(cfg);
	uint32_t t = 0;
	hold(m, 0, 20, &t);
	CHECK_EQ(m.take_profile_request(), -1);

	// The chord reaches the console neither as Share nor as D-pad.
	CHECK_EQ(hold(m, QAM, 100, &t), 0u);
	CHECK_EQ(hold(m, QAM | DpadRight, 600, &t), 0u);
	CHECK_EQ(m.take_profile_request(), 1);
	CHECK_EQ(m.take_profile_request(), -1);
	CHECK_EQ(hold(m, QAM, 40, &t), 0u);
	CHECK_EQ(hold(m, QAM | DpadLeft, 40, &t), 0u);
	CHECK_EQ(m.take_profile_request(), 3);
	CHECK_EQ(hold(m, DpadLeft, 40, &t), 0u); // still held from the chord
	CHECK_EQ(hold(m, 0, 200, &t), 0u);
	CHECK_EQ(hold(m, DpadLeft, 40, &t), (uint32_t)XboxDpadLeft);

	// A tap is sent on release, a long press while it lasts.
	hold(m, 0, 20, &t);
	CHECK_EQ(hold(m, QAM, 100, &t), 0u);
	CHECK_EQ(hold(m, 0, 60, &t), (uint32_t)XboxShare);
	hold(m, 0, 100, &t);
	CHECK_EQ(m.map(t).buttons, 0u);
	hold(m, QAM, 500, &t);
	CHECK_EQ(m.map(t).buttons, (uint32_t)XboxShare);
	CHECK(hold(m, QAM | DpadUp, 20, &t) & XboxDpadUp);
	CHECK_EQ(m.take_profile_request(), -1);
	hold(m, 0, 4, &t);
	CHECK_EQ(m.map(t).buttons, 0u);

	// Without the chord nothing is held back.
	cfg.profile_chord = false;
	Mapper off(cfg);
	hold(off, 0, 8, &t);
	hold(off, QAM | DpadUp, 4, &t);
	CHECK_EQ(off.map(t).buttons, XboxShare | XboxDpadUp);
	CHECK_EQ(off.take_profile_request(), -1);
}

void test_pad_clicks()
{
	MapperConfig cfg;
	cfg.right_pad = PadUse::Off;
	cfg.left_pad = PadUse::Off;
	cfg.right_pad_click = XboxR3;
	cfg.left_pad_click = XboxL3;
	Mapper m(cfg);
	uint32_t t = 0;
	hold(m, 0, 8, &t);
	hold(m, RPadClick | LPadClick, 4, &t);
	CHECK_EQ(m.map(t).buttons, XboxR3 | XboxL3);

	cfg.left_pad_zones = true;
	cfg.left_pad_zone[0] = XboxA;
	cfg.left_pad_zone[1] = XboxB;
	cfg.left_pad_zone[2] = XboxX;
	cfg.left_pad_zone[3] = XboxLT;
	m.set_config(cfg);
	const auto press = [&](int16_t x, int16_t y) {
		hold(m, 0, 4, &t);
		Input in;
		in.buttons = LPadClick | LPadTouch;
		in.lpad_x = x;
		in.lpad_y = y;
		t += 4000;
		in.timestamp_us = t;
		m.push(in, t);
		return m.map(t);
	};
	CHECK_EQ(press(100, 20000).buttons, (uint32_t)XboxA);
	CHECK_EQ(press(20000, -100).buttons, (uint32_t)XboxB);
	CHECK_EQ(press(0, -32768).buttons, (uint32_t)XboxX);
	const XboxState lt = press(-32768, 0);
	CHECK_EQ(lt.buttons, 0u);
	CHECK_EQ(lt.lt, 0xffff);
	// Sliding to another zone while pressed does not change the button.
	press(100, 20000);
	Input in;
	in.buttons = LPadClick | LPadTouch;
	in.lpad_x = 30000;
	t += 4000;
	in.timestamp_us = t;
	m.push(in, t);
	CHECK_EQ(m.map(t).buttons, (uint32_t)XboxA);
}

void test_gyro_button()
{
	const auto turning = static_cast<int16_t>(180 * kCpd);
	const auto run = [&](GyroMode mode, GyroButtonMode button,
			     std::initializer_list<uint32_t> steps) {
		MapperConfig cfg = linear_gyro(mode);
		cfg.gyro_button = L4;
		cfg.gyro_button_mode = button;
		cfg.paddle_l4 = XboxA;
		Mapper m(cfg);
		Input in;
		uint32_t t = 0, active = 0;
		feed(m, in, 150, &t);
		in.gyro_z = turning;
		for (const uint32_t buttons : steps) {
			in.buttons = buttons;
			feed(m, in, 3, &t);
			const XboxState s = m.map(t - 4000);
			CHECK_EQ(s.buttons, 0u); // reserved: no A
			active = active << 1 | (s.rx != 0);
		}
		return active;
	};
	CHECK_EQ(run(GyroMode::Off, GyroButtonMode::Enable, { 0, L4, 0 }), 2u);
	CHECK_EQ(run(GyroMode::Always, GyroButtonMode::Pause, { 0, L4, 0 }),
		 5u);
	CHECK_EQ(run(GyroMode::Off, GyroButtonMode::Toggle,
		     { 0, L4, 0, L4, 0 }),
		 6u << 1);
	CHECK_EQ(run(GyroMode::Always, GyroButtonMode::Toggle,
		     { 0, L4, 0, L4, 0 }),
		 19u);
}

void test_stick_and_trigger_shape()
{
	MapperConfig cfg;
	cfg.left_stick = { 0.2f, 1.0f };
	cfg.right_stick = { 0.0f, 2.0f };
	cfg.left_trigger = { 0x2000, 0x4000 };
	cfg.right_trigger = { 0x4000, 0x1000 }; // full below start: a switch
	Mapper m(cfg);
	Input in;
	const auto at = [&](int16_t x, uint16_t trigger) {
		in.lx = in.rx = x;
		in.lt = in.rt = trigger;
		m.push(in, 0);
		return m.map(0);
	};
	CHECK_EQ(at(6000, 0x2000).lx, 0);
	CHECK_EQ(m.map(0).lt, 0);
	const XboxState half = at(19660, 0x3000); // 60 percent
	CHECK(half.lx > 16300 && half.lx < 16450);
	CHECK(half.rx > 11700 && half.rx < 11850);
	CHECK(half.lt > 0x7f00 && half.lt < 0x8100);
	CHECK_EQ(half.rt, 0);
	const XboxState full = at(32767, 0x4001);
	CHECK_EQ(full.lx, 32767);
	CHECK_EQ(full.rx, 32767);
	CHECK_EQ(full.lt, 0xffff);
	CHECK_EQ(full.rt, 0xffff);
	CHECK_EQ(at(-32768, 0).lx, -32768);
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

	// 90 dps nose up (pitch = gx) -> stick a quarter up.
	in.gyro_z = 100;
	in.gyro_x = static_cast<int16_t>(-40 + 90 * kCpd);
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
	test_remapped_buttons();
	test_remapped_triggers();
	test_face_swap_leaves_paddles();
	test_left_pad_as_dpad();
	test_trigger_click();
	test_touchpad_as_stick();
	test_pad_mouse_stick();
	test_pad_mouse_glide();
	test_pad_mouse_is_the_trackpad_mouse();
	test_profile_chord();
	test_pad_clicks();
	test_gyro_button();
	test_stick_and_trigger_shape();
	test_gyro_needs_calibration_first();
	test_gyro_turns_with_the_controller();
	test_gyro_invert_and_roll();
	test_gyro_modes();
	test_gyro_deadzone_offset_and_curve();
	test_smoothing_scales_with_frame_interval();
	return test_result("mapper_test");
}
