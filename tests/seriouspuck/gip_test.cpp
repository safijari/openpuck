#include "seriouspuck/gip.hpp"

#include <vector>

#include "check.hpp"

using namespace seriouspuck;

namespace
{

// Drains the device until it has nothing to send (one call per "USB frame").
std::vector<GipPacket> drain(GipDevice &dev, uint32_t &now,
			     const XboxState &state = {}, int frames = 200)
{
	std::vector<GipPacket> out;
	for (int i = 0; i < frames; i++) {
		dev.tick(now);
		if (const GipPacket *p = dev.next(now, state)) {
			out.push_back(*p);
			dev.sent(now);
		}
		now += 1;
	}
	return out;
}

const GipPacket *find(const std::vector<GipPacket> &v, uint8_t command)
{
	for (const auto &p : v)
		if (p.data[0] == command)
			return &p;
	return nullptr;
}

// Console side of the descriptor exchange: request, collect chunks, ACK where asked.
std::vector<uint8_t> read_descriptor(GipDevice &dev, uint32_t &now)
{
	const uint8_t request[] = { GIP_DEVICE_DESCRIPTOR, 0x20, 0x01, 0x00 };
	dev.on_console_packet(request, sizeof(request));
	XGIPProtocol rx;
	std::vector<uint8_t> result;
	for (int frame = 0; frame < 5000 && result.empty(); frame++) {
		dev.tick(now);
		if (const GipPacket *p = dev.next(now, {})) {
			const GipPacket copy = *p;
			dev.sent(now);
			if (copy.data[0] == GIP_DEVICE_DESCRIPTOR) {
				rx.parse(copy.data, copy.len);
				if (rx.ackRequired()) {
					// ACK of a chunk: the console's answer releases the device.
					const uint8_t ack[] = { GIP_ACK_RESPONSE,
								0x20,
								copy.data[2],
								0x09,
								0,
								0,
								0,
								0,
								0,
								0,
								0,
								0,
								0 };
					dev.on_console_packet(ack, sizeof(ack));
				}
				if (rx.endOfChunk()) {
					result.assign(
						rx.getData(),
						rx.getData() +
							rx.getDataLength());
				}
			}
		}
		now += 1;
	}
	return result;
}

void test_announce_then_descriptor()
{
	GipDevice dev;
	uint32_t now = 1000;
	dev.reset(now);
	auto sent = drain(dev, now, {}, 400);
	CHECK(find(sent, GIP_ANNOUNCE) == nullptr); // waits 0.5 s
	sent = drain(dev, now, {}, 200);
	const GipPacket *announce = find(sent, GIP_ANNOUNCE);
	CHECK(announce != nullptr);
	// internal
	if (announce)
		CHECK_EQ(announce->data[1], 0x20);

	const auto descriptor = read_descriptor(dev, now);
	CHECK_EQ(descriptor.size(), 202u);
	if (descriptor.size() > 70) {
		CHECK_EQ(descriptor[0], 0x10);
		CHECK_EQ(descriptor[64], 'W'); // "Windows.Xbox.Input.Gamepad"
	}
}

void test_idle_reports_until_auth()
{
	GipDevice dev;
	uint32_t now = 0;
	dev.reset(now);
	drain(dev, now, {}, 600);
	XboxState pressed;
	pressed.buttons = XboxA;
	const auto sent = drain(dev, now, pressed, 50);
	const GipPacket *input = find(sent, GIP_INPUT_REPORT);
	CHECK(input != nullptr);
	// A is not reported before auth
	if (input)
		CHECK_EQ(input->data[4], 0);
	CHECK(!dev.auth_completed());
}

void test_auth_relay_and_input()
{
	GipDevice dev;
	uint32_t now = 0;
	dev.reset(now);
	dev.set_pad_ready(true);
	drain(dev, now, {}, 600);

	// Console -> controller: relayed unchanged, not ACKed by us.
	const uint8_t challenge[] = { GIP_AUTH, 0xF0, 0x02, 0x3A, 1, 2, 3, 4 };
	dev.on_console_packet(challenge, sizeof(challenge));
	CHECK_EQ(dev.to_pad().size(), 1);
	CHECK(std::memcmp(dev.to_pad().front().data, challenge,
			  sizeof(challenge)) == 0);
	dev.to_pad().pop();

	// Controller -> console: relayed unchanged, immediately (passthrough).
	const uint8_t answer[] = { GIP_AUTH, 0xB0, 0x05, 0x04, 9, 9, 9, 9 };
	dev.on_pad_packet(answer, sizeof(answer));
	dev.tick(now);
	const GipPacket *p = dev.next(now, {});
	CHECK(p != nullptr);
	if (p)
		CHECK(std::memcmp(p->data, answer, sizeof(answer)) == 0);
	dev.sent(now);

	// Non-auth controller packets are not forwarded to the console.
	const uint8_t input_from_pad[] = {
		GIP_INPUT_REPORT, 0x00, 0x01, 0x0e, 0x10, 0
	};
	dev.on_pad_packet(input_from_pad, sizeof(input_from_pad));
	CHECK(dev.next(now, {}) == nullptr ||
	      dev.next(now, {})->data[0] != GIP_INPUT_REPORT ||
	      dev.next(now, {})->data[4] == 0);

	// Auth done (01 00): input reports carry the state.
	const uint8_t done[] = { GIP_AUTH, 0x20, 0x07, 0x02, 0x01, 0x00 };
	dev.on_console_packet(done, sizeof(done));
	CHECK(dev.auth_completed());
	dev.to_pad().clear();

	XboxState s;
	s.buttons = XboxA | XboxDpadUp | XboxRB;
	s.lx = -32767;
	s.ry = 32767;
	s.rt = 0xFFFF;
	const auto sent = drain(dev, now, s, 5);
	const GipPacket *input = find(sent, GIP_INPUT_REPORT);
	CHECK(input != nullptr);
	if (input) {
		CHECK_EQ(input->len, 36);
		CHECK_EQ(input->data[4], 0x10); // A
		CHECK_EQ(input->data[5], 0x01 | 0x20); // up, RB
		CHECK_EQ(input->data[8] | (input->data[9] << 8), 1023);
		CHECK_EQ(static_cast<int16_t>(input->data[10] |
					      (input->data[11] << 8)),
			 -32767);
		CHECK_EQ(static_cast<int16_t>(input->data[16] |
					      (input->data[17] << 8)),
			 32767);
	}
	if (input)
		CHECK_EQ(input->data[18], 0);
	XboxState share;
	share.buttons = XboxShare;
	uint8_t report[kMaxGipSize];
	const uint16_t len = GipDevice::input_report(share, 1, report);
	// hosts look for Share 18 bytes before the end of the packet
	CHECK_EQ(report[len - 18], 0x01);
	CHECK_EQ(report[4] | report[5], 0);
	// Unchanged state: nothing new is sent.
	CHECK(drain(dev, now, s, 5).empty());
}

void test_guide_virtual_keycode()
{
	GipDevice dev;
	uint32_t now = 0;
	dev.reset(now);
	dev.set_pad_ready(true);
	drain(dev, now, {}, 600);
	const uint8_t done[] = { GIP_AUTH, 0x20, 0x07, 0x02, 0x01, 0x00 };
	dev.on_console_packet(done, sizeof(done));
	dev.to_pad().clear();
	XboxState s;
	s.buttons = XboxGuide;
	auto sent = drain(dev, now, s, 3);
	const GipPacket *key = find(sent, GIP_VIRTUAL_KEYCODE);
	CHECK(key != nullptr);
	if (key)
		CHECK_EQ(key->data[4], 0x01);
	sent = drain(dev, now, {}, 3);
	key = find(sent, GIP_VIRTUAL_KEYCODE);
	CHECK(key != nullptr);
	if (key)
		CHECK_EQ(key->data[4], 0x00);
}

int count(const std::vector<GipPacket> &sent, uint8_t command)
{
	int n = 0;
	for (const auto &p : sent)
		n += p.data[0] == command;
	return n;
}

void test_guide_repeats_until_acked()
{
	GipDevice dev;
	uint32_t now = 0;
	dev.reset(now);
	dev.set_pad_ready(true);
	XboxState s;
	s.buttons = XboxGuide;
	// Held since before the session, as when it woke the console.
	drain(dev, now, s, 600);
	const uint8_t done[] = { GIP_AUTH, 0x20, 0x07, 0x02, 0x01, 0x00 };
	dev.on_console_packet(done, sizeof(done));
	dev.to_pad().clear();
	CHECK_EQ(count(drain(dev, now, s, 300), GIP_VIRTUAL_KEYCODE), 0);
	drain(dev, now, {}, 5);

	auto sent = drain(dev, now, s, 50);
	CHECK_EQ(count(sent, GIP_VIRTUAL_KEYCODE), 2);
	const GipPacket *key = find(sent, GIP_VIRTUAL_KEYCODE);
	CHECK(key && key->data[1] == 0x30 && key->data[4] == 0x01);
	const uint8_t ack[] = { GIP_ACK_RESPONSE,
				0x20,
				3,
				9,
				0,
				GIP_VIRTUAL_KEYCODE,
				0x20,
				2,
				0,
				0,
				0,
				0,
				0 };
	dev.on_console_packet(ack, sizeof(ack));
	CHECK_EQ(count(drain(dev, now, s, 300), GIP_VIRTUAL_KEYCODE), 0);

	// A console that never answers gets a few repeats, all of the release.
	sent = drain(dev, now, {}, 1000);
	CHECK_EQ(count(sent, GIP_VIRTUAL_KEYCODE), 5);
	uint8_t last = 0;
	for (const auto &p : sent) {
		if (p.data[0] != GIP_VIRTUAL_KEYCODE)
			continue;
		CHECK_EQ(p.data[4], 0x00);
		CHECK(p.data[2] != last);
		last = p.data[2];
	}
}

void test_announce_repeats_until_answered()
{
	GipDevice dev;
	uint32_t now = 70000;
	dev.reset(now);
	std::vector<GipPacket> hello;
	for (const auto &p : drain(dev, now, {}, 2100))
		if (p.data[0] == GIP_ANNOUNCE)
			hello.push_back(p);
	CHECK_EQ(hello.size(), 4u);
	for (size_t i = 0; i < hello.size(); i++) {
		CHECK_EQ(hello[i].data[2], i + 1);
		CHECK(!std::memcmp(hello[i].data + 4, hello[0].data + 4, 28));
	}
	const uint8_t ask[] = { GIP_DEVICE_DESCRIPTOR, 0x20, 1, 0 };
	dev.on_console_packet(ask, sizeof(ask));
	CHECK_EQ(count(drain(dev, now, {}, 5000), GIP_ANNOUNCE), 0);
}

void test_battery_status()
{
	CHECK_EQ(gip_status(79, false, true), 0x87);
	CHECK_EQ(gip_status(5, true, true), 0x84);
	CHECK_EQ(gip_status(0, true), 0x80); // unknown
	CHECK_EQ(gip_status(5, false), 0x88);
	CHECK_EQ(gip_status(50, false), 0x8A);
	CHECK_EQ(gip_status(100, true), 0x9B);

	GipDevice dev;
	uint32_t now = 0;
	dev.reset(now);
	dev.set_pad_ready(true);
	drain(dev, now, {}, 600);
	const uint8_t done[] = { GIP_AUTH, 0x20, 0x07, 0x02, 0x01, 0x00 };
	dev.on_console_packet(done, sizeof(done));
	dev.to_pad().clear();
	CHECK_EQ(count(drain(dev, now, {}, 50), GIP_KEEPALIVE), 0);
	dev.set_status(0x8A);
	const auto sent = drain(dev, now, {}, 50);
	CHECK_EQ(count(sent, GIP_KEEPALIVE), 1); // at once, and only once
	const GipPacket *status = find(sent, GIP_KEEPALIVE);
	CHECK(status && status->data[4] == 0x8A && status->data[3] == 4);
}

void test_pad_reset_at_standby()
{
	PadRestart r;
	r.status(true);
	r.auth_relayed();
	r.console_gone();
	CHECK(r.take(0) == PadRestart::Step::Reset);
	r.status(false);
	r.status(true);
	r.console_gone(); // the suspend that follows
	CHECK(r.take(2000) == PadRestart::Step::None);
	r.console_opened(); // already fresh: the console need not wait
	CHECK(r.take(9000) == PadRestart::Step::None);
}

void test_pad_light()
{
	PadLight s;
	CHECK(!s.dark(0, false));
	// The console suspends the port.
	CHECK(!s.dark(1000, true));
	CHECK(!s.dark(5900, true));
	CHECK(s.dark(6000, true));
	// Woken by us: the port stays suspended while the console boots.
	s.waking(10000);
	CHECK(!s.dark(10000, true));
	CHECK(!s.dark(39000, true));
	// It never started.
	CHECK(!s.dark(41000, true));
	CHECK(s.dark(46000, true));
	// Started without us.
	CHECK(!s.dark(50000, false));

	// The console keeps the port running in standby.
	s.power_off(60000);
	s.console_packet(60500);
	CHECK(!s.dark(60500, false));
	CHECK(s.dark(65500, false));
	s.console_packet(70000);
	CHECK(!s.dark(70000, false));
	s.power_off(80000);
	CHECK(!s.dark(80000, false));
	s.opened();
	CHECK(!s.dark(90000, false));
}

void test_quiesce_stops_rumble()
{
	GipDevice dev;
	dev.reset(0);
	const uint8_t rumble[] = { GIP_CMD_RUMBLE, 0, 1, 9,  0,
				   0x0F,	   0, 0, 50, 60,
				   0xFF,	   0, 0 };
	dev.on_console_packet(rumble, sizeof(rumble));
	GipRumble r;
	CHECK(dev.rumble(0, r));
	CHECK_EQ(r.left, 50);
	const uint8_t quiesce[] = { GIP_POWER_MODE_DEVICE_CONFIG, 0x20, 2, 1,
				    0x05 };
	dev.on_console_packet(quiesce, sizeof(quiesce));
	CHECK(dev.rumble(0, r));
	CHECK_EQ(r.left, 0);
}

void test_keepalive()
{
	GipDevice dev;
	uint32_t now = 0;
	dev.reset(now);
	dev.set_pad_ready(true);
	drain(dev, now, {}, 600);
	const uint8_t done[] = { GIP_AUTH, 0x20, 0x07, 0x02, 0x01, 0x00 };
	dev.on_console_packet(done, sizeof(done));
	now += 15001;
	const auto sent = drain(dev, now, {}, 3);
	CHECK(find(sent, GIP_KEEPALIVE) != nullptr);
}

void test_reconnect_when_pad_arrives_late()
{
	GipDevice dev;
	uint32_t now = 0;
	dev.reset(now);
	drain(dev, now, {}, 600);
	const uint8_t challenge[] = { GIP_AUTH, 0xF0, 0x02, 0x3A, 1, 2, 3, 4 };
	dev.on_console_packet(challenge, sizeof(challenge));
	CHECK(dev.to_pad().empty()); // nobody to answer
	CHECK(!dev.take_reconnect_request());
	dev.set_pad_ready(true);
	CHECK(dev.take_reconnect_request());
	CHECK(!dev.take_reconnect_request());
}

void test_power_off()
{
	GipDevice dev;
	dev.reset(0);
	const uint8_t on[] = { GIP_POWER_MODE_DEVICE_CONFIG, 0x20, 1, 1, 0x00 };
	dev.on_console_packet(on, sizeof(on));
	CHECK(!dev.take_power_off());
	const uint8_t off[] = { GIP_POWER_MODE_DEVICE_CONFIG, 0x20, 2, 1,
				0x04 };
	dev.on_console_packet(off, sizeof(off));
	CHECK(dev.take_power_off());
	CHECK(!dev.take_power_off());
}

void test_rumble()
{
	GipDevice dev;
	uint32_t now = 0;
	dev.reset(now);
	const uint8_t rumble[] = { GIP_CMD_RUMBLE, 0x00, 0x05, 0x09, 0x00,
				   0x0F,	   10,	 20,   30,   40,
				   0xFF,	   0x00, 0xFF };
	dev.on_console_packet(rumble, sizeof(rumble));
	GipRumble r;
	CHECK(dev.rumble(now, r));
	CHECK_EQ(r.left_trigger, 10);
	CHECK_EQ(r.right, 40);
	CHECK(!dev.rumble(now, r));

	dev.reset(now); // a new session starts silent
	CHECK(dev.rumble(now, r));
	CHECK_EQ(r.right, 0);
}

void test_rumble_forwarded_to_pad()
{
	const uint8_t rumble[] = { GIP_CMD_RUMBLE, 0x00, 0x05, 0x09, 0x00,
				   0x0F,	   10,	 20,   30,   40,
				   0xFF,	   0x00, 0xFF };
	GipDevice dev;
	dev.reset(0);
	dev.on_console_packet(rumble, sizeof(rumble));
	CHECK(dev.to_pad().empty()); // off by default

	dev.set_forward_rumble(true);
	dev.on_console_packet(rumble, sizeof(rumble));
	CHECK(dev.to_pad().empty()); // no controller ready behind the bridge

	dev.set_pad_ready(true);
	dev.on_console_packet(rumble, sizeof(rumble));
	CHECK_EQ(dev.to_pad().size(), 1);
	CHECK(std::memcmp(dev.to_pad().front().data, rumble, sizeof(rumble)) ==
	      0);
}

// ---- host side

void test_host_kicks_descriptor_request()
{
	GipHost host;
	host.mounted(0);
	host.tick(100);
	CHECK(host.next(100) == nullptr);
	host.tick(300);
	const GipPacket *p = host.next(300);
	CHECK(p != nullptr);
	if (p)
		CHECK_EQ(p->data[0], GIP_DEVICE_DESCRIPTOR);
	host.sent(300);
}

void test_host_starts_controller()
{
	GipHost host;
	host.mounted(0);
	// Announce from the controller -> descriptor request.
	const uint8_t announce[] = { GIP_ANNOUNCE, 0x20, 0x01, 0x1c, 0x7e, 0xed,
				     0x8b,	   0x11, 0x0f, 0xa8, 0x00, 0x00,
				     0x5e,	   0x04, 0x12, 0x0b, 0x05, 0x00,
				     0x17,	   0x00, 0x2f, 0x05, 0x01, 0x00,
				     0x01,	   0x00, 0x01, 0x00, 0x01, 0x00,
				     0x01,	   0x00 };
	host.on_pad_packet(announce, sizeof(announce));
	uint32_t now = 20;
	const GipPacket *p = host.next(now);
	CHECK(p != nullptr);
	if (p)
		CHECK_EQ(p->data[0], GIP_DEVICE_DESCRIPTOR);
	host.sent(now);

	// The controller sends its descriptor in chunks (generated with the same encoder).
	// 0x3A..0x80: both encodings of the first chunk agree
	std::vector<uint8_t> descriptor(100);
	for (std::size_t i = 0; i < descriptor.size(); i++)
		descriptor[i] = static_cast<uint8_t>(i + 1);
	XGIPProtocol tx;
	tx.setAttributes(GIP_DEVICE_DESCRIPTOR, 1, 1, 1, 0);
	tx.setData(descriptor.data(), static_cast<uint16_t>(descriptor.size()));
	for (int i = 0; i < 10 && !host.ready(); i++) {
		const uint8_t *chunk = tx.generatePacket();
		host.on_pad_packet(chunk, tx.getPacketLength());
	}
	CHECK(host.ready());

	// Power on, LED, rumble go out, 15 ms apart; ACKs for the chunks first.
	int power = 0, led = 0;
	for (int i = 0; i < 400; i++) {
		now += 1;
		if (const GipPacket *q = host.next(now)) {
			if (q->data[0] == GIP_POWER_MODE_DEVICE_CONFIG)
				power++;
			if (q->data[0] == GIP_CMD_LED_ON)
				led++;
			host.sent(now);
		}
	}
	CHECK_EQ(power, 2);
	CHECK_EQ(led, 1);
}

void test_host_relays_auth()
{
	GipHost host;
	host.mounted(0);
	const uint8_t from_console[] = { GIP_AUTH, 0xF0, 0x02, 0x3A, 1, 2 };
	host.from_console(from_console, sizeof(from_console));
	const GipPacket *p = host.next(1);
	CHECK(p != nullptr);
	if (p)
		CHECK(std::memcmp(p->data, from_console,
				  sizeof(from_console)) == 0);
	host.sent(1);

	const uint8_t answer[] = { GIP_AUTH, 0xB0, 0x05, 0x04, 9, 9, 9, 9 };
	host.on_pad_packet(answer, sizeof(answer));
	const uint8_t ack_of_auth[] = { GIP_ACK_RESPONSE,
					0x20,
					0x02,
					0x09,
					0x00,
					GIP_AUTH,
					0x20,
					0,
					0,
					0,
					0,
					0,
					0 };
	host.on_pad_packet(ack_of_auth, sizeof(ack_of_auth));
	CHECK_EQ(host.to_bridge().size(), 2);

	const uint8_t input[] = { GIP_INPUT_REPORT,
				  0x00,
				  0x01,
				  0x0e,
				  0x10,
				  0,
				  0,
				  0,
				  0,
				  0,
				  0,
				  0,
				  0,
				  0,
				  0,
				  0,
				  0,
				  0 };
	host.on_pad_packet(input, sizeof(input));
	CHECK_EQ(host.to_bridge().size(), 3);

	host.unmounted();
	host.from_console(from_console, sizeof(from_console));
	CHECK(host.next(100) == nullptr);
}

} // namespace

void test_parse_pad_reports()
{
	XboxState in{};
	in.buttons = XboxA | XboxMenu | XboxDpadLeft | XboxR3;
	in.lx = -12345;
	in.ly = 32767;
	in.rx = -32768;
	in.ry = 7;
	in.lt = 0xFFFF;
	in.rt = 0x8000;
	uint8_t buf[64];
	const uint16_t n = GipDevice::input_report(in, 5, buf);
	XboxState out{};
	CHECK(parse_input_report(buf, n, out));
	CHECK(out.buttons == in.buttons);
	CHECK(out.lx == in.lx && out.ly == in.ly && out.rx == in.rx &&
	      out.ry == in.ry);
	CHECK(out.lt == 0xFFFF);
	CHECK(out.rt >> 6 == 0x8000 >> 6);
	CHECK(!parse_input_report(buf, 10, out));
	buf[0] = 0x07;
	CHECK(!parse_input_report(buf, n, out));

	const uint8_t guide_down[] = { 0x07, 0x30, 0x01, 0x02, 0x01, 0x5B };
	const uint8_t guide_up[] = { 0x07, 0x30, 0x02, 0x02, 0x00, 0x5B };
	bool pressed = false;
	CHECK(parse_guide(guide_down, sizeof(guide_down), pressed) && pressed);
	CHECK(parse_guide(guide_up, sizeof(guide_up), pressed) && !pressed);
	CHECK(!parse_guide(buf + 1, 6, pressed));
}

void test_pad_restart()
{
	using Step = PadRestart::Step;
	// The nRF rebooted: the controller may still hold the last session.
	PadRestart warm;
	warm.console_opened();
	CHECK(warm.take(0) == Step::None); // no status yet
	warm.status(true);
	CHECK(warm.take(10) == Step::Reset);
	CHECK(warm.take(20) == Step::None);
	warm.status(false);
	warm.status(true);
	CHECK(warm.take(9000) == Step::None);
	// Opened again without auth in between: nothing to undo.
	warm.console_opened();
	CHECK(warm.take(9010) == Step::None);
	warm.auth_relayed();
	warm.console_opened();
	CHECK(warm.take(9020) == Step::Reset);
	// It never comes back: one more try.
	warm.status(false);
	CHECK(warm.take(10000) == Step::None);
	CHECK(warm.take(12100) == Step::Retry);
	CHECK(warm.take(20000) == Step::None);

	// Everything powered up together: the controller starts fresh.
	PadRestart cold;
	cold.console_opened();
	cold.status(false);
	CHECK(cold.take(0) == Step::None);
	cold.status(true);
	cold.console_opened();
	CHECK(cold.take(10) == Step::None);
}

void test_session_guard()
{
	// Standby that only suspends and resumes the port.
	SessionGuard a;
	a.opened(0);
	a.auth_relayed();
	a.auth_completed();
	CHECK_EQ((int)a.tick(60000, false), 0);
	CHECK_EQ((int)a.tick(61000, true), 0);
	CHECK_EQ((int)a.tick(900000, false), 0);
	CHECK_EQ((int)a.tick(902000, false), 0);
	CHECK_EQ((int)a.tick(903100, false), (int)SessionGuard::Standby);
	CHECK_EQ((int)a.tick(920000, false), 0); // once

	// The console enumerates again by itself: hands off.
	a.opened(920000);
	a.tick(930000, true);
	a.tick(940000, false);
	a.opened(941000);
	a.answered();
	CHECK_EQ((int)a.tick(950000, false), 0);

	// Switched off with the port left running, then back.
	a.power_off(960000);
	a.console_packet(961000);
	CHECK_EQ((int)a.tick(970000, false), 0);
	a.console_packet(990000);
	CHECK_EQ((int)a.tick(990001, false), 0);
	CHECK_EQ((int)a.tick(993100, false), (int)SessionGuard::Standby);

	// Woken, enumerated, but silent: retried until it answers.
	SessionGuard c;
	c.opened(0);
	CHECK_EQ((int)c.tick(60000, false), 0); // not after a plain plug-in
	c.tick(61000, true);
	c.tick(70000, false);
	c.opened(70200);
	CHECK_EQ((int)c.tick(76000, false), 0);
	CHECK_EQ((int)c.tick(76300, false), (int)SessionGuard::Unanswered);
	CHECK_EQ((int)c.tick(90000, false), 0);
	c.opened(90000);
	c.answered();
	CHECK_EQ((int)c.tick(99000, false), 0);

	// Stalled auth, with a limit; a host that never starts it is left alone.
	SessionGuard b;
	b.opened(0);
	CHECK_EQ((int)b.tick(100000, false), 0);
	uint32_t t = 100000;
	for (int i = 0; i < 5; i++) {
		b.opened(t);
		b.auth_relayed();
		CHECK_EQ((int)b.tick(t + 14000, false), 0);
		t += 15100;
		CHECK_EQ((int)b.tick(t, false),
			 i < 3 ? (int)SessionGuard::AuthStalled : 0);
	}
}

int main()
{
	test_session_guard();
	test_pad_restart();
	test_parse_pad_reports();
	test_announce_then_descriptor();
	test_idle_reports_until_auth();
	test_auth_relay_and_input();
	test_guide_virtual_keycode();
	test_keepalive();
	test_guide_repeats_until_acked();
	test_quiesce_stops_rumble();
	test_battery_status();
	test_pad_reset_at_standby();
	test_pad_light();
	test_announce_repeats_until_answered();
	test_reconnect_when_pad_arrives_late();
	test_power_off();
	test_rumble();
	test_rumble_forwarded_to_pad();
	test_host_kicks_descriptor_request();
	test_host_starts_controller();
	test_host_relays_auth();
	return test_result("gip_test");
}
