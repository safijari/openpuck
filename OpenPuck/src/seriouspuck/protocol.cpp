// On Arduino only in the SeriousPuck XS build (make xs-nrf, C++17).
#if !defined(ARDUINO) || SERIOUSPUCK
#include "protocol.hpp"

namespace seriouspuck
{
namespace
{

struct Writer {
	uint8_t *p;
	std::size_t n = 0;
	void u8(uint8_t v)
	{
		p[n++] = v;
	}
	void u16(uint16_t v)
	{
		u8(static_cast<uint8_t>(v));
		u8(static_cast<uint8_t>(v >> 8));
	}
	void i16(int16_t v)
	{
		u16(static_cast<uint16_t>(v));
	}
	void u32(uint32_t v)
	{
		u16(static_cast<uint16_t>(v));
		u16(static_cast<uint16_t>(v >> 16));
	}
};

struct Reader {
	const uint8_t *p;
	std::size_t n = 0;
	uint8_t u8()
	{
		return p[n++];
	}
	uint16_t u16()
	{
		const uint16_t lo = u8();
		return static_cast<uint16_t>(
			lo | (static_cast<uint16_t>(u8()) << 8));
	}
	int16_t i16()
	{
		return static_cast<int16_t>(u16());
	}
	uint32_t u32()
	{
		const uint32_t lo = u16();
		return lo | (static_cast<uint32_t>(u16()) << 16);
	}
};

uint16_t crc16(const uint8_t *data, std::size_t n)
{
	uint16_t crc = 0xffff;
	while (n--) {
		crc ^= static_cast<uint16_t>(*data++) << 8;
		for (int i = 0; i < 8; i++) {
			crc = (crc & 0x8000) ? static_cast<uint16_t>(
						       (crc << 1) ^ 0x1021) :
					       static_cast<uint16_t>(crc << 1);
		}
	}
	return crc;
}

std::size_t cobs_encode(const uint8_t *src, std::size_t n, uint8_t *dst,
			std::size_t cap)
{
	if (cap == 0)
		return 0;
	std::size_t code_pos = 0;
	std::size_t write = 1;
	uint8_t code = 1;
	for (std::size_t i = 0; i < n; i++) {
		if (src[i] == 0) {
			if (code_pos >= cap)
				return 0;
			dst[code_pos] = code;
			code_pos = write++;
			code = 1;
		} else {
			if (write >= cap)
				return 0;
			dst[write++] = src[i];
			if (++code == 0xff) {
				dst[code_pos] = code;
				code_pos = write++;
				code = 1;
			}
		}
	}
	if (code_pos >= cap || write >= cap)
		return 0;
	dst[code_pos] = code;
	dst[write++] = 0;
	return write;
}

bool cobs_decode(const uint8_t *src, std::size_t n, uint8_t *dst,
		 std::size_t cap, std::size_t &out_n)
{
	out_n = 0;
	std::size_t i = 0;
	while (i < n) {
		const uint8_t code = src[i++];
		if (code == 0 || i + code - 1 > n)
			return false;
		for (uint8_t j = 1; j < code; j++) {
			if (out_n >= cap)
				return false;
			dst[out_n++] = src[i++];
		}
		if (code != 0xff && i < n) {
			if (out_n >= cap)
				return false;
			dst[out_n++] = 0;
		}
	}
	return true;
}

// Header: version, type, sequence LE, payload length LE.
bool read_packet(const uint8_t *data, std::size_t n, Packet &p)
{
	if (n < kHeaderSize + kCrcSize || data[0] != kVersion)
		return false;
	const uint16_t expected = static_cast<uint16_t>(
		data[n - 2] | (static_cast<uint16_t>(data[n - 1]) << 8));
	if (crc16(data, n - kCrcSize) != expected)
		return false;

	const auto type = static_cast<MessageType>(data[1]);
	const uint16_t sequence = static_cast<uint16_t>(
		data[2] | (static_cast<uint16_t>(data[3]) << 8));
	const uint16_t len = static_cast<uint16_t>(
		data[4] | (static_cast<uint16_t>(data[5]) << 8));
	if (n != static_cast<std::size_t>(len) + kHeaderSize + kCrcSize)
		return false;

	Reader r{ data + kHeaderSize };
	if ((type == MessageType::GipToPad ||
	     type == MessageType::GipFromPad) &&
	    len >= 1 && len <= kMaxGipSize) {
		p.gip.len = static_cast<uint8_t>(len);
		for (uint16_t i = 0; i < len; i++)
			p.gip.data[i] = r.u8();
	} else if (type == MessageType::HostStatus &&
		   (len == kHostStatusPayloadSize ||
		    len == kHostStatusPayloadSizeV0)) {
		p.host.flags = r.u8();
		p.host.pad_vid = r.u16();
		p.host.pad_pid = r.u16();
		p.host.link_revision = len == kHostStatusPayloadSize ? r.u8() :
								       0;
	} else if (type == MessageType::Keyboard &&
		   len == kKeyboardPayloadSize) {
		p.keyboard.modifiers = r.u8();
		for (auto &k : p.keyboard.keys)
			k = r.u8();
	} else if (type == MessageType::Mouse && len == kMousePayloadSize) {
		p.mouse.buttons = r.u8();
		p.mouse.dx = r.i16();
		p.mouse.dy = r.i16();
		p.mouse.wheel = static_cast<int8_t>(r.u8());
	} else if (type == MessageType::Command && len == kCommandPayloadSize) {
		p.command = static_cast<BridgeCommand>(r.u8());
	} else {
		return false;
	}
	p.type = type;
	p.sequence = sequence;
	return true;
}

} // namespace

std::size_t encode(const Packet &p, uint8_t *out, std::size_t cap)
{
	uint8_t raw[kMaxRawFrame]{};
	Writer w{ raw };
	w.u8(kVersion);
	w.u8(static_cast<uint8_t>(p.type));
	w.u16(p.sequence);
	const std::size_t len_at = w.n;
	w.u16(0);
	const std::size_t payload_at = w.n;

	switch (p.type) {
	case MessageType::GipToPad:
	case MessageType::GipFromPad:
		if (p.gip.len == 0 || p.gip.len > kMaxGipSize)
			return 0;
		for (uint8_t i = 0; i < p.gip.len; i++)
			w.u8(p.gip.data[i]);
		break;
	case MessageType::HostStatus:
		w.u8(p.host.flags);
		w.u16(p.host.pad_vid);
		w.u16(p.host.pad_pid);
		w.u8(p.host.link_revision);
		break;
	case MessageType::Keyboard:
		w.u8(p.keyboard.modifiers);
		for (uint8_t k : p.keyboard.keys)
			w.u8(k);
		break;
	case MessageType::Mouse:
		w.u8(p.mouse.buttons);
		w.i16(p.mouse.dx);
		w.i16(p.mouse.dy);
		w.u8(static_cast<uint8_t>(p.mouse.wheel));
		break;
	case MessageType::Command:
		w.u8(static_cast<uint8_t>(p.command));
		break;
	default:
		return 0;
	}

	const auto len = static_cast<uint16_t>(w.n - payload_at);
	raw[len_at] = static_cast<uint8_t>(len & 0xff);
	raw[len_at + 1] = static_cast<uint8_t>(len >> 8);
	w.u16(crc16(raw, w.n));
	return cobs_encode(raw, w.n, out, cap);
}

void Decoder::reset()
{
	size_ = 0;
	dropping_ = false;
	have_sequence_ = false;
}

bool Decoder::push(uint8_t byte, Packet &packet)
{
	if (byte != 0) {
		if (dropping_)
			return false;
		if (size_ == buffer_.size()) {
			size_ = 0;
			dropping_ = true;
			bad_frames_++;
			return false;
		}
		buffer_[size_++] = byte;
		return false;
	}

	// Frame terminator.
	if (dropping_ || size_ == 0) {
		size_ = 0;
		dropping_ = false;
		return false;
	}
	uint8_t raw[kMaxRawFrame];
	std::size_t n = 0;
	const bool ok =
		cobs_decode(buffer_.data(), size_, raw, sizeof(raw), n) &&
		read_packet(raw, n, packet);
	size_ = 0;
	if (!ok) {
		bad_frames_++;
		return false;
	}
	if (have_sequence_) {
		const auto gap =
			static_cast<uint16_t>(packet.sequence - last_sequence_);
		if (gap > 1)
			lost_frames_ += gap - 1;
	}
	have_sequence_ = true;
	last_sequence_ = packet.sequence;
	return true;
}

} // namespace seriouspuck

#endif
