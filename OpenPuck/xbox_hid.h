// xbox_hid.h -- Xbox Wireless Controller BLE HID reports: pure decode/encode.
//
// Report provenance (docs/XBOXBT.md §1): fw 5.x+ unified descriptor, and neither
// direction carries a report-ID byte. Input is the 16-byte notification on the HID
// Report characteristic (0x2A4D); output is the 8-byte rumble report written
// write-without-response to the same service's writable characteristic. Decoding
// lands in the same TB_*/PuckInput space rf_link fills for the Steam Controller, so
// every USB personality maps an Xbox pad with the per-mode remapping it already has.
#pragma once
#include <stdint.h>

#include "triton.h"

// The Share octet at the end is missing on models without the button.
#define XBOX_IN_MIN 15u
#define XBOX_IN_LEN 16u
#define XBOX_OUT_LEN 8u

// Per-axis stick deadzone, ~6% of the 0x7FFF half-scale. Xbox pads drift where the
// SC2 pads did not, so the decode eats the near-center noise the modes would
// otherwise forward as real input.
#define XBOX_STICK_DZ 2048

// A trigger at or past this 0..255 value sets the TB_L2/TB_R2 digital bit, matching
// the SC2 "full pull sets it" convention the mode builders already OR with the
// analog > SW_TRIG_ON check.
#define XBOX_TRIG_FULL 0xF0

// How long one rumble report plays, in 10 ms units (the field's maximum). A
// lost stop then ends by itself, and a host that streams rumble refreshes it.
#define XBOX_RUMBLE_SUSTAIN 255u

// Decode one input notification, fully writing *out (trackpad and IMU fields are
// zeroed except for resting gravity: the pad has neither, and sensor fusion in
// a host needs a plausible accelerometer). The Share button has no TB_* equivalent
// and is deliberately dropped; the Xbox guide maps to TB_STEAM and inherits its
// wake semantics but never the mode-switch chord (the CHORD_BACK4 bits are not
// reachable from this pad -- docs/XBOXBT.md §2).
// Y is flipped: HID counts down from the top, PuckInput up.
void xboxParseInput(const uint8_t *rep, PuckInput *out);

// Build output report 3 from motor amplitudes 0..255: low = the heavy
// low-frequency motor in the left grip, high = the light one in the right grip.
// The trigger motors are never driven. Both zero stops the motors.
void xboxBuildRumble(uint8_t *out, uint8_t low, uint8_t high);
// Three short pulses, to tell which pad is which.
void xboxBuildIdentify(uint8_t *out);

// Synthesize the Steam Controller's input report 0x45 from a decoded pad, for
// the modes that consume that report instead of g_in[].
#define XBOX_REP45_LEN 46u
void xboxBuildReport45(uint8_t *rep, uint8_t seq, const PuckInput *in);
