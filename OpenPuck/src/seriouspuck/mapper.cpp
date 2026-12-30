// On Arduino only in the SeriousPuck XS build (make xs-nrf, C++17).
#if !defined(ARDUINO) || SERIOUSPUCK
#include "mapper.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>

namespace seriouspuck
{
namespace
{

constexpr float kAxisMax = 32767.0f;
constexpr float kNominalFrameUs = 4000.0f;

// Gyro calibration: the controller counts as lying still while the raw rate changes by less than
// kStillDeltaDps between frames (and, once calibrated, stays within kStillBiasDps of the zero
// point) for kStillTimeUs. The zero point then follows the raw value slowly.
constexpr float kStillDeltaDps = 3.0f;
constexpr float kStillBiasDps = 6.0f;
constexpr float kStillTimeUs = 500000.0f;
constexpr float kBiasFollow = 0.02f; // per nominal frame

// Capacitive noise of a resting finger stays inside this radius.
constexpr float kPadNoise = 260.0f;
// The contact spot grows while the finger lands, which moves its centre. A
// finger that lands already swiping exceeds the break distance.
constexpr float kPadSettleUs = 25000.0f;
constexpr float kPadSettleBreak = 2800.0f;
// Cursor speed of the trackpad mouse that full deflection stands for: a game
// turning 240 deg/s at full stick matches a mouse at 0.08 deg per pixel.
constexpr float kPadMouseFullPxS = 3000.0f;
// A mouse has no top speed, a stick does. What a fast swipe asks for beyond it
// is paid out afterwards, up to this long, so the camera still gets that far.
constexpr float kPadMouseBacklogS = 0.15f;
// Too slow to matter in a game, but the dead-zone offset would still turn it
// into visible creeping.
constexpr float kPadGlideEnd = 0.02f; // of the speed for full deflection

// QAM alone still has to work with the profile chord on: its button is held back
// this long to see whether the D-pad follows, and sent as a tap if it is
// released before.
constexpr uint32_t kChordWaitUs = 400000;
constexpr uint32_t kTapUs = 80000;
// Travel at which a trigger mapped to a button presses and releases it; the gap
// keeps a finger resting near the edge from pressing repeatedly.
constexpr uint16_t kTriggerPress = 0x4000, kTriggerRelease = 0x3000;
constexpr uint32_t kDpad = DpadUp | DpadRight | DpadDown | DpadLeft;

int16_t clamp_axis(float x)
{
	return static_cast<int16_t>(std::clamp(x, -kAxisMax, kAxisMax));
}

int16_t pad_axis(int16_t axis, float sensitivity)
{
	return clamp_axis(static_cast<float>(axis) * sensitivity);
}

// Distance from the centre (of 32767) at which a touch starts to press the D-pad.
constexpr float kPadDpadRadius = 9000.0f;
// tan(22.5 deg): splits the circle into eight equal sectors, so diagonals press two directions.
constexpr float kPadDpadSector = 0.4142f;

uint32_t pad_dpad(int16_t x, int16_t y, bool diagonals)
{
	const float fx = x, fy = y;
	if (fx * fx + fy * fy < kPadDpadRadius * kPadDpadRadius)
		return 0;
	// 1 leaves only the larger axis pressed
	const float sector = diagonals ? kPadDpadSector : 1.0f;
	uint32_t out = 0;
	if (std::fabs(fx) > sector * std::fabs(fy))
		out |= fx > 0 ? XboxDpadRight : XboxDpadLeft;
	if (std::fabs(fy) >= sector * std::fabs(fx))
		out |= fy > 0 ? XboxDpadUp : XboxDpadDown;
	return out;
}

void apply_pad(PadUse use, int16_t x, int16_t y, float sensitivity,
	       XboxState &out)
{
	switch (use) {
	case PadUse::LeftStick:
		out.lx = pad_axis(x, sensitivity);
		out.ly = pad_axis(y, sensitivity);
		break;
	case PadUse::RightStick:
		out.rx = pad_axis(x, sensitivity);
		out.ry = pad_axis(y, sensitivity);
		break;
	case PadUse::Dpad4:
	case PadUse::Dpad8:
		out.buttons |= pad_dpad(x, y, use == PadUse::Dpad8);
		break;
	case PadUse::MouseStick: // needs history: see Mapper::map()
	case PadUse::Off:
		break;
	}
}

// Adds a velocity to the right stick: `full` deflects it completely, and any
// movement at all starts beyond the game's dead zone.
void add_velocity(float x, float y, float full, float curve, float dead,
		  XboxState &out)
{
	const float speed = std::sqrt(x * x + y * y);
	if (speed <= 0.0f)
		return;
	const float curved =
		std::pow(std::min(1.0f, speed / std::max(full, 1.0f)), curve);
	dead = std::clamp(dead, 0.0f, 0.9f);
	const float shaped = (dead + (1.0f - dead) * curved) * kAxisMax;
	out.rx = clamp_axis(out.rx + x / speed * shaped);
	out.ry = clamp_axis(out.ry + y / speed * shaped);
}

uint16_t shape_trigger(const TriggerShape &t, uint16_t v)
{
	if (t.start == 0 && t.full == 0xffff)
		return v;
	if (v <= t.start)
		return 0;
	if (v >= t.full)
		return 0xffff;
	return static_cast<uint16_t>((v - t.start) * 65535u /
				     (t.full - t.start));
}

void shape_stick(const StickShape &c, int16_t &x, int16_t &y)
{
	if (c.deadzone <= 0.0f && c.curve == 1.0f)
		return;
	const float fx = x, fy = y;
	const float radius = std::sqrt(fx * fx + fy * fy) / kAxisMax;
	if (radius <= c.deadzone) {
		x = y = 0;
		return;
	}
	// The corners reach beyond the circle; leave them alone.
	if (radius >= 1.0f)
		return;
	const float out =
		std::pow((radius - c.deadzone) / (1.0f - c.deadzone), c.curve);
	x = clamp_axis(fx / radius * out);
	y = clamp_axis(fy / radius * out);
}

// 0 up, 1 right, 2 down, 3 left
uint8_t pad_zone(int16_t x, int16_t y)
{
	if (std::abs(static_cast<int>(x)) > std::abs(static_cast<int>(y)))
		return x > 0 ? 1 : 3;
	return y >= 0 ? 0 : 2;
}

int dpad_profile(uint32_t dpad)
{
	return dpad & DpadUp	? 0 :
	       dpad & DpadRight ? 1 :
	       dpad & DpadDown	? 2 :
				  3;
}

uint32_t swap_faces(uint32_t b)
{
	const uint32_t faces = XboxA | XboxB | XboxX | XboxY;
	return (b & ~faces) | ((b & (XboxA | XboxX)) << 1) |
	       ((b & (XboxB | XboxY)) >> 1);
}

struct ButtonPair {
	uint32_t steam;
	uint32_t xbox;
};

constexpr ButtonPair kButtonMap[] = {
	{ A, XboxA },
	{ B, XboxB },
	{ X, XboxX },
	{ Y, XboxY },
	{ LB, XboxLB },
	{ RB, XboxRB },
	{ L3, XboxL3 },
	{ R3, XboxR3 },
	{ Menu, XboxMenu },
	{ View, XboxView },
	{ DpadUp, XboxDpadUp },
	{ DpadDown, XboxDpadDown },
	{ DpadLeft, XboxDpadLeft },
	{ DpadRight, XboxDpadRight },
	{ Guide, XboxGuide },
};

// By RemapButton
constexpr uint32_t kRemapButtons[] = {
	A,	  B,	     X,	    Y,	     LB,      RB,
	L3,	  R3,	     Menu,  View,    DpadUp,  DpadDown,
	DpadLeft, DpadRight, Guide, LTClick, RTClick,
};
static_assert(sizeof kRemapButtons / sizeof kRemapButtons[0] == RemapCount);

uint32_t without_remapped(const MapperConfig &c, uint32_t steam)
{
	for (uint8_t i = 0; i < RemapCount; i++)
		if (c.remap[i])
			steam &= ~kRemapButtons[i];
	return steam;
}

bool presses_button(uint32_t remap)
{
	return remap && remap != XboxLT && remap != XboxRT;
}

struct Triggers {
	uint16_t lt, rt;
};

Triggers trigger_outputs(const MapperConfig &c, uint32_t steam, uint16_t lt,
			 uint16_t rt, uint32_t mapped)
{
	const uint16_t left =
		steam & LTClick ? 0xffff : shape_trigger(c.left_trigger, lt);
	const uint16_t right =
		steam & RTClick ? 0xffff : shape_trigger(c.right_trigger, rt);
	const uint32_t l = c.remap[RemapLT] ? c.remap[RemapLT] : +XboxLT;
	const uint32_t r = c.remap[RemapRT] ? c.remap[RemapRT] : +XboxRT;
	const auto pull = [&](uint32_t out) -> uint16_t {
		if (mapped & out)
			return 0xffff;
		return std::max<uint16_t>(l == out ? left : 0,
					  r == out ? right : 0);
	};
	return { pull(XboxLT), pull(XboxRT) };
}

} // namespace

uint32_t translate_buttons(uint32_t steam)
{
	uint32_t out = 0;
	for (const auto &pair : kButtonMap) {
		if (steam & pair.steam)
			out |= pair.xbox;
	}
	return out;
}

uint32_t remapped_buttons(const MapperConfig &c, uint32_t steam)
{
	steam &= ~c.gyro_button;
	uint32_t out = 0;
	for (uint8_t i = 0; i < RemapCount; i++)
		if (steam & kRemapButtons[i])
			out |= c.remap[i];
	return (out & ~kRemapNothing) | ((steam & L4) ? c.paddle_l4 : 0) |
	       ((steam & L5) ? c.paddle_l5 : 0) |
	       ((steam & R4) ? c.paddle_r4 : 0) |
	       ((steam & R5) ? c.paddle_r5 : 0) | ((steam & QAM) ? c.qam : 0) |
	       ((steam & LPadClick) && !c.left_pad_zones ? c.left_pad_click :
							   0) |
	       ((steam & RPadClick) ? c.right_pad_click : 0);
}

bool aim_held(const MapperConfig &c, uint32_t steam, uint16_t lt, uint16_t rt)
{
	return trigger_outputs(c, steam, lt, rt, remapped_buttons(c, steam)).lt >
	       c.aim_trigger_threshold;
}

XboxState combine(const XboxState &a, const XboxState &b)
{
	XboxState out;
	out.buttons = a.buttons | b.buttons;
	out.lx = clamp_axis(static_cast<float>(a.lx) + b.lx);
	out.ly = clamp_axis(static_cast<float>(a.ly) + b.ly);
	out.rx = clamp_axis(static_cast<float>(a.rx) + b.rx);
	out.ry = clamp_axis(static_cast<float>(a.ry) + b.ry);
	out.lt = std::max(a.lt, b.lt);
	out.rt = std::max(a.rt, b.rt);
	return out;
}

namespace
{

bool gyro_gate(const MapperConfig &c, const Input &in, uint32_t mapped)
{
	switch (c.gyro_mode) {
	case GyroMode::Always:
		return true;
	case GyroMode::RightPadTouch:
		return (in.buttons & (RPadTouch | RPadClick)) != 0;
	case GyroMode::AimTrigger:
		return aim_held(c, in.buttons, in.lt, in.rt) ||
		       (mapped & XboxLT);
	case GyroMode::AnyGrip:
		return (in.buttons & (LGripTouch | RGripTouch)) != 0;
	case GyroMode::LeftGrip:
		return (in.buttons & LGripTouch) != 0;
	case GyroMode::RightGrip:
		return (in.buttons & RGripTouch) != 0;
	case GyroMode::BothGrips:
		return (in.buttons & LGripTouch) && (in.buttons & RGripTouch);
	case GyroMode::Off:
	default:
		return false;
	}
}

} // namespace

bool Mapper::gyro_active(const Input &in) const
{
	const bool gate = gyro_gate(config_, in, mapped_);
	if (!config_.gyro_button)
		return gate;
	const bool held = (in.buttons & config_.gyro_button) != 0;
	switch (config_.gyro_button_mode) {
	case GyroButtonMode::Pause:
		return gate && !held;
	case GyroButtonMode::Toggle:
		return config_.gyro_mode == GyroMode::Off ?
			       gyro_toggled_ :
			       gate && !gyro_toggled_;
	case GyroButtonMode::Enable:
	default:
		return gate || held;
	}
}

void Mapper::update_buttons(const Input &in, uint32_t pressed, uint32_t now_us,
			    bool resumed)
{
	if (resumed) {
		qam_ = Qam::Up;
		chord_dpad_ = 0;
	}
	const bool qam = (in.buttons & QAM) != 0;
	const uint32_t qam_for = now_us - qam_us_;
	chord_dpad_ &= in.buttons;
	switch (qam_) {
	case Qam::Up:
		if (config_.profile_chord && (pressed & QAM)) {
			qam_ = Qam::Undecided;
			qam_us_ = now_us;
		}
		break;
	case Qam::Undecided:
		if (const uint32_t dpad = pressed & kDpad) {
			profile_request_ = dpad_profile(dpad);
			chord_dpad_ |= dpad;
			qam_ = Qam::Chord;
		} else if (!qam) {
			qam_ = Qam::Tapped;
			qam_us_ = now_us;
		} else if (qam_for >= kChordWaitUs) {
			qam_ = Qam::Pressed;
		}
		break;
	case Qam::Chord:
		// Another direction without letting go of QAM.
		if (const uint32_t dpad = pressed & kDpad) {
			profile_request_ = dpad_profile(dpad);
			chord_dpad_ |= dpad;
		}
		if (!qam)
			qam_ = Qam::Up;
		break;
	case Qam::Pressed:
		if (!qam)
			qam_ = Qam::Up;
		break;
	case Qam::Tapped:
		if (qam_for >= kTapUs)
			qam_ = Qam::Up;
		break;
	}

	if ((pressed & config_.gyro_button) &&
	    config_.gyro_button_mode == GyroButtonMode::Toggle)
		gyro_toggled_ = !gyro_toggled_;
	// Kept for the whole press: the thumb slides while it pushes.
	if (pressed & LPadClick)
		zone_ = pad_zone(in.lpad_x, in.lpad_y);

	buttons_ = in.buttons & ~chord_dpad_;
	if (config_.profile_chord) {
		buttons_ &= ~static_cast<uint32_t>(QAM);
		if (qam_ == Qam::Pressed || qam_ == Qam::Tapped)
			buttons_ |= QAM;
	}
	const struct {
		uint32_t remap, click;
		uint16_t travel;
	} triggers[] = {
		{ config_.remap[RemapLT], LTClick,
		  shape_trigger(config_.left_trigger, in.lt) },
		{ config_.remap[RemapRT], RTClick,
		  shape_trigger(config_.right_trigger, in.rt) },
	};
	for (uint8_t i = 0; i < 2; i++) {
		const auto &t = triggers[i];
		trigger_held_[i] =
			t.travel >
			(trigger_held_[i] ? kTriggerRelease : kTriggerPress);
		if (presses_button(t.remap) && trigger_held_[i])
			buttons_ |= t.click;
	}
	mapped_ = remapped_buttons(config_, buttons_);
	if (config_.left_pad_zones &&
	    (buttons_ & ~config_.gyro_button & LPadClick))
		mapped_ |= config_.left_pad_zone[zone_];
}

void Mapper::update_gyro(const Input &in, float dt_us)
{
	const int16_t raw[3] = { in.gyro_x, in.gyro_y, in.gyro_z };
	const float cpd = std::max(config_.gyro_counts_per_dps, 0.001f);
	const float frames = dt_us / kNominalFrameUs;

	// Calibration runs whatever the mode is, so the zero point is ready when the gyro is enabled.
	bool still = true;
	for (int i = 0; i < 3; i++) {
		if (std::abs(raw[i] - prev_raw_[i]) > kStillDeltaDps * cpd)
			still = false;
		if (calibrated_ &&
		    std::fabs(raw[i] - bias_[i]) > kStillBiasDps * cpd)
			still = false;
		prev_raw_[i] = raw[i];
	}
	still_us_ = still ? still_us_ + dt_us : 0.0f;
	if (still_us_ >= kStillTimeUs) {
		const float follow =
			calibrated_ ?
				1.0f - std::pow(1.0f - kBiasFollow, frames) :
				1.0f;
		for (int i = 0; i < 3; i++)
			bias_[i] += (raw[i] - bias_[i]) * follow;
		calibrated_ = true;
	}

	if (!gyro_active(in) || !calibrated_) {
		vel_x_ = vel_y_ = 0;
		return;
	}

	const float pitch = (raw[0] - bias_[0]) / cpd; // nose up = positive
	const float roll = (raw[1] - bias_[1]) / cpd;
	const float yaw = (raw[2] - bias_[2]) / cpd;
	// Right-hand rotations: turning or rolling right is negative, so negate for "right = +x".
	float x = -(config_.gyro_horizontal == GyroAxis::Roll ? roll : yaw);
	float y = pitch; // stick +y is up
	if (config_.gyro_invert_x)
		x = -x;
	if (config_.gyro_invert_y)
		y = -y;
	if (std::sqrt(x * x + y * y) < config_.gyro_noise_dps)
		x = y = 0;

	const float alpha =
		1.0f -
		std::pow(1.0f - std::clamp(config_.gyro_smoothing, 0.01f, 1.0f),
			 frames);
	vel_x_ += (x - vel_x_) * alpha;
	vel_y_ += (y - vel_y_) * alpha;
}

void Mapper::update_pad_mouse(const Input &in, float dt_us, bool resumed)
{
	const float x = in.rpad_x, y = in.rpad_y;
	const bool touch = config_.right_pad == PadUse::MouseStick &&
			   (in.buttons & RPadTouch);
	const bool usable = config_.right_pad == PadUse::MouseStick && !resumed;
	float dx = 0, dy = 0;
	if (usable && touch && pad_touching_) {
		dx = x - pad_anchor_x_;
		dy = y - pad_anchor_y_;
		const float moved = std::sqrt(dx * dx + dy * dy);
		pad_touch_us_ += dt_us;
		if (pad_touch_us_ < kPadSettleUs && moved >= kPadSettleBreak)
			pad_touch_us_ = kPadSettleUs;
		// The anchor trails the finger by the noise radius, so noise
		// moves nothing while slow movement is delayed but not lost.
		const float step = pad_touch_us_ >= kPadSettleUs &&
						   moved > kPadNoise ?
					   (moved - kPadNoise) / moved :
					   0.0f;
		dx *= step;
		dy *= step;
		pad_anchor_x_ += dx;
		pad_anchor_y_ += dy;
	} else if (touch || !usable) {
		// Landing stops the camera, as a finger stops a trackball.
		pad_touch_us_ = 0;
		pad_anchor_x_ = x;
		pad_anchor_y_ = y;
		pad_glide_x_ = pad_glide_y_ = 0;
		pad_owed_x_ = pad_owed_y_ = 0;
	}
	pad_touching_ = touch;

	// From here on it is the trackpad mouse of the other modes (rfLizard()):
	// the finger feeds a velocity, the cursor moves by it every 4 ms frame, and
	// friction eats it, touched or not.
	const float friction =
		std::clamp(config_.pad_mouse_friction, 0.0f, 0.99f);
	const float keep = std::pow(friction, dt_us / kNominalFrameUs);
	const float px = (1.0f - keep) / (1.0f - friction) /
			 (std::max(config_.pad_mouse_div, 1.0f) * 10.0f);
	pad_glide_x_ += dx;
	pad_glide_y_ += dy;
	const float want_x = pad_glide_x_ * px + pad_owed_x_;
	const float want_y = pad_glide_y_ * px + pad_owed_y_;
	pad_glide_x_ *= keep;
	pad_glide_y_ *= keep;

	const float dt = dt_us * 1e-6f;
	const float want = std::hypot(want_x, want_y);
	const float most = kPadMouseFullPxS * dt;
	if (want < kPadGlideEnd * most && dx == 0 && dy == 0) {
		pad_vel_x_ = pad_vel_y_ = 0;
		pad_owed_x_ = pad_owed_y_ = 0;
		return;
	}
	const float now = want > most ? most / want : 1.0f;
	pad_vel_x_ = want_x * now / dt;
	pad_vel_y_ = want_y * now / dt;
	const float owed = want * (1.0f - now);
	const float limit = kPadMouseBacklogS * kPadMouseFullPxS;
	const float rest = (1.0f - now) * (owed > limit ? limit / owed : 1.0f);
	pad_owed_x_ = want_x * rest;
	pad_owed_y_ = want_y * rest;
}

void Mapper::push(const Input &input, uint32_t received_us)
{
	float dt_us = kNominalFrameUs;
	if (have_input_) {
		prev_timestamp_us_ = input_.timestamp_us;
		have_prev_timestamp_ = true;
		const auto dt = static_cast<uint32_t>(input.timestamp_us -
						      prev_timestamp_us_);
		if (dt > 0 &&
		    dt < 10 * static_cast<uint32_t>(kNominalFrameUs)) {
			dt_us = static_cast<float>(dt);
		}
	}
	const bool resumed = !connected(received_us);
	// A button already held when the link comes back was not pressed now.
	const uint32_t pressed = resumed ? 0 : input.buttons & ~input_.buttons;
	input_ = input;
	received_us_ = received_us;
	have_input_ = true;
	update_buttons(input, pressed, received_us, resumed);
	update_gyro(input, dt_us);
	update_pad_mouse(input, dt_us, resumed);
}

bool Mapper::connected(uint32_t now_us) const
{
	return have_input_ && static_cast<uint32_t>(now_us - received_us_) <=
				      config_.stale_timeout_us;
}

XboxState Mapper::map(uint32_t now_us) const
{
	XboxState out{};
	if (!connected(now_us))
		return out;
	const Input &in = input_;

	out.buttons = translate_buttons(without_remapped(config_, buttons_));
	if (config_.swap_ab_xy)
		out.buttons = swap_faces(out.buttons);
	out.buttons |= mapped_ & ~(XboxLT | XboxRT);

	out.lx = in.lx;
	out.ly = in.ly;
	out.rx = in.rx;
	out.ry = in.ry;
	shape_stick(config_.left_stick, out.lx, out.ly);
	shape_stick(config_.right_stick, out.rx, out.ry);
	const Triggers triggers =
		trigger_outputs(config_, buttons_, in.lt, in.rt, mapped_);
	out.lt = triggers.lt;
	out.rt = triggers.rt;

	// Touch coordinates are signed 16-bit, centre 0.
	if (in.buttons & LPadTouch)
		apply_pad(config_.left_pad, in.lpad_x, in.lpad_y,
			  config_.left_pad_sensitivity, out);
	const bool right_pad_is_gyro_switch = config_.gyro_mode ==
					      GyroMode::RightPadTouch;
	if (!right_pad_is_gyro_switch && (in.buttons & RPadTouch))
		apply_pad(config_.right_pad, in.rpad_x, in.rpad_y,
			  config_.right_pad_sensitivity, out);

	// Both are added to the physical stick.
	add_velocity(vel_x_, vel_y_, config_.gyro_full_scale_dps,
		     config_.gyro_curve, config_.gyro_deadzone_offset, out);
	if (!right_pad_is_gyro_switch)
		add_velocity(pad_vel_x_, pad_vel_y_, kPadMouseFullPxS, 1.0f,
			     config_.pad_mouse_deadzone_offset, out);
	return out;
}

} // namespace seriouspuck

#endif
