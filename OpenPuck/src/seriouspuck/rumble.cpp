// On Arduino only in the SeriousPuck XS build (make xs-nrf, C++17).
#if !defined(ARDUINO) || SERIOUSPUCK
#include "rumble.hpp"

#include <algorithm>

namespace seriouspuck
{

namespace
{

// A tone outlasts its refresh by enough that one lost report leaves no gap, and
// ends by itself when the stop is lost.
constexpr uint16_t kToneMs = 120;
constexpr uint32_t kToneRefreshMs = 50;
// A jump goes out at once, so that a pulsing effect keeps its edges. Small steps
// every few ms would stutter.
constexpr uint32_t kToneStepMs = 32;
constexpr int kToneStepDb = 2, kToneJumpDb = 4;
// 155..225 Hz is felt best, above that a tone is heard more than felt, and the
// trackpads ring at 135 and at 185..190 Hz. The pitch rises with the strength
// and jumps over that upper ring.
constexpr uint8_t kLowHz = 160, kLowSpan = 15, kHighHz = 200, kHighSpan = 20;
constexpr uint8_t kSplit = 50, kSplitHysteresis = 5; // strength of the jump
// The roughness of a motor
constexpr uint8_t kLfoHz = 20, kLfoDepth = 200;
// Full strength; the trackpads are weaker than the grips.
constexpr int kMaxDb = 9;
constexpr int8_t kCutDb = -128;

// 6 dB less for every halving.
int8_t tone_gain(uint8_t strength, uint16_t scale)
{
	uint32_t a = std::min<uint32_t>(65535u, strength * 65535u / 100u *
							scale / 200u);
	if (!a)
		return kCutDb;
	int gain = kMaxDb;
	while (a < 32768u) {
		a <<= 1;
		gain -= 6;
	}
	// 1 dB steps within the octave
	for (uint32_t step : { 36766u, 41252u, 46286u, 51933u, 58274u })
		if (a < step)
			gain--;
	return static_cast<int8_t>(gain);
}

} // namespace

void RumblePlayer::apply(const uint8_t *d, uint16_t len, uint32_t now_ms)
{
	if (len < 8 || d[0] != 0)
		return;
	if (d[6] == 0) { // no duration: all motors off, whatever the mask
		stop();
		return;
	}
	// Mask bit and strength byte of motors_[i]
	constexpr uint8_t kMask[] = { 0x02, 0x01, 0x08, 0x04 };
	constexpr uint8_t kStrength[] = { 4, 5, 2, 3 };
	for (int i = 0; i < 4; i++) {
		if (!(d[1] & kMask[i]))
			continue;
		Motor &m = motors_[i];
		m.target = std::min<uint8_t>(d[kStrength[i]], 100);
		m.on_ms = d[6] * 10u;
		m.off_ms = d[7] * 10u;
		m.repeat = len >= 9 ? d[8] : 0;
		m.pause = false;
		m.since_ms = now_ms;
		changed_ = true;
	}
}

void RumblePlayer::stop()
{
	for (Motor &m : motors_)
		m = Motor{};
	changed_ = true;
}

bool RumblePlayer::tick(uint32_t now_ms, GipRumble &out)
{
	for (Motor &m : motors_) {
		if (!m.target ||
		    now_ms - m.since_ms < (m.pause ? m.off_ms : m.on_ms))
			continue;
		m.since_ms = now_ms;
		if (m.pause) {
			m.pause = false;
			changed_ = true;
		} else if (!m.repeat) {
			m.target = 0;
			changed_ = true;
		} else {
			m.repeat--;
			m.pause = m.off_ms > 0;
			changed_ |= m.pause;
		}
	}
	const auto level = [](const Motor &m) -> uint8_t {
		return m.pause ? 0 : m.target;
	};
	out.left = level(motors_[0]);
	out.right = level(motors_[1]);
	out.left_trigger = level(motors_[2]);
	out.right_trigger = level(motors_[3]);
	const bool changed = changed_;
	changed_ = false;
	return changed;
}

bool TriggerTone::tick(uint8_t side, uint8_t strength, uint16_t scale,
		       uint32_t now_ms, uint8_t out[kLength])
{
	uint16_t ms = kToneMs;
	uint8_t hz = kLowHz, lfo_hz = 0, lfo_depth = 0;
	if (strength) {
		const int8_t gain = tone_gain(strength, scale);
		const uint32_t since = now_ms - sent_ms_;
		const int step = gain > gain_ ? gain - gain_ : gain_ - gain;
		if (on_ && step < kToneJumpDb &&
		    !(step >= kToneStepDb && since >= kToneStepMs) &&
		    since < kToneRefreshMs)
			return false;
		high_ = strength >=
			kSplit - (on_ && high_ ? kSplitHysteresis : 0);
		const uint8_t over = strength > kSplit ? strength - kSplit : 0;
		hz = high_ ? kHighHz + over * kHighSpan / (100 - kSplit) :
			     kLowHz + strength * kLowSpan / kSplit;
		lfo_hz = kLfoHz + strength / 5;
		lfo_depth = kLfoDepth;
		on_ = true;
		gain_ = gain;
		sent_ms_ = now_ms;
	} else {
		if (!on_)
			return false;
		on_ = false;
		gain_ = kCutDb;
		ms = 30;
	}
	out[0] = side;
	out[1] = static_cast<uint8_t>(gain_);
	out[2] = hz;
	out[3] = 0;
	out[4] = static_cast<uint8_t>(ms);
	out[5] = static_cast<uint8_t>(ms >> 8);
	out[6] = lfo_hz;
	out[7] = 0;
	out[8] = lfo_depth;
	return true;
}

} // namespace seriouspuck

#endif
