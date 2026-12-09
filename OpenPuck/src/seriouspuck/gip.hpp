#pragma once
// Xbox One / Series controller protocol (GIP) for the SeriousPuck USB bridge.
//
//   console <-USB-> GipDevice (nRF52840) <-UART-> GipHost (RP2040) <-USB host-> Xbox controller
//
// GipDevice is the controller the console sees: announce, descriptor, input reports, keep-alive,
// Guide button. GipHost starts the real controller (descriptor request, power on) so it can answer
// the console's authentication. Auth packets are relayed unchanged in both directions; the real
// controller produces the answers and their ACKs (the raw relay of GP2040-CE PR #1684).
//
// Both classes only exchange packets: the USB and UART glue lives in the firmware. The behaviour
// follows GP2040-CE's XBOneDriver.cpp / XBOneAuthUSBListener.cpp (MIT), console-tested there.
#include <cstdint>
#include <cstring>

#include "mapper.hpp"
#include "protocol.hpp"
#include "xgip_protocol.h"

namespace seriouspuck
{

struct GipPacket {
	uint8_t len = 0;
	uint8_t data[kMaxGipSize]{};

	void set(const uint8_t *src, uint16_t n)
	{
		len = static_cast<uint8_t>(n > kMaxGipSize ? kMaxGipSize : n);
		std::memcpy(data, src, len);
	}
};

template <int N> class GipQueue {
    public:
	bool push(const uint8_t *data, uint16_t len)
	{
		if (count_ == N || len == 0)
			return false;
		items_[(head_ + count_) % N].set(data, len);
		count_++;
		return true;
	}
	bool empty() const
	{
		return count_ == 0;
	}
	int size() const
	{
		return count_;
	}
	const GipPacket &front() const
	{
		return items_[head_];
	}
	void pop()
	{
		if (count_ == 0)
			return;
		head_ = (head_ + 1) % N;
		count_--;
	}
	void clear()
	{
		head_ = count_ = 0;
	}

    private:
	GipPacket items_[N];
	int head_ = 0;
	int count_ = 0;
};

// Rumble command from the console (GIP_CMD_RUMBLE), motor strengths 0..100.
struct GipRumble {
	uint8_t left_trigger = 0, right_trigger = 0, left = 0, right = 0;
};

class GipDevice {
    public:
	// The console opened the controller interface (after a USB reset / configuration).
	void reset(uint32_t now_ms);

	// Packet the console sent to the controller (interrupt OUT endpoint).
	void on_console_packet(const uint8_t *data, uint16_t len);
	// Packet from the real controller behind the bridge (auth answers and their ACKs).
	void on_pad_packet(const uint8_t *data, uint16_t len);
	// Whether the real controller is started and can answer authentication.
	void set_pad_ready(bool ready);

	// Advances announce / descriptor / auth. Call every loop.
	void tick(uint32_t now_ms);

	// The next packet for the console (interrupt IN endpoint), or nullptr. Call only when the
	// endpoint is free; call sent() once the packet was handed to USB.
	const GipPacket *next(uint32_t now_ms, const XboxState &state);
	void sent(uint32_t now_ms);

	// Auth packets for the real controller.
	GipQueue<24> &to_pad()
	{
		return to_pad_;
	}

	bool auth_completed() const
	{
		return auth_completed_;
	}
	// True once when the console tried to authenticate before the controller was ready: the
	// glue reconnects USB so the console starts again.
	bool take_reconnect_request();

	// Also send the console's rumble commands to the real controller.
	void set_forward_rumble(bool on)
	{
		forward_rumble_ = on;
	}
	bool rumble_changed() const
	{
		return rumble_changed_;
	}
	GipRumble take_rumble()
	{
		rumble_changed_ = false;
		return rumble_;
	}

	// For tests: Guide is sent as a separate "virtual key code" packet, not in the input report.
	static uint16_t input_report(const XboxState &state, uint8_t sequence,
				     uint8_t *out);

    private:
	enum class State : uint8_t {
		NotReady,
		ReadyAnnounce,
		WaitDescriptorRequest,
		SendDescriptor,
		SetupAuth,
		AuthDone
	};
	enum class Pending : uint8_t {
		None,
		Queue,
		Idle,
		KeepAlive,
		Guide,
		Input
	};

	void queue_descriptor();

	XGIPProtocol incoming_;
	XGIPProtocol outgoing_;
	GipQueue<32> to_console_;
	GipQueue<24> to_pad_;

	State state_ = State::NotReady;
	uint32_t announce_timer_ = 0;
	bool waiting_ack_ = false;
	uint32_t ack_start_ = 0;
	uint32_t last_queue_ms_ = 0;

	bool pad_ready_ = false;
	bool auth_passthrough_ = false;
	bool auth_completed_ = false;
	bool orphaned_ = false;
	bool reconnect_ = false;

	uint32_t keep_alive_ms_ = 0;
	uint8_t keep_alive_sequence_ = 1;
	bool guide_pressed_ = false;
	uint8_t keycode_sequence_ = 0;
	uint8_t report_counter_ = 0;
	uint8_t last_report_[kMaxGipSize]{};
	uint8_t last_report_len_ = 0;

	GipPacket current_{};
	Pending pending_ = Pending::None;
	uint8_t pending_sequence_ = 0;

	GipRumble rumble_{};
	bool rumble_changed_ = false;
	bool forward_rumble_ = false;
};

class GipHost {
    public:
	// A controller with the Xbox One interface (class 0xFF, subclass 0x47, protocol 0xD0) mounted.
	void mounted(uint32_t now_ms);
	void unmounted();
	bool is_mounted() const
	{
		return mounted_;
	}
	// Started (descriptor read, powered on): the console's auth can be relayed.
	bool ready() const
	{
		return ready_;
	}

	// Packet the controller sent (interrupt IN endpoint).
	void on_pad_packet(const uint8_t *data, uint16_t len);
	// Raw packet from the console (auth relay).
	void from_console(const uint8_t *data, uint16_t len);

	void tick(uint32_t now_ms);

	// The next packet for the controller (interrupt OUT endpoint), or nullptr; call sent() once
	// it was handed to USB.
	const GipPacket *next(uint32_t now_ms);
	void sent(uint32_t now_ms);

	// Packets for the nRF: auth answers, input reports and Guide key codes of the controller.
	GipQueue<24> &to_bridge()
	{
		return to_bridge_;
	}

    private:
	void queue_report(const uint8_t *data, uint16_t len)
	{
		reports_.push(data, len);
	}

	XGIPProtocol incoming_;
	XGIPProtocol outgoing_;
	GipQueue<24> relay_; // console -> controller, sent as soon as possible
	GipQueue<32> reports_; // our own start-up packets, 15 ms apart
	GipQueue<24> to_bridge_;
	bool mounted_ = false;
	bool ready_ = false;
	bool heard_ = false;
	bool kicked_ = false;
	uint32_t mount_ms_ = 0;
	uint32_t last_report_ms_ = 0;
	bool pending_relay_ = false;
	bool pending_report_ = false;
};

// Reads a controller's input report (GIP_INPUT_REPORT) into `out`; Guide is not part of it.
// Returns false for any other packet.
bool parse_input_report(const uint8_t *data, uint16_t len, XboxState &out);
// Reads a Guide button packet (GIP_VIRTUAL_KEYCODE). Returns false for any other packet.
bool parse_guide(const uint8_t *data, uint16_t len, bool &pressed);

} // namespace seriouspuck
