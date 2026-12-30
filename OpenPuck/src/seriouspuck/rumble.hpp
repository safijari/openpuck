#pragma once
// The console's rumble commands (GIP 0x09) played out over time, and its two
// trigger motors as tones for the trackpads: the Steam Controller has no motors
// in the triggers. Follows gip_proto.h and gip_pad_tone.h of OpenPuck PR #369.
#include <cstdint>

namespace seriouspuck
{

// Motor strengths 0..100.
struct GipRumble {
	uint8_t left_trigger = 0, right_trigger = 0, left = 0, right = 0;
};

// A command starts only the motors in its mask, for a limited time, and may
// repeat; nothing tells the controller to stop afterwards.
class RumblePlayer {
    public:
	void apply(const uint8_t *payload, uint16_t len, uint32_t now_ms);
	void stop();
	// Call every loop. True when the strengths in `out` changed.
	bool tick(uint32_t now_ms, GipRumble &out);

    private:
	struct Motor {
		uint8_t target = 0; // 0 = finished
		uint8_t repeat = 0;
		uint16_t on_ms = 0, off_ms = 0;
		bool pause = false;
		uint32_t since_ms = 0;
	};
	Motor motors_[4]; // left, right, left trigger, right trigger
	bool changed_ = false;
};

// One trackpad's tone, kept in step with the trigger motor of its side.
class TriggerTone {
    public:
	// OUTPUT 0x83: [side][gain dB][Hz u16][ms u16][LFO Hz u16][LFO depth]
	static constexpr uint8_t kLength = 9;

	// side 0 = left. `scale` is the rumble strength in percent, 200 = default.
	// Returns true when `out` holds a report to send; strength 0 ends a
	// playing tone, once.
	bool tick(uint8_t side, uint8_t strength, uint16_t scale,
		  uint32_t now_ms, uint8_t out[kLength]);
	// Another controller took over; what this one plays ends by itself.
	void forget()
	{
		*this = TriggerTone{};
	}

    private:
	bool on_ = false;
	bool high_ = false;
	int8_t gain_ = 0;
	uint32_t sent_ms_ = 0;
};

} // namespace seriouspuck
