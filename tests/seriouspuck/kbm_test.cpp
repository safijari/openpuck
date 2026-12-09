#include "seriouspuck/kbm.hpp"

#include "check.hpp"

using namespace seriouspuck;

namespace
{

KeyboardReport keys(std::initializer_list<uint8_t> held, uint8_t modifiers = 0)
{
	KeyboardReport r;
	r.modifiers = modifiers;
	int i = 0;
	for (uint8_t k : held)
		r.keys[i++] = k;
	return r;
}

MouseReport move(int dx, int dy, uint8_t buttons = 0)
{
	MouseReport m;
	m.dx = static_cast<int16_t>(dx);
	m.dy = static_cast<int16_t>(dy);
	m.buttons = buttons;
	return m;
}

void test_keys_press_buttons_and_stick()
{
	KeyboardMouse kbm;
	uint32_t t = 0;
	kbm.keyboard(keys({ hid::Space, hid::W, hid::D }));
	XboxState s = kbm.update(t);
	CHECK(s.buttons & XboxA);
	CHECK_EQ(s.lx, 32767);
	CHECK_EQ(s.ly, 32767);
	CHECK(kbm.active());

	kbm.keyboard(keys({}));
	s = kbm.update(t += 4000);
	CHECK_EQ(s.buttons, 0u);
	CHECK_EQ(s.lx, 0);
	CHECK_EQ(s.ly, 0);
	CHECK(!kbm.active());
}

void test_modifier_key()
{
	KeyboardMouse kbm;
	kbm.keyboard(keys({}, 0x02)); // left shift
	CHECK(kbm.update(0).buttons & XboxL3);
}

void test_opposite_keys_cancel()
{
	KeyboardMouse kbm;
	kbm.keyboard(keys({ hid::A, hid::D }));
	const XboxState s = kbm.update(0);
	CHECK_EQ(s.lx, 0);
}

void test_mouse_moves_right_stick_and_returns()
{
	KeyboardMouse kbm;
	uint32_t t = 0;
	kbm.update(t);
	for (int i = 0; i < 25; i++) {
		// 10 counts/ms: full deflection at sensitivity 50
		kbm.mouse(move(40, 0));
		t += 4000;
		kbm.update(t);
	}
	XboxState s = kbm.update(t);
	CHECK(s.rx > 30000);
	CHECK_EQ(s.lx, 0);
	CHECK(kbm.active());

	// Mouse stops: the stick goes back to the centre.
	for (int i = 0; i < 60; i++)
		s = kbm.update(t += 4000);
	CHECK_EQ(s.rx, 0);
	CHECK_EQ(s.ry, 0);
}

void test_mouse_up_is_stick_up()
{
	KeyboardMouse kbm;
	uint32_t t = 0;
	kbm.update(t);
	XboxState s;
	for (int i = 0; i < 10; i++) {
		kbm.mouse(move(0, -20));
		s = kbm.update(t += 4000);
	}
	CHECK(s.ry > 0);
}

void test_slow_mouse_crosses_deadzone()
{
	KeyboardMouse kbm;
	uint32_t t = 0;
	kbm.update(t);
	XboxState s;
	for (int i = 0; i < 30; i++) {
		kbm.mouse(move(1, 0)); // 0.25 counts/ms
		s = kbm.update(t += 4000);
	}
	CHECK(s.rx >= static_cast<int16_t>(0.2f * 32767));
}

void test_mouse_buttons_and_menu_mode()
{
	KeyboardMouse kbm;
	uint32_t t = 0;
	kbm.mouse(move(0, 0, 0x01)); // left click
	XboxState s = kbm.update(t);
	CHECK_EQ(s.rt, 0xFFFF);
	CHECK_EQ(s.buttons, 0u);

	kbm.keyboard(keys({ hid::Backspace }));
	kbm.keyboard(keys({}));
	CHECK(kbm.menu_mode());
	s = kbm.update(t += 4000);
	CHECK(s.buttons & XboxA);
	CHECK_EQ(s.rt, 0);

	// In menu mode the mouse moves the left stick.
	kbm.mouse(move(0, 0, 0));
	for (int i = 0; i < 10; i++) {
		kbm.mouse(move(40, 0));
		s = kbm.update(t += 4000);
	}
	CHECK(s.lx > 20000);
	CHECK_EQ(s.rx, 0);

	// Holding the toggle key does not flip the mode again.
	kbm.keyboard(keys({ hid::Backspace }));
	kbm.keyboard(keys({ hid::Backspace }));
	CHECK(!kbm.menu_mode());
	kbm.keyboard(keys({}));
	CHECK(!kbm.menu_mode());
}

void test_lost_devices_release_everything()
{
	KeyboardMouse kbm;
	kbm.keyboard(keys({ hid::Space }));
	kbm.mouse(move(100, 0, 0x02));
	kbm.keyboard_lost();
	kbm.mouse_lost();
	const XboxState s = kbm.update(10000);
	CHECK_EQ(s.buttons, 0u);
	CHECK_EQ(s.lt, 0);
	CHECK_EQ(s.rx, 0);
}

void test_combine()
{
	XboxState a, b;
	a.buttons = XboxA;
	b.buttons = XboxB;
	a.rx = 30000;
	b.rx = 10000;
	a.lt = 100;
	b.lt = 200;
	const XboxState c = combine(a, b);
	CHECK_EQ(c.buttons, XboxA | XboxB);
	CHECK_EQ(c.rx, 32767);
	CHECK_EQ(c.lt, 200);
}

} // namespace

int main()
{
	test_keys_press_buttons_and_stick();
	test_modifier_key();
	test_opposite_keys_cancel();
	test_mouse_moves_right_stick_and_returns();
	test_mouse_up_is_stick_up();
	test_slow_mouse_crosses_deadzone();
	test_mouse_buttons_and_menu_mode();
	test_lost_devices_release_everything();
	test_combine();
	return test_result("kbm_test");
}
