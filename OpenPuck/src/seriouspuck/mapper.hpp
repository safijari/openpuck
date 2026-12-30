#pragma once
#include "protocol.hpp"

namespace seriouspuck
{

// Buttons of the virtual Xbox controller, as GipDevice packs them into the GIP input report.
enum XboxButton : uint32_t {
	XboxA = 1u << 0,
	XboxB = 1u << 1,
	XboxX = 1u << 2,
	XboxY = 1u << 3,
	XboxLB = 1u << 4,
	XboxRB = 1u << 5,
	XboxL3 = 1u << 6,
	XboxR3 = 1u << 7,
	XboxMenu = 1u << 8,
	XboxView = 1u << 9,
	XboxDpadUp = 1u << 10,
	XboxDpadDown = 1u << 11,
	XboxDpadLeft = 1u << 12,
	XboxDpadRight = 1u << 13,
	XboxGuide = 1u << 14,
	XboxShare = 1u << 15,
	// Triggers as targets of a remapped button; Mapper::map() turns them into a full pull.
	XboxLT = 1u << 16,
	XboxRT = 1u << 17,
};

// When the gyro steers the right stick.
enum class GyroMode : uint8_t {
	Off = 0,
	Always = 1,
	// while a thumb rests on the right trackpad (the pad then does not drive the stick)
	RightPadTouch = 2,
	AimTrigger = 3, // while LT is pulled (aiming)
	// while the capacitive grips are held
	AnyGrip = 4,
	LeftGrip = 5,
	RightGrip = 6,
	BothGrips = 7,
};

// Which rotation turns the camera left/right.
enum class GyroAxis : uint8_t { Yaw = 0, Roll = 1 };

enum class PadUse : uint8_t {
	Off,
	LeftStick,
	RightStick,
	Dpad4,
	Dpad8,
	// Right pad only: the right stick follows the finger's speed instead of
	// its position, so a resting finger holds the camera still.
	MouseStick,
};

// What holding MapperConfig::gyro_button does.
enum class GyroButtonMode : uint8_t {
	Enable = 0, // gyro on while held, besides gyro_mode
	Pause = 1, // gyro off while held, to move the controller back
	Toggle = 2, // each press switches the gyro off or on
};

struct StickShape {
	float deadzone = 0.0f; // fraction of the radius
	float curve = 1.0f; // exponent, > 1 = finer near the centre
};

struct TriggerShape {
	// Travel at which the trigger starts and at which it counts as fully
	// pulled ("hair trigger").
	uint16_t start = 0, full = 0xffff;
};

// The buttons with a function of their own on an Xbox controller, in the order
// of MapperConfig::remap.
enum RemapButton : uint8_t {
	RemapA,
	RemapB,
	RemapX,
	RemapY,
	RemapLB,
	RemapRB,
	RemapL3,
	RemapR3,
	RemapMenu,
	RemapView,
	RemapDpadUp,
	RemapDpadDown,
	RemapDpadLeft,
	RemapDpadRight,
	RemapGuide,
	RemapLT,
	RemapRT,
	RemapCount
};
// MapperConfig::remap value of a button that presses nothing.
constexpr uint32_t kRemapNothing = 1u << 31;

struct MapperConfig {
	// Gyro -> right stick ("gyro as mouse"). The stick deflection follows the controller's
	// rotation speed, so the camera turns with the controller. Sensor frame (OpenPuck): gz = yaw
	// about the up axis, gy = roll about the forward axis, gx = pitch about the right axis.
	GyroMode gyro_mode = GyroMode::Off;
	GyroAxis gyro_horizontal = GyroAxis::Yaw;
	// rotation speed that gives full stick deflection
	float gyro_full_scale_dps = 360.0f;
	// response exponent, < 1 = more response to slow turns
	float gyro_curve = 0.7f;
	// stick fraction added to cross the game's dead zone
	float gyro_deadzone_offset = 0.2f;
	// low-pass factor per nominal 4 ms frame, 1 = none
	float gyro_smoothing = 0.37f;
	float gyro_noise_dps = 1.0f; // slower than this counts as not rotating
	// sensor scale; +-2000 dps full scale is assumed
	float gyro_counts_per_dps = 16.384f;
	bool gyro_invert_x = false, gyro_invert_y = false;
	// LT above this activates GyroMode::AimTrigger
	uint16_t aim_trigger_threshold = 0x4000;
	// What a touched trackpad drives.
	PadUse left_pad = PadUse::LeftStick, right_pad = PadUse::RightStick;
	// PadUse::MouseStick: sensitivity divisor like g_mDiv of the trackpad mouse
	// (lower = faster), and the stick fraction added to cross the game's dead
	// zone.
	float pad_mouse_div = 64.0f;
	float pad_mouse_deadzone_offset = 0.2f;
	// Share of the swipe speed kept every 4 ms, like g_mFric of the trackpad
	// mouse: 0 = stop with the finger, 0.94 = fade with a time constant of 65 ms
	float pad_mouse_friction = 0;
	// Swaps A/B and X/Y of the face buttons; remapped buttons keep their target.
	bool swap_ab_xy = false;
	float left_pad_sensitivity = 1.0f, right_pad_sensitivity = 1.0f;
	// Xbox buttons the four back paddles press (0 = unmapped).
	uint32_t paddle_l4 = 0, paddle_l5 = 0, paddle_r4 = 0, paddle_r5 = 0;
	// What the other buttons press instead of their own function (0 = keep it).
	// A trigger sent to the other trigger stays analog.
	uint32_t remap[RemapCount] = {};
	// Same for the QAM (3 dots) button.
	uint32_t qam = 0;
	// Same for a pressed trackpad. With zones the left one is four buttons,
	// by where it is pressed: up, right, down, left.
	uint32_t left_pad_click = 0, right_pad_click = 0;
	bool left_pad_zones = false;
	uint32_t left_pad_zone[4] = { 0, 0, 0, 0 };
	// Steam Controller button reserved for the gyro (0 = none); its own
	// mapping is off then.
	uint32_t gyro_button = 0;
	GyroButtonMode gyro_button_mode = GyroButtonMode::Enable;
	StickShape left_stick, right_stick; // the physical sticks only
	TriggerShape left_trigger, right_trigger;
	// QAM + D-pad picks a settings profile (Mapper::take_profile_request()).
	bool profile_chord = false;
	// Input older than this (receiver clock) is treated as lost: all outputs neutral.
	uint32_t stale_timeout_us = 30000;
};

struct XboxState {
	uint32_t buttons = 0; // XboxButton mask
	int16_t lx = 0, ly = 0, rx = 0, ry = 0;
	uint16_t lt = 0, rt = 0;
};

// Combines two input sources: buttons are OR'ed, sticks added (clamped), triggers take the larger.
XboxState combine(const XboxState &a, const XboxState &b);

// Xbox buttons pressed through the remapped buttons, including the virtual XboxLT / XboxRT.
uint32_t remapped_buttons(const MapperConfig &config, uint32_t steam_buttons);

// The console sees LT held (GyroMode::AimTrigger), whichever trigger or button does it.
bool aim_held(const MapperConfig &config, uint32_t steam_buttons, uint16_t lt,
	      uint16_t rt);

// Translates Steam Controller button bits to the Xbox mask (paddles excluded).
uint32_t translate_buttons(uint32_t steam_buttons);

class Mapper {
    public:
	explicit Mapper(MapperConfig config = {})
		: config_(config)
	{
	}
	void set_config(const MapperConfig &config)
	{
		if (config.gyro_button != config_.gyro_button ||
		    config.gyro_button_mode != config_.gyro_button_mode)
			gyro_toggled_ = false;
		config_ = config;
	}

	// Call for every decoded Input frame with the receiver's own clock at the time of reception.
	// The frame's timestamp_us is on the sender's clock and is only used for the interval between
	// consecutive frames (gyro smoothing and calibration).
	void push(const Input &input, uint32_t received_us);

	// Produces the controller state for the current receiver time.
	XboxState map(uint32_t now_us) const;

	// True when a fresh frame has arrived within stale_timeout_us of now_us.
	bool connected(uint32_t now_us) const;

	// Gyro zero point (raw sensor counts), learned while the controller lies still.
	bool gyro_calibrated() const
	{
		return calibrated_;
	}
	// Profile 0..3 picked with QAM + D-pad up, right, down, left since the
	// last call, or -1.
	int take_profile_request()
	{
		const int p = profile_request_;
		profile_request_ = -1;
		return p;
	}
	// Steam Controller buttons of the last frame (for mappings done outside the mapper).
	uint32_t raw_buttons() const
	{
		return have_input_ ? input_.buttons : 0;
	}

    private:
	bool gyro_active(const Input &in) const;
	void update_buttons(const Input &in, uint32_t pressed, uint32_t now_us,
			    bool resumed);
	void update_gyro(const Input &in, float dt_us);
	void update_pad_mouse(const Input &in, float dt_us, bool resumed);

	MapperConfig config_;
	Input input_{};
	bool have_input_ = false;
	uint32_t received_us_ = 0;
	uint32_t prev_timestamp_us_ = 0;
	bool have_prev_timestamp_ = false;

	uint32_t buttons_ =
		0; // Steam buttons left after the chord and gyro button
	uint32_t mapped_ = 0; // Xbox buttons pressed through remapped ones
	uint8_t zone_ = 0; // of the current left pad press
	bool gyro_toggled_ = false;
	// Triggers that press a button, held far enough: LT, RT
	bool trigger_held_[2] = { false, false };

	enum class Qam : uint8_t { Up, Undecided, Chord, Pressed, Tapped };
	Qam qam_ = Qam::Up;
	uint32_t qam_us_ = 0;
	uint32_t chord_dpad_ = 0; // not passed on until released
	int profile_request_ = -1;

	// gyro state
	float bias_[3] = { 0, 0, 0 }; // raw counts, gx gy gz
	int16_t prev_raw_[3] = { 0, 0, 0 };
	bool calibrated_ = false;
	float still_us_ = 0;
	// smoothed stick-space rotation speed, dps
	float vel_x_ = 0, vel_y_ = 0;

	// PadUse::MouseStick state, raw pad counts
	bool pad_touching_ = false;
	float pad_touch_us_ = 0;
	float pad_anchor_x_ = 0, pad_anchor_y_ = 0;
	float pad_glide_x_ = 0, pad_glide_y_ = 0; // pad counts per frame
	// Cursor pixels the stick was too slow for.
	float pad_owed_x_ = 0, pad_owed_y_ = 0;
	float pad_vel_x_ = 0, pad_vel_y_ = 0; // cursor pixels/s
};

} // namespace seriouspuck
