// GIP device (console side) and host (controller side). Packet contents and timing follow
// GP2040-CE (MIT, https://github.com/OpenStickCommunity/GP2040-CE): src/drivers/xbone/
// XBOneDriver.cpp, XBOneAuthUSBListener.cpp and headers/drivers/xbone/XBOneDescriptors.h.
// Licence and attribution: NOTICE.md in this directory.
// On Arduino only in the SeriousPuck XS build (make xs-nrf, C++17).
#if !defined(ARDUINO) || SERIOUSPUCK
#include "gip.hpp"

#include <algorithm>

namespace seriouspuck
{
namespace
{

// Also the interval at which MS-GIPUSB has the device repeat the announcement
// until the host answers.
constexpr uint32_t kAnnounceDelayMs = 500;
constexpr uint32_t kAckTimeoutMs = 2000;
// device: queued packets (descriptor chunks) apart
constexpr uint32_t kQueueIntervalMs = 35;
constexpr uint32_t kKeepAliveMs = 15000;
constexpr uint8_t kNeedsAck = 0x10; // flags byte of the header
constexpr uint32_t kGuideRetryMs = 40;
constexpr uint8_t kGuideTries = 5;
constexpr uint32_t kHostReportIntervalMs = 15;
constexpr uint32_t kHostAnnounceTimeoutMs = 250;
constexpr uint32_t kPadResetTimeoutMs = 3000;
// Long enough for the reset at standby, which lights it again.
constexpr uint32_t kPadDarkDelayMs = 5000;
// The console may still send something while it shuts down.
constexpr uint32_t kConsoleOffQuietMs = 2000;
// The port stays suspended until a console that was woken has booted.
constexpr uint32_t kConsoleBootMs = 30000;
// A console that does enumerate again after standby has done so by then.
constexpr uint32_t kReopenTimeoutMs = 3000;
constexpr uint32_t kAuthTimeoutMs = 15000;
constexpr uint8_t kAuthRetries = 3;
// Several announcements long. The retries span the console's start-up.
constexpr uint32_t kAnswerTimeoutMs = 6000;
constexpr uint8_t kWakeRetries = 10;

// Auth finished: the console sends GIP_AUTH with data 01 00 (01 07 = failed).
constexpr uint8_t kAuthReady[] = { 0x01, 0x00 };

constexpr uint8_t kAnnounce[] = {
	0x00, 0x2a, 0x00, 0xff, 0xff, 0xff, 0x00, 0x00, 0xdf, 0x33,
	0x14, 0x00, 0x01, 0x00, 0x01, 0x00, 0x17, 0x01, 0x02, 0x00,
	0x01, 0x00, 0x01, 0x00, 0x01, 0x00, 0x01, 0x00,
};

constexpr uint8_t kDescriptor[] = {
	0x10, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
	0x00, 0x00, 0xCA, 0x00, 0x8B, 0x00, 0x16, 0x00, 0x1F, 0x00, 0x20, 0x00,
	0x27, 0x00, 0x2D, 0x00, 0x4A, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
	0x00, 0x00, 0x02, 0x01, 0x00, 0x00, 0x00, 0x01, 0x00, 0x01, 0x00, 0x00,
	0x06, 0x01, 0x02, 0x03, 0x04, 0x06, 0x07, 0x05, 0x01, 0x04, 0x05, 0x06,
	0x0A, 0x01, 0x1A, 0x00, 0x57, 0x69, 0x6E, 0x64, 0x6F, 0x77, 0x73, 0x2E,
	0x58, 0x62, 0x6F, 0x78, 0x2E, 0x49, 0x6E, 0x70, 0x75, 0x74, 0x2E, 0x47,
	0x61, 0x6D, 0x65, 0x70, 0x61, 0x64, 0x04, 0x56, 0xFF, 0x76, 0x97, 0xFD,
	0x9B, 0x81, 0x45, 0xAD, 0x45, 0xB6, 0x45, 0xBB, 0xA5, 0x26, 0xD6, 0x2C,
	0x40, 0x2E, 0x08, 0xDF, 0x07, 0xE1, 0x45, 0xA5, 0xAB, 0xA3, 0x12, 0x7A,
	0xF1, 0x97, 0xB5, 0xE7, 0x1F, 0xF3, 0xB8, 0x86, 0x73, 0xE9, 0x40, 0xA9,
	0xF8, 0x2F, 0x21, 0x26, 0x3A, 0xCF, 0xB7, 0xFE, 0xD2, 0xDD, 0xEC, 0x87,
	0xD3, 0x94, 0x42, 0xBD, 0x96, 0x1A, 0x71, 0x2E, 0x3D, 0xC7, 0x7D, 0x02,
	0x17, 0x00, 0x20, 0x20, 0x00, 0x01, 0x00, 0x10, 0x00, 0x00, 0x00, 0x00,
	0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x17,
	0x00, 0x09, 0x3C, 0x00, 0x01, 0x00, 0x08, 0x00, 0x00, 0x00, 0x00, 0x00,
	0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
};

// Input report payload before authentication.
constexpr uint8_t kIdle[] = {
	0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xff, 0xff, 0x00, 0x00, 0xff,
	0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
	0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
};

constexpr uint8_t kGuideOn[] = { 0x01, 0x5b };
constexpr uint8_t kGuideOff[] = { 0x00, 0x5b };
constexpr uint8_t kStatusLength = 4;

// Controller start-up (host side).
constexpr uint8_t kPowerOn[] = {
	0x06, 0x62, 0x45, 0xb8, 0x77, 0x26, 0x2c, 0x55,
	0x53, 0x00, 0x00, 0x00, 0x00, 0x00, 0x1f,
};
constexpr uint8_t kPowerOnSingle[] = { 0x00 };
constexpr uint8_t kLedOn[] = {
	0x00,
	0x01,
	0x14,
};
// Power mode "off" of GIP command 0x05, as Linux xone names it (0 = on, 1 = sleep, 7 = reset).
constexpr uint8_t kPowerOffMode = 0x04;
// Sent when the focus moves between a game and the guide.
constexpr uint8_t kPowerQuiesceMode = 0x05;
constexpr uint8_t kRumbleOn[] = {
	0x00, 0x0f, 0x00, 0x00, 0x00, 0x00, 0xff, 0x00, 0xeb,
};
constexpr uint8_t kDescriptorRequest[] = { GIP_DEVICE_DESCRIPTOR, 0x20, 0x01,
					   0x00 };

// as GP2040-CE: 14 bytes of state + 18 reserved
constexpr uint16_t kInputPayload = 32;

void header(uint8_t *out, uint8_t command, bool internal, uint8_t sequence,
	    uint8_t length)
{
	out[0] = command;
	// client 0, no ACK, internal flag in bit 5
	out[1] = internal ? 0x20 : 0x00;
	out[2] = sequence;
	out[3] = length;
}

uint8_t next_sequence(uint8_t s)
{
	return s == 0xFF ? 1 : static_cast<uint8_t>(s + 1);
}

// Generates the next packet first, then reads its length (one expression would leave the order of
// the two calls unspecified).
template <typename Queue> void push_generated(Queue &q, XGIPProtocol &x)
{
	const uint8_t *packet = x.generatePacket();
	q.push(packet, x.getPacketLength());
}

template <typename Queue> void push_ack(Queue &q, XGIPProtocol &x)
{
	const uint8_t *packet = x.generateAckPacket();
	q.push(packet, x.getPacketLength());
}

} // namespace

// ---------------------------------------------------------------- GipDevice

uint8_t gip_status(uint8_t percent, bool charging, bool cells)
{
	constexpr uint8_t kCells = 1u << 2, kRechargeable = 2u << 2,
			  kCharging = 1u << 4;
	if (!percent)
		return kStatusNoBattery;
	const uint8_t level = percent <= 10 ? 0 :
			      percent <= 35 ? 1 :
			      percent <= 70 ? 2 :
					      3;
	if (cells)
		return kStatusNoBattery | kCells | level;
	return kStatusNoBattery | kRechargeable | level |
	       (charging ? kCharging : 0);
}

uint16_t GipDevice::input_report(const XboxState &s, uint8_t sequence,
				 uint8_t *out)
{
	header(out, GIP_INPUT_REPORT, false, sequence, kInputPayload);
	std::memset(out + 4, 0, kInputPayload);
	const uint32_t b = s.buttons;
	out[4] = static_cast<uint8_t>(
		((b & XboxMenu) ? 0x04 : 0) | ((b & XboxView) ? 0x08 : 0) |
		((b & XboxA) ? 0x10 : 0) | ((b & XboxB) ? 0x20 : 0) |
		((b & XboxX) ? 0x40 : 0) | ((b & XboxY) ? 0x80 : 0));
	out[5] = static_cast<uint8_t>(
		((b & XboxDpadUp) ? 0x01 : 0) |
		((b & XboxDpadDown) ? 0x02 : 0) |
		((b & XboxDpadLeft) ? 0x04 : 0) |
		((b & XboxDpadRight) ? 0x08 : 0) | ((b & XboxLB) ? 0x10 : 0) |
		((b & XboxRB) ? 0x20 : 0) | ((b & XboxL3) ? 0x40 : 0) |
		((b & XboxR3) ? 0x80 : 0));
	const uint16_t lt = s.lt >> 6, rt = s.rt >> 6; // 10-bit triggers
	// +y up, as on the wire
	const int16_t axes[] = { s.lx, s.ly, s.rx, s.ry };
	out[6] = static_cast<uint8_t>(lt);
	out[7] = static_cast<uint8_t>(lt >> 8);
	out[8] = static_cast<uint8_t>(rt);
	out[9] = static_cast<uint8_t>(rt >> 8);
	for (int i = 0; i < 4; i++) {
		out[10 + 2 * i] = static_cast<uint8_t>(axes[i]);
		out[11 + 2 * i] = static_cast<uint8_t>(
			static_cast<uint16_t>(axes[i]) >> 8);
	}
	// Share: the console function map interface in kDescriptor puts it in the first of the 18
	// bytes after the gamepad state. Hosts find it by counting 18 bytes back from the packet's
	// end, so kInputPayload must not change.
	out[18] = (b & XboxShare) ? 0x01 : 0x00;
	return 4 + kInputPayload;
}

void GipDevice::reset(uint32_t now_ms)
{
	incoming_.reset();
	outgoing_.reset();
	to_console_.clear();
	to_pad_.clear();
	state_ = State::ReadyAnnounce;
	announce_timer_ = now_ms;
	announce_serial_ = now_ms;
	waiting_ack_ = false;
	auth_passthrough_ = false;
	auth_completed_ = false;
	keep_alive_ms_ = now_ms;
	status_sent_ = kStatusNoBattery;
	system_sequence_ = 1;
	guide_pressed_ = false;
	// A press from before the session, such as the one that woke the console,
	// is not meant for it.
	guide_wait_release_ = true;
	guide_unacked_ = false;
	report_counter_ = 0;
	last_report_len_ = 0;
	pending_ = Pending::None;
}

void GipDevice::set_pad_ready(bool ready)
{
	if (ready && !pad_ready_ && orphaned_ && !auth_completed_)
		reconnect_ = true;
	pad_ready_ = ready;
}

bool GipDevice::take_reconnect_request()
{
	if (!reconnect_)
		return false;
	reconnect_ = false;
	orphaned_ = false;
	incoming_.reset();
	to_pad_.clear();
	state_ = State::NotReady;
	waiting_ack_ = false;
	auth_passthrough_ = false;
	return true;
}

void GipDevice::queue_descriptor()
{
	outgoing_.reset();
	outgoing_.setAttributes(GIP_DEVICE_DESCRIPTOR, incoming_.getSequence(),
				1, 1, 0);
	outgoing_.setData(kDescriptor, sizeof(kDescriptor));
	state_ = State::SendDescriptor;
}

void GipDevice::on_console_packet(const uint8_t *data, uint16_t len)
{
	incoming_.parse(data, len);
	// The raw command byte: the parser drops packets it cannot reassemble.
	const uint8_t command = len > 0 ? data[0] : 0;

	if ((command == GIP_AUTH || command == GIP_FINAL_AUTH) && !pad_ready_)
		orphaned_ = true;

	// Auth traffic goes to the real controller unchanged; it produces the answers and ACKs.
	if (pad_ready_ && xbone_is_auth_packet(data, len)) {
		auth_passthrough_ = true;
		if ((command == GIP_AUTH || command == GIP_FINAL_AUTH) &&
		    !incoming_.getChunked() &&
		    incoming_.getDataLength() == sizeof(kAuthReady) &&
		    std::memcmp(incoming_.getData(), kAuthReady,
				sizeof(kAuthReady)) == 0) {
			auth_completed_ = true;
			state_ = State::AuthDone;
		}
		to_pad_.push(data, len);
		incoming_.reset();
		return;
	}

	if (incoming_.ackRequired()) {
		push_ack(to_console_, incoming_);
	}

	switch (command) {
	case GIP_POWER_MODE_DEVICE_CONFIG:
		if (incoming_.getDataLength() >= 1 &&
		    incoming_.getData()[0] == kPowerOffMode)
			power_off_ = true;
		if (incoming_.getDataLength() >= 1 &&
		    incoming_.getData()[0] == kPowerQuiesceMode) {
			rumble_ = GipRumble{};
			rumble_changed_ = true;
		}
		break;
	case GIP_ACK_RESPONSE:
		// byte 5: the acknowledged command
		if (len >= 6 && data[5] == GIP_VIRTUAL_KEYCODE)
			guide_unacked_ = false;
		waiting_ack_ = false;
		break;
	case GIP_DEVICE_DESCRIPTOR:
		queue_descriptor();
		break;
	case GIP_CMD_LED_ON:
		// Second player: the console turns the LED on instead of asking for the descriptor.
		if (state_ == State::WaitDescriptorRequest)
			queue_descriptor();
		break;
	case GIP_CMD_RUMBLE:
		if (incoming_.getDataLength() >= 6) {
			const uint8_t *d = incoming_.getData();
			rumble_.left_trigger = d[2];
			rumble_.right_trigger = d[3];
			rumble_.left = d[4];
			rumble_.right = d[5];
			rumble_changed_ = true;
			// Same command format on the real controller.
			if (forward_rumble_ && pad_ready_)
				to_pad_.push(data, len);
		}
		break;
	case GIP_AUTH:
	case GIP_FINAL_AUTH:
		if (incoming_.getDataLength() == sizeof(kAuthReady) &&
		    std::memcmp(incoming_.getData(), kAuthReady,
				sizeof(kAuthReady)) == 0) {
			auth_completed_ = true;
			state_ = State::AuthDone;
		}
		break;
	default:
		break;
	}
}

void GipDevice::on_pad_packet(const uint8_t *data, uint16_t len)
{
	if (xbone_is_auth_packet(data, len))
		to_console_.push(data, len);
}

void GipDevice::tick(uint32_t now_ms)
{
	if (waiting_ack_) {
		if (now_ms - ack_start_ < kAckTimeoutMs)
			return;
		waiting_ack_ = false;
	}
	switch (state_) {
	case State::ReadyAnnounce:
	case State::WaitDescriptorRequest:
		// A console waking up opens the interface before it listens, so a
		// single announcement gets lost.
		if (now_ms - announce_timer_ > kAnnounceDelayMs &&
		    to_console_.empty()) {
			uint8_t announce[sizeof(kAnnounce)];
			std::memcpy(announce, kAnnounce, sizeof(kAnnounce));
			// pseudo serial, as GP2040-CE; the same in every repeat, or
			// the console would see another controller each time
			announce[3] = static_cast<uint8_t>(announce_serial_);
			announce[4] =
				static_cast<uint8_t>(announce_serial_ >> 8);
			announce[5] =
				static_cast<uint8_t>(announce_serial_ >> 16);
			if (state_ == State::WaitDescriptorRequest)
				system_sequence_ =
					next_sequence(system_sequence_);
			announce_timer_ = now_ms;
			outgoing_.reset();
			outgoing_.setAttributes(GIP_ANNOUNCE, system_sequence_,
						1, 0, 0);
			outgoing_.setData(announce, sizeof(announce));
			push_generated(to_console_, outgoing_);
			state_ = State::WaitDescriptorRequest;
		}
		break;
	case State::SendDescriptor:
		if (to_console_.size() < 30) {
			push_generated(to_console_, outgoing_);
			if (outgoing_.endOfChunk())
				state_ = State::SetupAuth;
			if (outgoing_.getPacketAck()) {
				waiting_ack_ = true;
				ack_start_ = now_ms;
			}
		}
		break;
	default:
		break;
	}
}

const GipPacket *GipDevice::next(uint32_t now_ms, const XboxState &state)
{
	pending_ = Pending::None;
	if (!(state.buttons & XboxGuide))
		guide_wait_release_ = false;
	if (!to_console_.empty() &&
	    (auth_passthrough_ || now_ms - last_queue_ms_ > kQueueIntervalMs)) {
		current_ = to_console_.front();
		pending_ = Pending::Queue;
		return &current_;
	}
	if (state_ == State::NotReady || state_ == State::ReadyAnnounce)
		return nullptr;

	if (!auth_completed_) {
		header(current_.data, GIP_INPUT_REPORT, false, report_counter_,
		       kInputPayload);
		std::memcpy(current_.data + 4, kIdle, sizeof(kIdle));
		current_.len = 4 + kInputPayload;
		pending_ = Pending::Idle;
		return &current_;
	}

	if (now_ms - keep_alive_ms_ > kKeepAliveMs || status_ != status_sent_) {
		pending_sequence_ = next_sequence(system_sequence_);
		header(current_.data, GIP_KEEPALIVE, true, pending_sequence_,
		       kStatusLength);
		std::memset(current_.data + 4, 0, kStatusLength);
		current_.data[4] = status_;
		current_.len = 4 + kStatusLength;
		pending_ = Pending::KeepAlive;
		return &current_;
	}

	const bool guide = (state.buttons & XboxGuide) && !guide_wait_release_;
	// The console was seen missing about every third Guide packet. A missed
	// release makes a short press count as held, so ask for an ACK, as the
	// Xbox One S controller does, and repeat the state until it comes.
	const bool repeat = guide_unacked_ && guide_tries_ < kGuideTries &&
			    now_ms - guide_ms_ > kGuideRetryMs;
	if (guide != guide_pressed_ || repeat) {
		pending_sequence_ = next_sequence(system_sequence_);
		header(current_.data, GIP_VIRTUAL_KEYCODE, true,
		       pending_sequence_, 2);
		current_.data[1] |= kNeedsAck;
		std::memcpy(current_.data + 4, guide ? kGuideOn : kGuideOff, 2);
		current_.len = 6;
		pending_ = Pending::Guide;
		return &current_;
	}

	pending_sequence_ = next_sequence(report_counter_);
	current_.len = static_cast<uint8_t>(
		input_report(state, pending_sequence_, current_.data));
	if (last_report_len_ == current_.len &&
	    std::memcmp(last_report_ + 4, current_.data + 4,
			current_.len - 4) == 0) {
		return nullptr; // unchanged: the console keeps the last state
	}
	pending_ = Pending::Input;
	return &current_;
}

void GipDevice::sent(uint32_t now_ms)
{
	switch (pending_) {
	case Pending::Queue:
		to_console_.pop();
		last_queue_ms_ = now_ms;
		break;
	case Pending::KeepAlive:
		keep_alive_ms_ = now_ms;
		status_sent_ = current_.data[4];
		system_sequence_ = pending_sequence_;
		break;
	case Pending::Guide:
		system_sequence_ = pending_sequence_;
		if (guide_pressed_ != (current_.data[4] != 0)) {
			guide_pressed_ = !guide_pressed_;
			guide_tries_ = 0;
		}
		guide_tries_++;
		guide_unacked_ = true;
		guide_ms_ = now_ms;
		break;
	case Pending::Input:
		report_counter_ = pending_sequence_;
		std::memcpy(last_report_, current_.data, current_.len);
		last_report_len_ = current_.len;
		break;
	default:
		break;
	}
	pending_ = Pending::None;
}

// ---------------------------------------------------------------- GipHost

void GipHost::mounted(uint32_t now_ms)
{
	incoming_.reset();
	outgoing_.reset();
	relay_.clear();
	reports_.clear();
	to_bridge_.clear();
	mounted_ = true;
	ready_ = false;
	heard_ = false;
	kicked_ = false;
	mount_ms_ = now_ms;
	pending_relay_ = pending_report_ = false;
}

void GipHost::unmounted()
{
	mounted_ = false;
	ready_ = false;
	relay_.clear();
	reports_.clear();
	incoming_.reset();
	outgoing_.reset();
}

void GipHost::from_console(const uint8_t *data, uint16_t len)
{
	if (mounted_)
		relay_.push(data, len);
}

void GipHost::on_pad_packet(const uint8_t *data, uint16_t len)
{
	if (!mounted_)
		return;
	if (xbone_is_auth_packet(data, len)) {
		to_bridge_.push(data, len);
		return;
	}

	incoming_.parse(data, len);
	if (!incoming_.validate()) {
		incoming_.reset();
		return;
	}
	heard_ = true;

	if (incoming_.ackRequired()) {
		push_ack(reports_, incoming_);
	}

	switch (incoming_.getCommand()) {
	case GIP_ANNOUNCE:
		outgoing_.reset();
		outgoing_.setAttributes(GIP_DEVICE_DESCRIPTOR, 1, 1, false, 0);
		push_generated(reports_, outgoing_);
		break;
	case GIP_DEVICE_DESCRIPTOR:
		if (incoming_.endOfChunk() && !ready_) {
			outgoing_.reset();
			outgoing_.setAttributes(GIP_POWER_MODE_DEVICE_CONFIG, 2,
						1, false, 0);
			outgoing_.setData(kPowerOn, sizeof(kPowerOn));
			push_generated(reports_, outgoing_);

			outgoing_.reset();
			outgoing_.setAttributes(GIP_POWER_MODE_DEVICE_CONFIG, 3,
						1, false, 0);
			outgoing_.setData(kPowerOnSingle,
					  sizeof(kPowerOnSingle));
			push_generated(reports_, outgoing_);

			outgoing_.reset();
			outgoing_.setAttributes(GIP_CMD_LED_ON, 1, 0, false, 0);
			outgoing_.setData(kLedOn, sizeof(kLedOn));
			push_generated(reports_, outgoing_);

			outgoing_.reset();
			outgoing_.setAttributes(GIP_CMD_RUMBLE, 1, 0, false, 0);
			outgoing_.setData(kRumbleOn, sizeof(kRumbleOn));
			push_generated(reports_, outgoing_);
			ready_ = true;
		}
		break;
	case GIP_INPUT_REPORT:
	case GIP_VIRTUAL_KEYCODE:
		// The real controller can be played as well: the nRF merges its input.
		to_bridge_.push(data, len);
		break;
	default:
		break;
	}
}

void GipHost::tick(uint32_t now_ms)
{
	// Some controllers (PowerA, original Xbox One pad) never announce: ask for the descriptor.
	if (mounted_ && !heard_ && !kicked_ &&
	    now_ms - mount_ms_ > kHostAnnounceTimeoutMs) {
		kicked_ = true;
		queue_report(kDescriptorRequest, sizeof(kDescriptorRequest));
	}
}

const GipPacket *GipHost::next(uint32_t now_ms)
{
	pending_relay_ = pending_report_ = false;
	if (!mounted_)
		return nullptr;
	if (!relay_.empty()) {
		pending_relay_ = true;
		return &relay_.front();
	}
	if (!reports_.empty() &&
	    now_ms - last_report_ms_ > kHostReportIntervalMs) {
		pending_report_ = true;
		return &reports_.front();
	}
	return nullptr;
}

void GipHost::sent(uint32_t now_ms)
{
	if (pending_relay_)
		relay_.pop();
	if (pending_report_) {
		reports_.pop();
		last_report_ms_ = now_ms;
	}
	pending_relay_ = pending_report_ = false;
}

void PadRestart::status(bool ready)
{
	known_ = true;
	ready_ = ready;
	if (ready)
		waiting_ = false;
	else
		used_ = false;
}

PadRestart::Step PadRestart::take(uint32_t now_ms)
{
	if (waiting_ && now_ms - reset_ms_ > kPadResetTimeoutMs) {
		waiting_ = false;
		return Step::Retry;
	}
	if (!wanted_ || !known_)
		return Step::None;
	wanted_ = false;
	if (!ready_ || !used_)
		return Step::None;
	ready_ = used_ = false;
	waiting_ = true;
	reset_ms_ = now_ms;
	return Step::Reset;
}

void PadLight::power_off(uint32_t now_ms)
{
	off_ = true;
	off_ms_ = now_ms;
	waking_ = false;
}

void PadLight::waking(uint32_t now_ms)
{
	off_ = false;
	waking_ = true;
	waking_ms_ = now_ms;
}

void PadLight::console_packet(uint32_t now_ms)
{
	if (now_ms - off_ms_ > kConsoleOffQuietMs)
		off_ = false;
}

void PadLight::opened()
{
	off_ = false;
}

bool PadLight::dark(uint32_t now_ms, bool suspended)
{
	if (waking_ && now_ms - waking_ms_ > kConsoleBootMs)
		waking_ = false;
	if (waking_ || !(suspended || off_)) {
		gone_ = false;
		return false;
	}
	if (!gone_) {
		gone_ = true;
		gone_ms_ = now_ms;
	}
	return now_ms - gone_ms_ >= kPadDarkDelayMs;
}

void SessionGuard::opened(uint32_t now_ms)
{
	open_ = true;
	opened_ms_ = now_ms;
	resumed_ = powered_off_ = auth_running_ = answered_ = false;
}

void SessionGuard::answered()
{
	answered_ = true;
}

void SessionGuard::power_off(uint32_t now_ms)
{
	powered_off_ = true;
	power_off_ms_ = now_ms;
}

void SessionGuard::console_packet(uint32_t now_ms)
{
	// Right after the command the console is still shutting down.
	if (powered_off_ && now_ms - power_off_ms_ > kReopenTimeoutMs) {
		powered_off_ = false;
		resumed_ = true;
		resumed_ms_ = now_ms;
		wake_retries_ = kWakeRetries;
	}
}

void SessionGuard::auth_relayed()
{
	auth_running_ = true;
}

void SessionGuard::auth_completed()
{
	auth_running_ = false;
	auth_retries_ = 0;
	wake_retries_ = 0;
}

SessionGuard::Reason SessionGuard::tick(uint32_t now_ms, bool suspended)
{
	if (suspended) {
		was_suspended_ = true;
		resumed_ = false;
		// Time asleep is no stall.
		opened_ms_ = now_ms;
		return None;
	}
	if (was_suspended_) {
		was_suspended_ = false;
		resumed_ = open_;
		wake_retries_ = kWakeRetries;
		resumed_ms_ = now_ms;
	}
	if (resumed_ && now_ms - resumed_ms_ > kReopenTimeoutMs) {
		open_ = resumed_ = powered_off_ = auth_running_ = false;
		return Standby;
	}
	if (open_ && !answered_ && !resumed_ && wake_retries_ &&
	    now_ms - opened_ms_ > kAnswerTimeoutMs) {
		wake_retries_--;
		open_ = false;
		return Unanswered;
	}
	if (auth_running_ && now_ms - opened_ms_ > kAuthTimeoutMs) {
		auth_running_ = false;
		if (auth_retries_ >= kAuthRetries)
			return None;
		auth_retries_++;
		return AuthStalled;
	}
	return None;
}

bool parse_input_report(const uint8_t *data, uint16_t len, XboxState &out)
{
	if (len < 4 + 14 || data[0] != GIP_INPUT_REPORT)
		return false;
	const uint8_t *p = data + 4;
	XboxState s{};
	struct Bit {
		uint8_t byte, mask;
		uint32_t button;
	};
	static const Bit kBits[] = {
		{ 0, 0x04, XboxMenu },	   { 0, 0x08, XboxView },
		{ 0, 0x10, XboxA },	   { 0, 0x20, XboxB },
		{ 0, 0x40, XboxX },	   { 0, 0x80, XboxY },
		{ 1, 0x01, XboxDpadUp },   { 1, 0x02, XboxDpadDown },
		{ 1, 0x04, XboxDpadLeft }, { 1, 0x08, XboxDpadRight },
		{ 1, 0x10, XboxLB },	   { 1, 0x20, XboxRB },
		{ 1, 0x40, XboxL3 },	   { 1, 0x80, XboxR3 },
	};
	for (const Bit &b : kBits)
		if (p[b.byte] & b.mask)
			s.buttons |= b.button;
	auto u16 = [p](int i) {
		return static_cast<uint16_t>(p[i] | (p[i + 1] << 8));
	};
	auto widen = [](uint16_t v10) { // 10-bit trigger -> 16-bit
		if (v10 > 1023)
			v10 = 1023;
		return static_cast<uint16_t>((v10 << 6) | (v10 >> 4));
	};
	s.lt = widen(u16(2));
	s.rt = widen(u16(4));
	s.lx = static_cast<int16_t>(u16(6));
	s.ly = static_cast<int16_t>(u16(8));
	s.rx = static_cast<int16_t>(u16(10));
	s.ry = static_cast<int16_t>(u16(12));
	out = s;
	return true;
}

bool parse_guide(const uint8_t *data, uint16_t len, bool &pressed)
{
	if (len < 5 || data[0] != GIP_VIRTUAL_KEYCODE)
		return false;
	pressed = data[4] & 0x01;
	return true;
}

} // namespace seriouspuck

#endif
