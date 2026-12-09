#include "seriouspuck/protocol.hpp"

#include <cstring>
#include <vector>

#include "check.hpp"

using namespace seriouspuck;

namespace
{

std::vector<uint8_t> encode_vec(const Packet &p)
{
	std::vector<uint8_t> buf(kMaxEncodedFrame);
	const std::size_t n = encode(p, buf.data(), buf.size());
	buf.resize(n);
	return buf;
}

bool feed(Decoder &d, const std::vector<uint8_t> &bytes, Packet &out)
{
	bool got = false;
	for (uint8_t b : bytes) {
		if (d.push(b, out))
			got = true;
	}
	return got;
}

// A GIP packet with zero bytes and every byte value class, to exercise COBS.
Packet sample_gip()
{
	Packet p;
	p.type = MessageType::GipFromPad;
	p.gip.len = 40;
	for (uint8_t i = 0; i < p.gip.len; i++)
		p.gip.data[i] = static_cast<uint8_t>(i % 3 ? i * 37 : 0);
	return p;
}

void test_roundtrip()
{
	Packet p = sample_gip();
	p.sequence = 0x1234;
	const auto bytes = encode_vec(p);
	CHECK(!bytes.empty());
	CHECK(bytes.size() <= kMaxEncodedFrame);
	CHECK_EQ(bytes.back(), 0);
	// No zero byte other than the terminator (COBS property).
	for (std::size_t i = 0; i + 1 < bytes.size(); i++)
		CHECK(bytes[i] != 0);

	Decoder d;
	Packet q;
	CHECK(feed(d, bytes, q));
	CHECK(q.type == MessageType::GipFromPad);
	CHECK_EQ(q.sequence, 0x1234);
	CHECK_EQ(q.gip.len, p.gip.len);
	CHECK_EQ(std::memcmp(q.gip.data, p.gip.data, p.gip.len), 0);
	CHECK_EQ(d.bad_frames(), 0u);
	CHECK_EQ(d.lost_frames(), 0u);
}

void test_all_zero_payload()
{
	Packet p;
	p.type = MessageType::Keyboard;
	const auto bytes = encode_vec(p);
	Decoder d;
	Packet q;
	CHECK(feed(d, bytes, q));
	CHECK(q.type == MessageType::Keyboard);
	CHECK_EQ(q.keyboard.modifiers, 0);
	CHECK_EQ(q.keyboard.keys[5], 0);
}

void test_retired_types_rejected()
{
	// Types 1..3 (prototype Input / Rumble / Status) are neither sent nor accepted.
	Packet p;
	uint8_t buf[kMaxEncodedFrame];
	for (uint8_t t = 1; t <= 3; t++) {
		p.type = static_cast<MessageType>(t);
		CHECK_EQ(encode(p, buf, sizeof buf), 0u);
	}
}

void test_corruption_rejected()
{
	auto bytes = encode_vec(sample_gip());
	Decoder d;
	Packet q;
	for (std::size_t i = 0; i + 1 < bytes.size(); i++) {
		auto bad = bytes;
		bad[i] ^= 0x55;
		if (bad[i] == 0)
			// keep framing intact, corrupt content only
			bad[i] = 0x01;
		CHECK(!feed(d, bad, q));
	}
	CHECK_EQ(d.bad_frames(), static_cast<uint32_t>(bytes.size() - 1));
	// A good frame still decodes afterwards.
	CHECK(feed(d, bytes, q));
}

void test_wrong_version_and_type()
{
	Packet p;
	p.type = static_cast<MessageType>(9);
	uint8_t buf[kMaxEncodedFrame];
	CHECK_EQ(encode(p, buf, sizeof buf), 0u);

	p.type = MessageType::Command;
	CHECK_EQ(encode(p, buf, 3), 0u); // too small
	CHECK(encode(p, buf, sizeof buf) > 0);
}

void test_resync_after_garbage()
{
	Decoder d;
	Packet q;
	// overflow without terminator
	std::vector<uint8_t> garbage(kMaxEncodedFrame + 50, 0x7f);
	CHECK(!feed(d, garbage, q));
	CHECK(!feed(d, { 0 }, q)); // terminator of the dropped frame
	Packet p;
	p.type = MessageType::Command;
	CHECK(feed(d, encode_vec(p), q));
}

void test_lost_frame_counter()
{
	Decoder d;
	Packet q;
	Packet p;
	p.type = MessageType::Command;
	p.sequence = 0xfffe;
	CHECK(feed(d, encode_vec(p), q));
	p.sequence = 0xffff;
	CHECK(feed(d, encode_vec(p), q));
	p.sequence = 0; // wrap, nothing lost
	CHECK(feed(d, encode_vec(p), q));
	CHECK_EQ(d.lost_frames(), 0u);
	p.sequence = 4; // 1, 2, 3 lost
	CHECK(feed(d, encode_vec(p), q));
	CHECK_EQ(d.lost_frames(), 3u);
}

void test_wire_layout()
{
	// Guard the documented layout: header 6 bytes, payload, CRC 2, little endian.
	Packet p;
	p.type = MessageType::HostStatus;
	p.sequence = 0x0201;
	p.host.flags = 0x0f;
	p.host.pad_vid = 0x045e;
	const auto bytes = encode_vec(p);
	// Decode COBS by hand for the first block: first byte is the code.
	CHECK_EQ(bytes[1], kVersion);
	CHECK_EQ(bytes[2], 18); // type HostStatus
	CHECK_EQ(bytes[3], 0x01); // sequence LE
	CHECK_EQ(bytes[4], 0x02);
	CHECK_EQ(bytes[5], 6); // payload length LE
	CHECK_EQ(kMaxRawFrame, 72u);
}

void test_gip_roundtrip()
{
	for (auto type : { MessageType::GipToPad, MessageType::GipFromPad }) {
		Packet p;
		p.type = type;
		p.gip.len = kMaxGipSize;
		for (std::size_t i = 0; i < kMaxGipSize; i++)
			p.gip.data[i] = static_cast<uint8_t>(i * 7);
		const auto bytes = encode_vec(p);
		CHECK(!bytes.empty());
		CHECK(bytes.size() <= kMaxEncodedFrame);
		Decoder d;
		Packet out;
		CHECK(feed(d, bytes, out));
		CHECK(out.type == type);
		CHECK_EQ(out.gip.len, kMaxGipSize);
		CHECK(std::memcmp(out.gip.data, p.gip.data, kMaxGipSize) == 0);
	}
	// Short packet (an ACK is 13 bytes).
	Packet p;
	p.type = MessageType::GipFromPad;
	p.gip.len = 4;
	p.gip.data[0] = 0x06;
	Decoder d;
	Packet out;
	CHECK(feed(d, encode_vec(p), out));
	CHECK_EQ(out.gip.len, 4);
	CHECK_EQ(out.gip.data[0], 0x06);
}

void test_gip_length_limits()
{
	Packet p;
	p.type = MessageType::GipToPad;
	p.gip.len = 0;
	std::vector<uint8_t> buf(kMaxEncodedFrame);
	CHECK_EQ(encode(p, buf.data(), buf.size()), 0u);
	p.gip.len = kMaxGipSize + 1;
	CHECK_EQ(encode(p, buf.data(), buf.size()), 0u);
}

void test_bridge_messages()
{
	Decoder d;
	Packet out;

	Packet st;
	st.type = MessageType::HostStatus;
	st.host.flags = PadMounted | PadReady | MouseMounted;
	st.host.pad_vid = 0x045e;
	st.host.pad_pid = 0x0b12;
	CHECK(feed(d, encode_vec(st), out));
	CHECK(out.type == MessageType::HostStatus);
	CHECK_EQ(out.host.flags, PadMounted | PadReady | MouseMounted);
	CHECK_EQ(out.host.pad_vid, 0x045e);
	CHECK_EQ(out.host.pad_pid, 0x0b12);
	CHECK_EQ(out.host.link_revision, kLinkRevision);

	Packet kb;
	kb.type = MessageType::Keyboard;
	kb.keyboard.modifiers = 0x02;
	kb.keyboard.keys[0] = 0x1a; // W
	kb.keyboard.keys[5] = 0x2a;
	CHECK(feed(d, encode_vec(kb), out));
	CHECK(out.type == MessageType::Keyboard);
	CHECK_EQ(out.keyboard.modifiers, 0x02);
	CHECK_EQ(out.keyboard.keys[0], 0x1a);
	CHECK_EQ(out.keyboard.keys[1], 0);
	CHECK_EQ(out.keyboard.keys[5], 0x2a);

	Packet m;
	m.type = MessageType::Mouse;
	m.mouse.buttons = 0x05;
	m.mouse.dx = -300;
	m.mouse.dy = 1200;
	m.mouse.wheel = -1;
	CHECK(feed(d, encode_vec(m), out));
	CHECK(out.type == MessageType::Mouse);
	CHECK_EQ(out.mouse.buttons, 0x05);
	CHECK_EQ(out.mouse.dx, -300);
	CHECK_EQ(out.mouse.dy, 1200);
	CHECK_EQ(out.mouse.wheel, -1);

	Packet c;
	c.type = MessageType::Command;
	c.command = BridgeCommand::RebootBootsel;
	CHECK(feed(d, encode_vec(c), out));
	CHECK(out.type == MessageType::Command);
	CHECK(out.command == BridgeCommand::RebootBootsel);
	CHECK_EQ(d.bad_frames(), 0u);
}

// A bridge from before kLinkRevision sends a 5-byte HostStatus: still accepted, revision 0.
void test_host_status_v0()
{
	const uint8_t raw[] = { kVersion, 18,	0,    0,    5,	 0,
				0x03,	  0x5e, 0x04, 0x12, 0x0b };
	uint16_t crc = 0xffff;
	for (uint8_t b : raw) {
		crc ^= static_cast<uint16_t>(b) << 8;
		for (int i = 0; i < 8; i++)
			crc = (crc & 0x8000) ? static_cast<uint16_t>(
						       (crc << 1) ^ 0x1021) :
					       static_cast<uint16_t>(crc << 1);
	}
	std::vector<uint8_t> frame(raw, raw + sizeof raw);
	frame.push_back(static_cast<uint8_t>(crc));
	frame.push_back(static_cast<uint8_t>(crc >> 8));
	// COBS by hand: the only zero bytes are at offsets 2, 3 and 5.
	std::vector<uint8_t> enc;
	std::size_t start = 0;
	for (std::size_t i = 0; i <= frame.size(); i++) {
		if (i == frame.size() || frame[i] == 0) {
			enc.push_back(static_cast<uint8_t>(i - start + 1));
			enc.insert(enc.end(), frame.begin() + start,
				   frame.begin() + i);
			start = i + 1;
		}
	}
	enc.push_back(0);
	Decoder d;
	Packet out;
	CHECK(feed(d, enc, out));
	CHECK(out.type == MessageType::HostStatus);
	CHECK_EQ(out.host.flags, 0x03);
	CHECK_EQ(out.host.pad_pid, 0x0b12);
	CHECK_EQ(out.host.link_revision, 0);
}

} // namespace

int main()
{
	test_roundtrip();
	test_all_zero_payload();
	test_retired_types_rejected();
	test_host_status_v0();
	test_corruption_rejected();
	test_wrong_version_and_type();
	test_resync_after_garbage();
	test_lost_frame_counter();
	test_wire_layout();
	test_gip_roundtrip();
	test_gip_length_limits();
	test_bridge_messages();
	return test_result("protocol_test");
}
