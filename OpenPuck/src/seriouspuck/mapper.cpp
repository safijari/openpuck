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

// The pads span 65536 counts over about 32 mm.
constexpr float kPadCountsPerMm = 2048.0f;
// Capacitive noise of a resting finger stays inside this radius.
constexpr float kPadNoise = 260.0f;
// The contact spot grows while the finger lands, which moves its centre. A
// finger that lands already swiping exceeds the break distance.
constexpr float kPadSettleUs = 25000.0f;
constexpr float kPadSettleBreak = 2800.0f;
constexpr float kPadMouseSmoothing = 0.35f; // per nominal frame
constexpr float kPadMouseMinMmS = 2.0f;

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
	return ((steam & L4) ? c.paddle_l4 : 0) |
	       ((steam & L5) ? c.paddle_l5 : 0) |
	       ((steam & R4) ? c.paddle_r4 : 0) |
	       ((steam & R5) ? c.paddle_r5 : 0) | ((steam & QAM) ? c.qam : 0);
}

bool aim_held(const MapperConfig &c, uint32_t steam, uint16_t lt)
{
	return (steam & LTClick) || lt > c.aim_trigger_threshold ||
	       (remapped_buttons(c, steam) & XboxLT);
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

bool Mapper::gyro_active(const Input &in) const
{
	switch (config_.gyro_mode) {
	case GyroMode::Always:
		return true;
	case GyroMode::RightPadTouch:
		return (in.buttons & (RPadTouch | RPadClick)) != 0;
	case GyroMode::AimTrigger:
		return aim_held(config_, in.buttons, in.lt);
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

	const float pitch = -(raw[0] - bias_[0]) / cpd; // nose up = positive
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
	if (!touch || !pad_touching_ || resumed) {
		// Stopping dead on release also drops the jump of a lifting finger.
		pad_touching_ = touch;
		pad_touch_us_ = 0;
		pad_anchor_x_ = x;
		pad_anchor_y_ = y;
		pad_vel_x_ = pad_vel_y_ = 0;
		return;
	}

	const float dx = x - pad_anchor_x_, dy = y - pad_anchor_y_;
	const float moved = std::sqrt(dx * dx + dy * dy);
	pad_touch_us_ += dt_us;
	if (pad_touch_us_ < kPadSettleUs) {
		if (moved < kPadSettleBreak)
			return;
		pad_touch_us_ = kPadSettleUs;
	}

	// The anchor trails the finger by the noise radius, so noise moves
	// nothing while slow movement is delayed but not lost.
	float vx = 0, vy = 0;
	if (moved > kPadNoise) {
		const float step = (moved - kPadNoise) / moved;
		pad_anchor_x_ += dx * step;
		pad_anchor_y_ += dy * step;
		const float mm_s = step / kPadCountsPerMm * 1e6f / dt_us;
		vx = dx * mm_s;
		vy = dy * mm_s;
	}
	const float alpha = 1.0f - std::pow(1.0f - kPadMouseSmoothing,
					    dt_us / kNominalFrameUs);
	pad_vel_x_ += (vx - pad_vel_x_) * alpha;
	pad_vel_y_ += (vy - pad_vel_y_) * alpha;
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
	input_ = input;
	received_us_ = received_us;
	have_input_ = true;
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

	out.buttons = translate_buttons(in.buttons);
	if (config_.swap_ab_xy)
		out.buttons = swap_faces(out.buttons);
	const uint32_t mapped = remapped_buttons(config_, in.buttons);
	out.buttons |= mapped & ~(XboxLT | XboxRT);

	out.lx = in.lx;
	out.ly = in.ly;
	out.rx = in.rx;
	out.ry = in.ry;
	out.lt = ((in.buttons & LTClick) || (mapped & XboxLT)) ? 0xffff : in.lt;
	out.rt = ((in.buttons & RTClick) || (mapped & XboxRT)) ? 0xffff : in.rt;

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
	if (!right_pad_is_gyro_switch &&
	    std::hypot(pad_vel_x_, pad_vel_y_) >= kPadMouseMinMmS)
		add_velocity(pad_vel_x_, pad_vel_y_,
			     config_.pad_mouse_full_mm_s, 1.0f,
			     config_.pad_mouse_deadzone_offset, out);
	return out;
}

} // namespace seriouspuck

#endif
