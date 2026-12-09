#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

namespace seriouspuck
{

constexpr uint8_t kVersion = 1;
// Bridge firmware compatibility level, reported in HostStatus. Raise it whenever the meaning of a
// frame changes, so the panel can flag an nRF and an RP2040 built from incompatible sources.
constexpr uint8_t kLinkRevision = 1;
constexpr uint32_t kDefaultBaud = 1000000;
constexpr std::size_t kHeaderSize = 6;
constexpr std::size_t kCrcSize = 2;
constexpr std::size_t kMaxGipSize = 64; // one USB full-speed interrupt packet
// Revision 0 bridges send the first 5 bytes only.
constexpr std::size_t kHostStatusPayloadSize = 6;
constexpr std::size_t kHostStatusPayloadSizeV0 = 5;
constexpr std::size_t kKeyboardPayloadSize = 7;
constexpr std::size_t kMousePayloadSize = 6;
constexpr std::size_t kCommandPayloadSize = 1;
// Largest raw (decoded) frame: header + largest payload (a GIP packet) + CRC.
constexpr std::size_t kMaxRawFrame = kHeaderSize + kMaxGipSize + kCrcSize;
// Largest encoded frame: COBS overhead (1 byte per 254) + terminator.
constexpr std::size_t kMaxEncodedFrame = kMaxRawFrame + kMaxRawFrame / 254 + 2;

// Types 1..3 belonged to the GP2040-CE prototype and are no longer valid.
enum class MessageType : uint8_t {
	// nRF -> RP2040: raw GIP packet for the Xbox controller (console auth)
	GipToPad = 16,
	// RP2040 -> nRF: raw GIP packet from the Xbox controller
	GipFromPad = 17,
	HostStatus = 18, // RP2040 -> nRF: what is plugged into the USB host
	Keyboard = 19, // RP2040 -> nRF: boot keyboard report
	Mouse = 20, // RP2040 -> nRF: mouse movement since the previous frame
	Command = 21, // nRF -> RP2040: BridgeCommand
};

// Steam Controller button bits of Input (mapper input, not sent over the UART).
enum Button : uint32_t {
	A = 1u << 0,
	B = 1u << 1,
	X = 1u << 2,
	Y = 1u << 3,
	LB = 1u << 4,
	RB = 1u << 5,
	L3 = 1u << 6,
	R3 = 1u << 7,
	Menu = 1u << 8,
	View = 1u << 9,
	DpadUp = 1u << 10,
	DpadDown = 1u << 11,
	DpadLeft = 1u << 12,
	DpadRight = 1u << 13,
	L4 = 1u << 14,
	L5 = 1u << 15,
	R4 = 1u << 16,
	R5 = 1u << 17,
	LPadClick = 1u << 18,
	RPadClick = 1u << 19,
	LPadTouch = 1u << 20,
	RPadTouch = 1u << 21,
	LTClick = 1u << 22,
	RTClick = 1u << 23,
	LGripTouch = 1u << 24,
	RGripTouch = 1u << 25,
	Guide = 1u << 26,
};

// Bits of HostStatus::flags.
enum HostFlag : uint8_t {
	PadMounted = 1u << 0, // an Xbox One / Series controller is enumerated
	PadReady =
		// the controller answered and was powered on: auth can be relayed
	1u << 1,
	KeyboardMounted = 1u << 2,
	MouseMounted = 1u << 3,
};

enum class BridgeCommand : uint8_t {
	Hello = 1, // ask the RP2040 for a HostStatus frame now
	// reboot the RP2040 into its USB bootloader (firmware update)
	RebootBootsel = 2,
	ResetPad = 3, // re-run the controller start-up (announce / power on)
};

struct Gip {
	uint8_t len = 0;
	uint8_t data[kMaxGipSize]{};
};

struct HostStatus {
	uint8_t flags = 0;
	uint16_t pad_vid = 0, pad_pid = 0;
	uint8_t link_revision = kLinkRevision; // 0 from bridges predating it
};

struct KeyboardReport {
	uint8_t modifiers = 0; // HID boot keyboard modifier bits
	uint8_t keys[6]{}; // HID usage codes, 0 = none
};

struct MouseReport {
	uint8_t buttons = 0; // bit 0 left, 1 right, 2 middle, 3 back, 4 forward
	// counts since the previous Mouse frame (+y down)
	int16_t dx = 0, dy = 0;
	int8_t wheel = 0;
};

// One Steam Controller report as the mapper consumes it.
struct Input {
	uint32_t buttons = 0;
	int16_t lx = 0, ly = 0, rx = 0, ry = 0;
	uint16_t lt = 0, rt = 0;
	int16_t lpad_x = 0, lpad_y = 0, lpad_pressure = 0;
	int16_t rpad_x = 0, rpad_y = 0, rpad_pressure = 0;
	int16_t gyro_x = 0, gyro_y = 0, gyro_z = 0;
	int16_t accel_x = 0, accel_y = 0, accel_z = 0;
	// sender's clock; only differences are meaningful
	uint32_t timestamp_us = 0;
};

struct Packet {
	MessageType type = MessageType::Command;
	uint16_t sequence = 0;
	Gip gip{};
	HostStatus host{};
	KeyboardReport keyboard{};
	MouseReport mouse{};
	BridgeCommand command = BridgeCommand::Hello;
};

// Wire format is [COBS(header + payload + CRC16)][0]. Integers are little-endian.
// CRC-16/CCITT-FALSE covers the header and payload.
//
// Returns the number of bytes written (including the terminating 0), or 0 when
// the packet type is unknown or `capacity` is smaller than the encoded frame.
// A buffer of kMaxEncodedFrame bytes always fits.
std::size_t encode(const Packet &packet, uint8_t *out, std::size_t capacity);

class Decoder {
    public:
	// Feed one received byte. Returns true when `packet` was filled with a valid frame.
	bool push(uint8_t byte, Packet &packet);
	void reset();

	// Frames rejected because of COBS, CRC, version, type or length errors.
	uint32_t bad_frames() const
	{
		return bad_frames_;
	}
	// Frames inferred lost from gaps in the sequence number (wraps are handled).
	uint32_t lost_frames() const
	{
		return lost_frames_;
	}

    private:
	std::array<uint8_t, kMaxEncodedFrame> buffer_{};
	std::size_t size_ = 0;
	bool dropping_ = false;
	bool have_sequence_ = false;
	uint16_t last_sequence_ = 0;
	uint32_t bad_frames_ = 0;
	uint32_t lost_frames_ = 0;
};

} // namespace seriouspuck
