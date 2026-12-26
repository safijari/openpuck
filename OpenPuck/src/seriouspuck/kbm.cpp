// On Arduino only in the SeriousPuck XS build (make xs-nrf, C++17).
#if !defined(ARDUINO) || SERIOUSPUCK
#include "kbm.hpp"

#include <algorithm>
#include <cmath>

namespace seriouspuck
{
namespace
{

constexpr float kAxisMax = 32767.0f;
constexpr uint32_t kStickPeriodUs = 4000;

KeyBinding key(uint8_t usage, KeyTarget target, uint32_t button = 0)
{
	return KeyBinding{ usage, Binding{ target, button } };
}

KeyBinding button(uint8_t usage, uint32_t xbox)
{
	return key(usage, KeyTarget::Button, xbox);
}

} // namespace

KbmConfig KbmConfig::defaults()
{
	KbmConfig c;
	const KeyBinding keys[] = {
		key(hid::W, KeyTarget::LeftUp),
		key(hid::S, KeyTarget::LeftDown),
		key(hid::A, KeyTarget::LeftLeft),
		key(hid::D, KeyTarget::LeftRight),
		button(hid::Space, XboxA),
		button(hid::C, XboxB),
		button(hid::E, XboxX),
		button(hid::N1, XboxY),
		button(hid::Q, XboxLB),
		button(hid::T, XboxRB),
		button(hid::LeftShift, XboxL3),
		button(hid::X, XboxR3),
		button(hid::G, XboxDpadUp),
		button(hid::B, XboxDpadDown),
		button(hid::N3, XboxDpadLeft),
		button(hid::F, XboxDpadRight),
		button(hid::Tab, XboxView),
		button(hid::Esc, XboxMenu),
		button(hid::Grave, XboxGuide),
		key(hid::Backspace, KeyTarget::MenuToggle),
	};
	for (const auto &k : keys)
		c.keys[c.key_count++] = k;
	c.mouse[0] = { KeyTarget::RightTrigger, 0 }; // left: fire
	c.mouse[1] = { KeyTarget::LeftTrigger, 0 }; // right: aim
	c.mouse[2] = { KeyTarget::Button, XboxRB }; // middle: ping
	c.menu_mouse[0] = { KeyTarget::Button, XboxA };
	c.menu_mouse[1] = { KeyTarget::Button, XboxX };
	return c;
}

void KeyboardMouse::set_config(const KbmConfig &config)
{
	config_ = config;
	config_.key_count =
		std::min<uint8_t>(config_.key_count, kMaxKeyBindings);
	curve_exp_ = std::clamp<int>(config_.mouse_curve, 20, 200) / 100.0f;
	alpha_ = 1.0f -
		 0.9f * std::min<int>(config_.mouse_smoothing, 100) / 100.0f;
}

void KeyboardMouse::keyboard(const KeyboardReport &report)
{
	for (int i = 0; i < 6; i++)
		keys_[i] = report.keys[i];
	for (int i = 0; i < 8; i++) {
		keys_[6 + i] = (report.modifiers & (1u << i)) ?
				       static_cast<uint8_t>(0xE0 + i) :
				       0;
	}

	bool toggle_held = false;
	for (int k = 0; k < config_.key_count; k++) {
		if (config_.keys[k].binding.target != KeyTarget::MenuToggle)
			continue;
		for (uint8_t held : keys_) {
			if (held != 0 && held == config_.keys[k].key)
				toggle_held = true;
		}
	}
	if (toggle_held && !menu_key_held_) {
		// Switch sticks: drop the mouse velocity so nothing keeps moving on either stick.
		menu_mode_ = !menu_mode_;
		acc_x_ = acc_y_ = vel_x_ = vel_y_ = stick_x_ = stick_y_ = 0;
	}
	menu_key_held_ = toggle_held;
}

void KeyboardMouse::mouse(const MouseReport &report)
{
	mouse_buttons_ = report.buttons;
	acc_x_ += report.dx;
	acc_y_ += report.dy;
}

void KeyboardMouse::keyboard_lost()
{
	for (auto &k : keys_)
		k = 0;
	menu_key_held_ = false;
}

void KeyboardMouse::mouse_lost()
{
	mouse_buttons_ = 0;
	acc_x_ = acc_y_ = vel_x_ = vel_y_ = stick_x_ = stick_y_ = 0;
}

void KeyboardMouse::update_mouse_stick(uint32_t now_us)
{
	if (!have_update_) {
		have_update_ = true;
		last_update_us_ = now_us;
		return;
	}
	const uint32_t elapsed_us = now_us - last_update_us_;
	if (elapsed_us < kStickPeriodUs)
		return;
	last_update_us_ = now_us;

	const float elapsed_ms = elapsed_us / 1000.0f;
	const float sample_x = acc_x_ / elapsed_ms;
	const float sample_y = acc_y_ / elapsed_ms;
	acc_x_ = acc_y_ = 0;

	// Smoothing per nominal 4 ms step, scaled to the real interval so a late update does not
	// change the response.
	const float alpha =
		1.0f - std::pow(1.0f - alpha_, elapsed_us / 4000.0f);
	vel_x_ += alpha * (sample_x - vel_x_);
	vel_y_ += alpha * (sample_y - vel_y_);

	// Full deflection at 500/sensitivity counts per ms: 10 counts/ms at 50, a fast flick for an
	// 800-1600 DPI mouse.
	const float full = 500.0f / std::max<int>(config_.mouse_sensitivity, 1);
	const float magnitude = std::sqrt(vel_x_ * vel_x_ + vel_y_ * vel_y_);
	stick_x_ = stick_y_ = 0;
	if (magnitude > 0.03f) {
		const float curved =
			std::pow(std::min(1.0f, magnitude / full), curve_exp_);
		const float dead =
			std::min<int>(config_.mouse_deadzone, 60) / 100.0f;
		const float shaped = dead + (1.0f - dead) * curved;
		stick_x_ = vel_x_ / magnitude * shaped;
		stick_y_ = vel_y_ / magnitude * shaped;
	}
}

void KeyboardMouse::apply(const Binding &b, XboxState &out, int &lx,
			  int &ly) const
{
	switch (b.target) {
	case KeyTarget::Button:
		out.buttons |= b.button;
		break;
	case KeyTarget::LeftUp:
		ly += 1;
		break;
	case KeyTarget::LeftDown:
		ly -= 1;
		break;
	case KeyTarget::LeftLeft:
		lx -= 1;
		break;
	case KeyTarget::LeftRight:
		lx += 1;
		break;
	case KeyTarget::LeftTrigger:
		out.lt = 0xFFFF;
		break;
	case KeyTarget::RightTrigger:
		out.rt = 0xFFFF;
		break;
	default:
		break;
	}
}

XboxState KeyboardMouse::update(uint32_t now_us)
{
	update_mouse_stick(now_us);

	XboxState out{};
	int lx = 0, ly = 0; // key directions, +y up
	bool any = false;
	for (int k = 0; k < config_.key_count; k++) {
		const KeyBinding &kb = config_.keys[k];
		if (kb.key == 0)
			continue;
		for (uint8_t held : keys_) {
			if (held == kb.key) {
				apply(kb.binding, out, lx, ly);
				any = true;
				break;
			}
		}
	}

	for (int i = 0; i < 5; i++) {
		if (!(mouse_buttons_ & (1u << i)))
			continue;
		const Binding &b = (menu_mode_ && i < 2) ?
					   config_.menu_mouse[i] :
					   config_.mouse[i];
		apply(b, out, lx, ly);
		any = true;
	}

	// Mouse stick (+y down) -> Xbox stick (+y up).
	const auto mx = static_cast<int16_t>(
		std::clamp(stick_x_ * kAxisMax, -kAxisMax, kAxisMax));
	const auto my = static_cast<int16_t>(
		std::clamp(-stick_y_ * kAxisMax, -kAxisMax, kAxisMax));
	const bool mouse_on_left = menu_mode_ || !config_.mouse_right_stick;
	if (mouse_on_left) {
		out.lx = mx;
		out.ly = my;
	} else {
		out.rx = mx;
		out.ry = my;
	}
	if (mx != 0 || my != 0)
		any = true;

	// Movement keys take priority over the mouse on the left stick; diagonals are full length
	// along each axis, as on a d-pad-driven stick.
	if (lx != 0 || ly != 0) {
		out.lx = static_cast<int16_t>(std::clamp(lx, -1, 1) * 32767);
		out.ly = static_cast<int16_t>(std::clamp(ly, -1, 1) * 32767);
	}
	active_ = any;
	return out;
}

} // namespace seriouspuck

#endif
