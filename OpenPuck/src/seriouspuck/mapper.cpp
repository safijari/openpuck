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

int16_t clamp_axis(float x)
{
	return static_cast<int16_t>(std::clamp(x, -kAxisMax, kAxisMax));
}

int16_t pad_axis(int16_t axis, float sensitivity)
{
	return clamp_axis(static_cast<float>(axis) * sensitivity);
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
		return (in.buttons & LTClick) ||
		       in.lt > config_.aim_trigger_threshold;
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
	input_ = input;
	received_us_ = received_us;
	have_input_ = true;
	update_gyro(input, dt_us);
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
	if (in.buttons & L4)
		out.buttons |= config_.paddle_l4;
	if (in.buttons & L5)
		out.buttons |= config_.paddle_l5;
	if (in.buttons & R4)
		out.buttons |= config_.paddle_r4;
	if (in.buttons & R5)
		out.buttons |= config_.paddle_r5;

	out.lx = in.lx;
	out.ly = in.ly;
	out.rx = in.rx;
	out.ry = in.ry;
	out.lt = (in.buttons & LTClick) ? 0xffff : in.lt;
	out.rt = (in.buttons & RTClick) ? 0xffff : in.rt;

	// Touch coordinates are signed 16-bit, centre 0.
	if (config_.left_pad_stick && (in.buttons & LPadTouch)) {
		out.lx = pad_axis(in.lpad_x, config_.left_pad_sensitivity);
		out.ly = pad_axis(in.lpad_y, config_.left_pad_sensitivity);
	}
	const bool right_pad_is_gyro_switch = config_.gyro_mode ==
					      GyroMode::RightPadTouch;
	if (config_.right_pad_stick && !right_pad_is_gyro_switch &&
	    (in.buttons & RPadTouch)) {
		out.rx = pad_axis(in.rpad_x, config_.right_pad_sensitivity);
		out.ry = pad_axis(in.rpad_y, config_.right_pad_sensitivity);
	}

	// Gyro: rotation speed -> stick deflection with the same shaping as the mouse (curve, offset
	// over the game's dead zone), added to the physical stick.
	const float speed = std::sqrt(vel_x_ * vel_x_ + vel_y_ * vel_y_);
	if (speed > 0.0f) {
		const float full = std::max(config_.gyro_full_scale_dps, 1.0f);
		const float curved = std::pow(std::min(1.0f, speed / full),
					      config_.gyro_curve);
		const float dead =
			std::clamp(config_.gyro_deadzone_offset, 0.0f, 0.9f);
		const float shaped = dead + (1.0f - dead) * curved;
		out.rx =
			clamp_axis(out.rx + vel_x_ / speed * shaped * kAxisMax);
		out.ry =
			clamp_axis(out.ry + vel_y_ / speed * shaped * kAxisMax);
	}
	return out;
}

} // namespace seriouspuck

#endif
