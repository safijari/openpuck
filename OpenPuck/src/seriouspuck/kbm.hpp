#pragma once
// Keyboard and mouse -> virtual Xbox controller.
//
// Keys press Xbox buttons, push the left stick or pull a trigger. Mouse movement becomes a stick
// deflection: a stick reports velocity while a mouse reports distance, so the movement is turned
// into a smoothed velocity, shaped with a response curve and lifted over the game's dead zone.
// A toggle key switches to "menu mode": the mouse then moves the left stick (the menu cursor in
// most games) and its buttons get their own mapping.
#include <cstdint>

#include "mapper.hpp"
#include "protocol.hpp"

namespace seriouspuck
{

enum class KeyTarget : uint8_t {
	None = 0,
	Button, // press `button` (XboxButton mask)
	LeftUp,
	LeftDown,
	LeftLeft,
	LeftRight,
	LeftTrigger,
	RightTrigger,
	MenuToggle, // switch menu mode on / off
};

struct Binding {
	KeyTarget target = KeyTarget::None;
	uint32_t button = 0;
};

struct KeyBinding {
	uint8_t key = 0; // HID usage (0x04 = A ... 0xE0-0xE7 = modifiers)
	Binding binding{};
};

// HID usages used by the defaults.
namespace hid
{
constexpr uint8_t A = 0x04, B = 0x05, C = 0x06, D = 0x07, E = 0x08, F = 0x09,
		  G = 0x0A;
constexpr uint8_t Q = 0x14, S = 0x16, T = 0x17, W = 0x1A, X = 0x1B;
constexpr uint8_t N1 = 0x1E, N2 = 0x1F, N3 = 0x20;
constexpr uint8_t Enter = 0x28, Esc = 0x29, Backspace = 0x2A, Tab = 0x2B,
		  Space = 0x2C;
constexpr uint8_t Grave = 0x35;
constexpr uint8_t LeftCtrl = 0xE0, LeftShift = 0xE1, LeftAlt = 0xE2;
} // namespace hid

constexpr int kMaxKeyBindings = 40;

struct KbmConfig {
	KeyBinding keys[kMaxKeyBindings]{};
	uint8_t key_count = 0;

	// Mouse buttons: left, right, middle, back, forward.
	Binding mouse[5]{};
	// Left and right mouse button in menu mode.
	Binding menu_mouse[2]{};

	bool mouse_right_stick = true; // false: the mouse moves the left stick
	// full deflection at 500/sensitivity counts per ms
	uint8_t mouse_sensitivity = 50;
	// percent of stick travel added to cross the game's dead zone
	uint8_t mouse_deadzone = 20;
	uint8_t mouse_curve = 70; // response exponent in percent, 100 = linear
	uint8_t mouse_smoothing = 70; // percent, 0 = rawest

	// The layout for ARC Raiders style shooters (see docs).
	static KbmConfig defaults();
};

class KeyboardMouse {
    public:
	KeyboardMouse()
		: KeyboardMouse(KbmConfig::defaults())
	{
	}
	explicit KeyboardMouse(const KbmConfig &config)
	{
		set_config(config);
	}

	void set_config(const KbmConfig &config);
	const KbmConfig &config() const
	{
		return config_;
	}

	// The current state of the keyboard (replaces the previous one).
	void keyboard(const KeyboardReport &report);
	// Mouse movement since the previous report, and the buttons now held.
	void mouse(const MouseReport &report);
	// Called when a device goes away: releases everything it held.
	void keyboard_lost();
	void mouse_lost();

	// Output for this moment. Call regularly (every loop); the mouse stick is updated every 4 ms.
	XboxState update(uint32_t now_us);

	bool menu_mode() const
	{
		return menu_mode_;
	}
	// True while any key or mouse button is held or the mouse stick is deflected.
	bool active() const
	{
		return active_;
	}

    private:
	void apply(const Binding &b, XboxState &out, int &lx, int &ly) const;
	void update_mouse_stick(uint32_t now_us);

	KbmConfig config_{};
	float curve_exp_ = 0.7f;
	float alpha_ = 0.37f;

	uint8_t keys_[14]{}; // 6 keys + 8 modifier usages
	uint8_t mouse_buttons_ = 0;
	bool menu_key_held_ = false;
	bool menu_mode_ = false;

	float acc_x_ = 0, acc_y_ = 0; // counts since the last stick update
	float vel_x_ = 0, vel_y_ = 0; // smoothed counts per ms
	float stick_x_ = 0, stick_y_ = 0; // -1..1, +y down (mouse orientation)
	uint32_t last_update_us_ = 0;
	bool have_update_ = false;
	bool active_ = false;
};

} // namespace seriouspuck
