// gip_pad_tone.h -- impulse triggers of the Xbox Series X mode, played on the
// trackpads: the Steam Controller has no trigger motors, and the grips carry
// the main motors. Each trigger motor is an OUTPUT 0x83 tone on the trackpad of
// its side. Pure C++: tests/gip runs it.
#pragma once
#include <stdint.h>

// OUTPUT 0x83 [side][gain dB][Hz u16][ms u16][LFO Hz u16][LFO depth]; side 0 is
// the left trackpad, 1 the right one
#define GIP_TONE_LEN 9u
// A tone lasts GIP_TONE_MS and is refreshed well before that, so neither a lost
// stop strands one nor a lost refresh leaves a gap
#define GIP_TONE_MS 120u
#define GIP_TONE_REFRESH_MS 50u
// A jump up or down goes out at once, so a pulsing effect (ABS) keeps its edges;
// smaller changes at most this often, because steps every few ms stutter
#define GIP_TONE_STEP_MS 32u
#define GIP_TONE_STEP_DB 2
#define GIP_TONE_JUMP_DB 4
// Tuned by feel on a Steam Controller: 155..225 Hz is felt best (above that a
// tone is heard more than felt), but the trackpads ring at 135 and 185..190 Hz.
// The pitch rises with the strength and jumps over that upper ring.
// 160..175 Hz below the split, 200..220 Hz from there to full strength
#define GIP_TONE_LOW_HZ 160u
#define GIP_TONE_LOW_SPAN 15u
#define GIP_TONE_HIGH_HZ 200u
#define GIP_TONE_HIGH_SPAN 20u
#define GIP_TONE_SPLIT 50u // amplitude where the pitch jumps up
#define GIP_TONE_SPLIT_HYST 5u // and how far below it falls back
// The LFO gives the tone the roughness of a motor: 20..40 Hz, rising with the
// strength
#define GIP_TONE_LFO_HZ 20u
#define GIP_TONE_LFO_DEPTH 200u
// Full strength; the trackpads are weaker than the grips
#define GIP_TONE_MAX_DB 9
// ends a playing tone within ~25..50 ms
#define GIP_TONE_CUT_DB (-128)

struct GipPadTone {
	bool on;
	bool high; // above the pitch split
	int8_t gain;
	unsigned long sentMs;
};

// Tone level for a motor at amp (1..100) and the rumble strength in percent
// (200 = the default): 6 dB less for every halving.
static inline int8_t gipToneGain(uint8_t amp, uint16_t scalePct)
{
	uint32_t a = (uint32_t)amp * 65535u / 100u * scalePct / 200u;
	if (a > 65535u)
		a = 65535u;
	if (!a)
		return GIP_TONE_CUT_DB;
	int gain = GIP_TONE_MAX_DB;
	while (a < 32768u) {
		a <<= 1;
		gain -= 6;
	}
	// 1 dB steps within the octave
	static const uint16_t kStep[5] = { 36766, 41252, 46286, 51933, 58274 };
	for (uint8_t i = 0; i < 5; i++)
		if (a < kStep[i])
			gain--;
	return (int8_t)gain;
}

// Pitch for a motor at amp (1..100)
static inline uint8_t gipToneHz(GipPadTone *t, uint8_t amp)
{
	t->high = amp >= GIP_TONE_SPLIT -
				 (t->on && t->high ? GIP_TONE_SPLIT_HYST : 0u);
	if (!t->high)
		return (uint8_t)(GIP_TONE_LOW_HZ +
				 amp * GIP_TONE_LOW_SPAN / GIP_TONE_SPLIT);
	const uint8_t over = amp > GIP_TONE_SPLIT ? amp - GIP_TONE_SPLIT : 0;
	return (uint8_t)(GIP_TONE_HIGH_HZ +
			 over * GIP_TONE_HIGH_SPAN / (100u - GIP_TONE_SPLIT));
}

// Keeps the tone of one side (0 left, 1 right) in step with its motor. Returns
// true when p holds a frame to send. amp 0 cuts a playing tone, once.
static inline bool gipPadToneTick(GipPadTone *t, uint8_t side, uint8_t amp,
				  uint16_t scalePct, unsigned long nowMs,
				  uint8_t p[GIP_TONE_LEN])
{
	uint16_t ms = GIP_TONE_MS;
	uint8_t hz = GIP_TONE_LOW_HZ, lfoHz = 0, lfoDepth = 0;
	if (amp) {
		const int8_t gain = gipToneGain(amp, scalePct);
		const unsigned long since = nowMs - t->sentMs;
		const int step = gain > t->gain ? gain - t->gain :
						  t->gain - gain;
		if (t->on && step < GIP_TONE_JUMP_DB &&
		    !(step >= GIP_TONE_STEP_DB && since >= GIP_TONE_STEP_MS) &&
		    since < GIP_TONE_REFRESH_MS)
			return false;
		hz = gipToneHz(t, amp);
		lfoHz = (uint8_t)(GIP_TONE_LFO_HZ + amp / 5u);
		lfoDepth = GIP_TONE_LFO_DEPTH;
		t->on = true;
		t->gain = gain;
		t->sentMs = nowMs;
	} else {
		if (!t->on)
			return false;
		t->on = false;
		t->gain = GIP_TONE_CUT_DB;
		ms = 30;
	}
	p[0] = side;
	p[1] = (uint8_t)t->gain;
	p[2] = hz;
	p[3] = 0;
	p[4] = (uint8_t)ms;
	p[5] = (uint8_t)(ms >> 8);
	p[6] = lfoHz;
	p[7] = 0;
	p[8] = lfoDepth;
	return true;
}
