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

struct MapperConfig {
	// Gyro -> right stick ("gyro as mouse"). The stick deflection follows the controller's
	// rotation speed, so the camera turns with the controller. Sensor frame (OpenPuck): gz = yaw
	// about the up axis, gy = roll about the forward axis, -gx = pitch about the right axis.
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
	// PadUse::MouseStick: finger speed for full deflection, and the stick
	// fraction added to cross the game's dead zone.
	float pad_mouse_full_mm_s = 150.0f;
	float pad_mouse_deadzone_offset = 0.2f;
	// Swaps A/B and X/Y of the face buttons; remapped buttons keep their target.
	bool swap_ab_xy = false;
	float left_pad_sensitivity = 1.0f, right_pad_sensitivity = 1.0f;
	// Xbox buttons the four back paddles press (0 = unmapped).
	uint32_t paddle_l4 = 0, paddle_l5 = 0, paddle_r4 = 0, paddle_r5 = 0;
	// Same for the QAM (3 dots) button.
	uint32_t qam = 0;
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

// Xbox buttons pressed through the remapped buttons (back paddles, QAM), including the virtual
// XboxLT / XboxRT.
uint32_t remapped_buttons(const MapperConfig &config, uint32_t steam_buttons);

// LT counts as held for GyroMode::AimTrigger, whether pulled or pressed by a remapped button.
bool aim_held(const MapperConfig &config, uint32_t steam_buttons, uint16_t lt);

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
	// Steam Controller buttons of the last frame (for mappings done outside the mapper).
	uint32_t raw_buttons() const
	{
		return have_input_ ? input_.buttons : 0;
	}

    private:
	bool gyro_active(const Input &in) const;
	void update_gyro(const Input &in, float dt_us);
	void update_pad_mouse(const Input &in, float dt_us, bool resumed);

	MapperConfig config_;
	Input input_{};
	bool have_input_ = false;
	uint32_t received_us_ = 0;
	uint32_t prev_timestamp_us_ = 0;
	bool have_prev_timestamp_ = false;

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
	float pad_vel_x_ = 0, pad_vel_y_ = 0; // smoothed, mm/s
};

} // namespace seriouspuck
