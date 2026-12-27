// Host tests of the Xbox Series X|S mode: GIP protocol (gip_proto.h), USB
// descriptors (gip_usb_desc.h), boot guard (gip_guard.h) and trackpad tones
// (gip_pad_tone.h). Built and run by tools/test-gip.py. All IDs and serials here are made up.
#include "gip_guard.h"
#include "gip_pad_tone.h"
#include "gip_proto.h"
#include "gip_usb_desc.h"
#include "config.h"
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#define CHECK(x)                                                            \
	do {                                                                \
		if (!(x)) {                                                 \
			std::printf("%s:%d: %s\n", __FILE__, __LINE__, #x); \
			std::exit(1);                                       \
		}                                                           \
	} while (0)

typedef std::vector<uint8_t> Bytes;

static Bytes unhex(const char *h)
{
	Bytes out;
	for (; h[0] && h[1]; h += 2)
		out.push_back(
			(uint8_t)std::stoi(std::string(h, 2), nullptr, 16));
	return out;
}

static const uint8_t ADDR[6] = { 0x7E, 0xED, 0x81, 0x11, 0x22, 0x33 };

// One device under test; rx() feeds a host packet, tx() checks the next one
// it sends byte for byte
struct Pad {
	GipProto g;
	uint8_t out[GIP_MAX_PACKET];
	Pad()
	{
		gipProtoInit(&g, ADDR, GIP_USB_VID, GIP_USB_PID);
		memcpy(g.serial, "01020304050607", 14);
	}
	void rx(const char *hex, unsigned long now)
	{
		const Bytes b = unhex(hex);
		gipProtoOnRx(&g, b.data(), (uint16_t)b.size(), now);
	}
	uint8_t next(unsigned long now)
	{
		return gipProtoNextCtrlTx(&g, out, now);
	}
	void tx(const char *hex, unsigned long now)
	{
		const Bytes want = unhex(hex);
		const uint8_t n = next(now);
		if (n == want.size() && !memcmp(out, want.data(), n))
			return;
		std::printf("want %s\ngot  ", hex);
		for (int i = 0; i < n; i++)
			std::printf("%02x", out[i]);
		std::printf("\n");
		std::exit(1);
	}
	void start(unsigned long now)
	{
		rx("0520010100", now);
		CHECK(next(now) == 8 && out[0] == GIP_CMD_STATUS);
		CHECK(next(now) == 48 && out[0] == GIP_CMD_INPUT);
	}
};

// ---- mode table ----

static void modeTable()
{
	CHECK(modeValid(MODE_XBOX_SERIES) && !modeValid(MODE_MAX + 1));
	CHECK(etypeForMode(MODE_XBOX_SERIES) == ET_XBOX);
	CHECK(!modeIsPuck(MODE_XBOX_SERIES) &&
	      !modeIsCleanPS(MODE_XBOX_SERIES));
	// radio.cpp keeps its last good channel in bytes 0..2
	CHECK(CFG_EXT_GIP_BOOTS > 2 &&
	      CFG_EXT_GIP_BOOTS < CFG_EXT_STORAGE_BYTES);
	puts("PASS mode table");
}

// ---- USB descriptors ----

// The configuration a genuine 1914 serves; ours differs in the two
// isochronous endpoint numbers only (0x03 / 0x83 there)
static const char GENUINE_CONFIG[] = "090277000301"
				     "00a0fa"
				     "0904000002ff47d000"
				     "07050203400004"
				     "07058203400004"
				     "0904000102ff47d000"
				     "07050203400004"
				     "07058203400002"
				     "0904010000ff47d000"
				     "0904010102ff47d000"
				     "07050301e40001"
				     "07058301400001"
				     "0904020000ff47d000"
				     "0904020102ff47d000"
				     "07050402400000"
				     "07058402400000";

static Bytes config()
{
	Bytes c(GIP_CONFIG_HEADER, GIP_CONFIG_HEADER + 9);
	c.insert(c.end(), GIP_FUNC_DESC, GIP_FUNC_DESC + GIP_FUNC_DESC_LEN);
	return c;
}

static void descriptors()
{
	const Bytes dev(GIP_DEVICE_DESC, GIP_DEVICE_DESC + 18);
	const Bytes cfg = config(), genuine = unhex(GENUINE_CONFIG);
	CHECK(genuine.size() == 119 && cfg.size() == 119);
	for (size_t i = 0; i < cfg.size(); i++) {
		if (genuine[i] == cfg[i])
			continue;
		CHECK(cfg[i - 1] == 5 && cfg[i + 1] == 1); // iso endpoint
		CHECK((genuine[i] & 0x0F) == 3 && (cfg[i] & 0x0F) == 8);
		CHECK((genuine[i] & 0x80) == (cfg[i] & 0x80));
	}

	// Structure: lengths add up, interfaces in order with their endpoint
	// counts, isochronous on EP8 and nothing else there (nRF52840)
	CHECK((cfg[2] | cfg[3] << 8) == (int)cfg.size());
	int itf = -1, alt = -1, left = 0;
	size_t pos = 9;
	while (pos < cfg.size()) {
		const uint8_t *p = &cfg[pos];
		CHECK(pos + p[0] <= cfg.size());
		if (p[1] == 4) {
			CHECK(p[0] == 9 && left == 0);
			CHECK(p[2] == itf ? p[3] == alt + 1 :
					    p[2] == itf + 1 && p[3] == 0);
			CHECK(p[5] == 0xFF && p[6] == 0x47 && p[7] == 0xD0);
			itf = p[2];
			alt = p[3];
			left = p[4];
		} else {
			CHECK(p[0] == 7 && p[1] == 5 && left-- > 0);
			CHECK((p[3] == 1) == ((p[2] & 0x0F) == 8));
			CHECK(p[3] == 1 || (p[4] == 64 && p[5] == 0));
		}
		pos += p[0];
	}
	CHECK(pos == cfg.size() && left == 0 && itf + 1 == cfg[4]);

	// One device to Windows, never a composite usbccgp would split
	CHECK(dev[4] == 0xFF && dev[5] == 0x47 && dev[6] == 0xD0);
	CHECK(dev[2] == 0x00 && dev[3] == 0x02); // 2.00: no BOS asked for
	CHECK(dev[8] == (GIP_USB_VID & 0xFF) && dev[9] == GIP_USB_VID >> 8);
	CHECK(dev[10] == (GIP_USB_PID & 0xFF) && dev[11] == GIP_USB_PID >> 8);
	CHECK(GIP_MS_OS_10_COMPAT[0] == sizeof GIP_MS_OS_10_COMPAT);
	CHECK(GIP_MS_OS_10_COMPAT[8] == 1 && GIP_MS_OS_10_COMPAT[16] == 0);
	CHECK(!memcmp(GIP_MS_OS_10_COMPAT + 18, "XGIP10\0", 8));
	CHECK(GIP_MSOS1_STRING[0] == (3 << 8 | sizeof GIP_MSOS1_STRING));

	// The attach guard takes this set and nothing else
	CHECK(gipUsbLayoutOk(dev.data(), cfg.data(), nullptr,
			     GIP_MSOS1_STRING));
	for (size_t i = 0; i < dev.size(); i++) {
		Bytes d = dev;
		d[i] ^= 1;
		CHECK(!gipUsbLayoutOk(d.data(), cfg.data(), nullptr,
				      GIP_MSOS1_STRING));
	}
	for (size_t i = 0; i < cfg.size(); i++) {
		Bytes c = cfg;
		c[i] ^= 1;
		CHECK(!gipUsbLayoutOk(dev.data(), c.data(), nullptr,
				      GIP_MSOS1_STRING));
	}
	static const uint8_t bos[5] = { 5, 15, 5, 0, 0 };
	uint16_t str[9];
	memcpy(str, GIP_MSOS1_STRING, sizeof str);
	str[8] = 0x02;
	CHECK(!gipUsbLayoutOk(dev.data(), cfg.data(), bos, GIP_MSOS1_STRING));
	CHECK(!gipUsbLayoutOk(dev.data(), cfg.data(), nullptr, str));
	CHECK(!gipUsbLayoutOk(dev.data(), cfg.data(), nullptr, nullptr));

	// The build that made Windows bugcheck: a 00/00/00 composite with GIP,
	// the wake mouse and WebUSB, bcdUSB 2.10
	const Bytes badDev = unhex("12011002000000400912584f090501020301");
	Bytes badCfg = unhex("0902000003"
			     "0100a0fa"
			     "0904000002ff47d000"
			     "0705810340000407050103400004"
			     "090401000103010200"
			     "092111010001223400"
			     "0705820304000a"
			     "0904020002ff000004"
			     "0705030240000007058302400000");
	badCfg[2] = (uint8_t)badCfg.size();
	badCfg.resize(cfg.size()); // the guard reads as far as ours goes
	CHECK(badDev.size() == 18);
	CHECK(!gipUsbLayoutOk(badDev.data(), badCfg.data(), bos,
			      GIP_MSOS1_STRING));
	CHECK(!gipUsbLayoutOk(badDev.data(), badCfg.data(), nullptr,
			      GIP_MSOS1_STRING));

	// Serial: 14 digits in ASCII hex, stable for a unit, not shared
	char a[29], b[29], c[29];
	gipBuildSerial(a, "FXA0000000001");
	gipBuildSerial(b, "FXA0000000001");
	gipBuildSerial(c, "FXA0000000002");
	CHECK(strlen(a) == 28 && !strcmp(a, b) && strcmp(a, c));
	for (int i = 0; i < 28; i += 2)
		CHECK(a[i] == '3' && a[i + 1] >= '0' && a[i + 1] <= '9');
	puts("PASS USB descriptors and attach guard");
}

// ---- boot guard ----

static void bootGuard()
{
	uint8_t n = 0xFF; // never written
	CHECK(!gipGuardBoot(&n) && n == 1);
	CHECK(!gipGuardBoot(&n) && n == 2);
	CHECK(gipGuardBoot(&n) && n == 0);

	// Start, then up for GIP_GUARD_HEALTHY_MS; millis() may wrap
	const unsigned long t0 = 0xFFFFFFFFul - 1000;
	GipGuard g = {};
	CHECK(gipGuardPoll(&g, true, false, t0) == GIP_GUARD_WAIT);
	CHECK(gipGuardPoll(&g, true, true, t0) == GIP_GUARD_WAIT);
	CHECK(gipGuardPoll(&g, true, true, t0 + 4999) == GIP_GUARD_WAIT);
	// a host that goes away starts the clock again
	CHECK(gipGuardPoll(&g, false, false, t0 + 5000) == GIP_GUARD_WAIT);
	CHECK(gipGuardPoll(&g, true, true, t0 + 6000) == GIP_GUARD_WAIT);
	CHECK(gipGuardPoll(&g, true, true, t0 + 10999) == GIP_GUARD_WAIT);
	CHECK(gipGuardPoll(&g, true, true, t0 + 11000) == GIP_GUARD_HEALTHY);
	// and once healthy, reconnects do not matter any more
	for (int i = 0; i < 20; i++)
		CHECK(gipGuardPoll(&g, i & 1, false, t0 + 12000 + i) ==
		      GIP_GUARD_HEALTHY);

	// A host that keeps enumerating without a healthy GIP driver
	g = GipGuard();
	for (unsigned i = 1; i < GIP_GUARD_MAX_MOUNTS; i++) {
		CHECK(gipGuardPoll(&g, true, false, i * 100) == GIP_GUARD_WAIT);
		CHECK(gipGuardPoll(&g, true, false, i * 100 + 1) ==
		      GIP_GUARD_WAIT);
		CHECK(gipGuardPoll(&g, false, false, i * 100 + 50) ==
		      GIP_GUARD_WAIT);
	}
	CHECK(gipGuardPoll(&g, true, false, 9000) == GIP_GUARD_FALLBACK);
	puts("PASS boot guard");
}

// ---- GIP ----

// A genuine Series X|S (1914, fw 5.9.2709) <-> Windows start-up, with the ID,
// the serial and the clock replaced and the opt-out GUID added
static void handshake()
{
	Pad p;
	CHECK(p.next(100) == 32);
	CHECK(p.next(400) == 0); // Hello every 500 ms
	p.tx("0220021c7eed8111223300005e04120b05000900950a0000080401000100"
	     "0100",
	     600);
	p.rx("04200100", 620);

	// Metadata: ACK asked on the first and the last fragment only
	Bytes meta;
	uint8_t flags[8];
	int n = 0;
	while (p.g.idTxActive) {
		const uint8_t len = p.next(630);
		CHECK(len >= 6 && p.out[0] == GIP_CMD_IDENTIFY);
		CHECK(p.out[2] == 3 && n < 8);
		flags[n++] = p.out[1];
		uint16_t chunk, off;
		const uint8_t h1 = gipDecodeVlq(p.out + 3, 3, &chunk);
		CHECK(h1 + gipDecodeVlq(p.out + 3 + h1, 2, &off) == 3);
		CHECK(chunk == len - 6);
		CHECK(off == (n == 1 ? sizeof GIP_SERIES_META : meta.size()));
		meta.insert(meta.end(), p.out + 6, p.out + len);
		if (n == 1) {
			CHECK(p.next(631) == 0);
			p.rx("012003090004203a000000c200", 640);
		} else if (meta.size() == sizeof GIP_SERIES_META && chunk) {
			CHECK(p.next(650) == 0);
			p.rx("01200309000420fc0000000000", 700);
		}
	}
	static const uint8_t want[6] = { 0xF0, 0xA0, 0xA0, 0xA0, 0xB0, 0xA0 };
	CHECK(n == 6 && !memcmp(flags, want, 6));
	CHECK(meta.size() == sizeof GIP_SERIES_META);
	CHECK(!memcmp(meta.data(), GIP_SERIES_META, meta.size()));

	p.rx("0520020f060000000000005553000000000000", 720);
	p.rx("0520030100", 730);
	p.rx("0a200403000114", 740);
	p.tx("0320040483000000", 750);
	CHECK(p.next(760) == 48 && p.out[0] == GIP_CMD_INPUT);
	p.g.nowUs = 0x001F0A25u;
	p.rx("0d20050500db131d4c", 770);
	p.g.nowUs = 0x001F0A62u;
	p.tx("0d20050d00db131d4c250a1f00620a1f00", 780);
	// 0x1E: capabilities, serial, and an explicit "not supported"
	p.rx("1e30060100", 790);
	p.tx("01200609001e20010000000000", 800);
	p.tx("1e300622000017070000000000000000000000000000000000000000000000"
	     "00000000000000",
	     810);
	p.rx("1e30080104", 830);
	p.tx("01200809001e20010000000000", 840);
	p.tx("1e30081004003031303230333034303530363037", 850);
	p.rx("1e20090101", 860);
	p.tx("1e3009020100", 860);
	p.rx("1e200a020f03", 860);
	p.tx("1e300a020f01", 860);
	// Guide: a virtual key in its own message, counted on its own
	p.g.guideState = p.g.guidePending = true;
	p.tx("07300102015b", 870);
	puts("PASS start-up replay");
}

static void metadata()
{
	Pad p;
	const uint8_t *d = GIP_SERIES_META, *dm = d + 16;
	const uint16_t msgs = gipGetLe16(dm), itfs = gipGetLe16(dm + 12);
	CHECK(gipGetLe16(d + 14) == sizeof GIP_SERIES_META);
	// the opt-out is the last of seven interface GUIDs, and the messages
	// follow right after it
	CHECK(dm[itfs] == 7 && itfs + 1 + 7 * 16 == msgs);
	CHECK(!memcmp(dm + msgs - 16,
		      unhex("77ce347ae27dc6458ca40042c08bd94a").data(), 16));
	CHECK(dm[msgs + 3] == GIP_CMD_INPUT &&
	      gipGetLe16(dm + msgs + 4) == GIP_SERIES_INPUT_LEN);

	// A lost ACK: resent from the last acknowledged byte, then Hello again
	p.rx("04200900", 1000);
	CHECK(p.next(1000) == 64 && (p.out[1] & GIP_FLAG_CHUNK_START));
	p.rx("012009090004203a0000000000", 1001);
	for (int i = 0; i < 3; i++)
		CHECK(p.next(1002) == 64 && !(p.out[1] & GIP_FLAG_NEEDS_ACK));
	CHECK(p.next(1002) == 6 + 252 - 232 && (p.out[1] & GIP_FLAG_NEEDS_ACK));
	CHECK(p.next(1400) == 0);
	CHECK(p.next(1502) == 64 && p.out[5] == 58);
	CHECK(p.g.idTxRetries == 1);
	for (unsigned long t = 1503; p.g.idTxActive && t < 20000; t += 100)
		p.next(t);
	CHECK(p.g.idTxRetries == GIP_ID_MAX_RETRIES + 1 && !p.g.announced);
	CHECK(p.next(20000) == 32 && p.out[0] == GIP_CMD_ANNOUNCE);
	puts("PASS metadata and resend");
}

static void deviceId()
{
	uint8_t a[6], b[6], c[6];
	gipDeriveId("FXA0000000001", a);
	gipDeriveId("FXA0000000001", b);
	gipDeriveId("FXA0000000002", c);
	CHECK(!memcmp(a, b, 6) && memcmp(a, c, 6));
	for (const uint8_t *id : { a, c })
		CHECK((id[0] & 0x7E) == 0x7E && (id[1] & 0xED) == 0xED &&
		      (id[2] & 0x80));
	puts("PASS device ID");
}

static void power()
{
	Pad p;
	p.start(5000);
	CHECK(p.out[4] == 0);
	// Status: every second for 10 s, then every 20 s
	CHECK(p.next(5500) == 0);
	p.tx("0320020483010000", 6000);
	p.tx("0320030483010000", 14000);
	CHECK(p.next(16000) == 0 && p.next(33999) == 0);
	p.tx("0320040483010000", 34000);

	// Stop is silent; the next Start resends the input state
	p.rx("0520020101", 36000);
	CHECK(!p.g.poweredOn && p.next(90000) == 0);
	p.g.inputResend = false;
	p.rx("0520010100", 90000);
	CHECK(p.g.poweredOn && p.g.inputResend);
	while (p.next(90001))
		;
	// Off: powering-off status, no Hello
	p.rx("0520040104", 91000);
	p.tx("0320060400000000", 91000);
	CHECK(!p.g.poweredOn && p.next(99000) == 0);
	// Reset: ACK, the status, 500 ms of silence, Hello
	p.rx("0520010100", 100000);
	while (p.next(100000))
		;
	p.rx("0530050107", 101000);
	p.tx("01200509000520010000000000", 101000);
	CHECK(p.next(101000) == 8 && p.out[4] == 0);
	CHECK(p.next(101400) == 0);
	CHECK(p.next(101500) == 32 && p.out[0] == GIP_CMD_ANNOUNCE);
	// The neutral report of the next Start is not the controller's state:
	// what it holds still has to follow
	p.start(102000);
	CHECK(p.g.inputResend);
	// Off with a second byte is still Off, not a transport switch
	p.rx("052006020400", 103000);
	CHECK(!p.g.poweredOn);
	p.rx("052007020f00", 103000);
	CHECK(!p.g.poweredOn);
	puts("PASS power states and status cadence");
}

static void security()
{
	Pad p;
	p.g.announced = true;
	// Host Hello: acknowledged as the genuine controller does
	p.rx("0630013a00410001002c0101"
	     "00000000000000000000000000000000"
	     "00000000000000000000000000000000"
	     "00000000000000000000000000"
	     "00000000000000",
	     3000);
	CHECK(!p.g.authDeclined && p.g.poweredOn);
	p.tx("012001090006203a0000000000", 3000);
	p.tx("0630010600c100010000", 3000);
	// The first request is declined at once
	p.rx("0630020e0042000200540000000000000000", 3000);
	p.tx("012002090006200e0000000000", 3000);
	p.tx("0630020600c201020000", 3000);
	CHECK(p.g.authDeclined);
	// A fragmented host message: ACKs carry received / missing counts, and
	// it is handled once
	std::string first = "06f007ba0052004100250044250200"
			    "40";
	first.resize(128, '0');
	p.rx(first.c_str(), 3000);
	p.tx("012007090006203a0000001800", 3000);
	CHECK(!p.g.authReplyPending);
	std::string last = "06b00798003a";
	last.resize(12 + 48, '0');
	p.rx(last.c_str(), 3000);
	p.tx("01200709000620520000000000", 3000);
	CHECK(p.g.authReplyPending && p.g.rxAsmHave == 82);
	p.tx("0630070600c101250000", 3000);
	p.rx(last.c_str(), 3000);
	CHECK(!p.g.authReplyPending);
	p.rx("06200a020100", 3000);
	CHECK(!p.g.authDeclined && !p.g.authReplyPending);
	puts("PASS security opt-out and decline");
}

static void malformed()
{
	Pad p;
	p.g.announced = true;
	// short, endless length, length past the packet, a fragment with no
	// start, a total past the buffer, an offset past what has arrived
	for (const char *h :
	     { "06", "062001", "0620018080808000", "06200180ffffff7f",
	       "0620013a00", "06a005043a00000000", "06f005840080100000000000",
	       "06f0058400520000000000", "06a00584004000000000" }) {
		p.rx(h, 100);
		CHECK(!p.g.rxAsmDone);
	}
	// every truncation of a rumble and a metadata request
	const Bytes r = unhex("09000109000f0000505032000000");
	for (size_t i = 0; i <= r.size(); i++)
		gipProtoOnRx(&p.g, r.data(), (uint16_t)i, 100);
	uint16_t v;
	uint8_t b[2];
	for (uint32_t x = 0; x < 0x4000; x++) {
		const uint8_t n = x < 0x80 ? 1 : 2;
		b[0] = (uint8_t)(n == 1 ? x : (x & 0x7F) | 0x80);
		b[1] = (uint8_t)(x >> 7);
		CHECK(gipDecodeVlq(b, n, &v) == n && v == x);
	}
	puts("PASS malformed packets and VLQ");
}

static void rumble()
{
	Pad p;
	uint8_t m[4];
	auto is = [&](int lm, int rm, int lt, int rt) {
		return m[0] == lm && m[1] == rm && m[2] == lt && m[3] == rt;
	};
	// Main motors for 200 ms; the masked trigger motors on their own
	// schedule (100 ms, 50 ms off, once more)
	p.rx("09000109000300005028140000", 1000);
	CHECK(gipRumbleTick(&p.g.rumble, 1000, m) && is(80, 40, 0, 0));
	p.rx("09000209000c415a00000a0501", 1020);
	CHECK(gipRumbleTick(&p.g.rumble, 1020, m) && is(80, 40, 65, 90));
	CHECK(gipRumbleTick(&p.g.rumble, 1125, m) && is(80, 40, 0, 0));
	CHECK(gipRumbleTick(&p.g.rumble, 1180, m) && is(80, 40, 65, 90));
	CHECK(gipRumbleTick(&p.g.rumble, 1205, m) && is(0, 0, 65, 90));
	CHECK(gipRumbleTick(&p.g.rumble, 1290, m) && is(0, 0, 0, 0));
	CHECK(!gipRumbleTick(&p.g.rumble, 1300, m));
	// Endless rumble (ff 00 eb): Quiesce, duration 0 and Stop end it, and
	// each reports the change so the stop reaches the controller
	for (const char *stop :
	     { "0520140105", "09000409000100000000000000", "0520020101" }) {
		p.rx("09000309000f1e1e3c3cff00eb", 2000);
		CHECK(gipRumbleTick(&p.g.rumble, 2000, m) &&
		      is(60, 60, 30, 30));
		p.rx(stop, 2010);
		CHECK(gipRumbleTick(&p.g.rumble, 2010, m) && is(0, 0, 0, 0));
	}
	// values clamp to 100; other sub-commands are ignored
	p.rx("09000509000fffffffffff0000", 3000);
	CHECK(gipRumbleTick(&p.g.rumble, 3000, m) && is(100, 100, 100, 100));
	p.rx("09000609010f0000000000ff00", 3000);
	CHECK(!gipRumbleTick(&p.g.rumble, 3001, m));
	puts("PASS rumble envelopes");
}

// Each trigger motor reaches the trackpad of its own side, and nothing else does
static void padTones()
{
	Pad g;
	uint8_t m[4], p[GIP_TONE_LEN];
	GipPadTone t[2] = {};
	auto frame = [&](const char *hex) {
		return !memcmp(p, unhex(hex).data(), GIP_TONE_LEN);
	};
	// LT alone: left trackpad (side 0), +9 dB, 220 Hz, 120 ms,
	// LFO 40 Hz at depth 200
	g.rx("09000109000864000000ff00eb", 1000);
	gipRumbleTick(&g.g.rumble, 1000, m);
	CHECK(!m[0] && !m[1] && m[2] == 100 && !m[3]);
	CHECK(gipPadToneTick(&t[0], 0, m[2], 200, 1000, p) &&
	      frame("0009dc0078002800c8"));
	CHECK(!gipPadToneTick(&t[1], 1, m[3], 200, 1000, p));
	g.rx("09000209000100000000000000", 1010);
	gipRumbleTick(&g.g.rumble, 1010, m);
	// the stop cuts it once
	CHECK(gipPadToneTick(&t[0], 0, m[2], 200, 1010, p) &&
	      frame("0080a0001e00000000"));
	CHECK(!gipPadToneTick(&t[0], 0, 0, 200, 1011, p));
	// RT alone: right trackpad (side 1)
	g.rx("09000309000400640000ff00eb", 1020);
	gipRumbleTick(&g.g.rumble, 1020, m);
	CHECK(!m[0] && !m[1] && !m[2] && m[3] == 100);
	CHECK(gipPadToneTick(&t[1], 1, m[3], 200, 1020, p) &&
	      frame("0109dc0078002800c8"));

	// refreshed before it runs out; small steps wait, jumps do not
	GipPadTone s = {};
	CHECK(gipPadToneTick(&s, 0, 20, 200, 2000, p));
	CHECK(!gipPadToneTick(&s, 0, 20, 200, 2049, p));
	CHECK(gipPadToneTick(&s, 0, 20, 200, 2050, p));
	CHECK(!gipPadToneTick(&s, 0, 28, 200, 2081, p));
	CHECK(gipPadToneTick(&s, 0, 28, 200, 2082, p));
	CHECK(gipPadToneTick(&s, 0, 90, 200, 2083, p));
	CHECK(gipPadToneTick(&s, 0, 20, 200, 2084, p));

	// 6 dB for every halving, capped, and monotonic
	CHECK(gipToneGain(100, 200) == 9 && gipToneGain(100, 500) == 9);
	CHECK(gipToneGain(50, 200) == 3 && gipToneGain(100, 100) == 3);
	for (uint8_t a = 2; a <= 100; a++)
		CHECK(gipToneGain(a, 200) >= gipToneGain(a - 1, 200) &&
		      gipToneGain(a, 100) <= gipToneGain(a, 200));

	// The pitch rises with the strength, up and down, inside 155..225 Hz
	// and never where the trackpads ring
	GipPadTone h = {};
	uint8_t last = 0;
	for (uint8_t a = 1; a <= 100; a++) {
		const uint8_t hz = gipToneHz(&h, a);
		CHECK(hz >= last && hz >= 155 && hz <= 225);
		CHECK(hz <= 175 || hz >= 200);
		last = hz;
	}
	h.on = true;
	CHECK(gipToneHz(&h, 50) == 200 && gipToneHz(&h, 45) == 200);
	CHECK(gipToneHz(&h, 44) < 180 && gipToneHz(&h, 49) < 180);
	puts("PASS trackpad tones");
}

static void input()
{
	Pad p;
	p.g.nowUs = 0x02BCC868u;
	p.g.inputChangeUs = 0x02BCC5A9u;
	uint8_t b[GIP_MAX_PACKET];
	CHECK(gipBuildInputReport(&p.g, b, GIP_BTN_B, GIP_BTN_LB, 2000, 512,
				  -1000, 2000, 3000, -4000, true) == 48);
	const Bytes want = unhex("2000012c2010ff03000218fcd007b80b60f0"
				 "00000000"
				 "01"
				 "0000000000000000000000000000000000"
				 "a9c5bc02"
				 "68c8bc02");
	CHECK(want.size() == 48 && !memcmp(b, want.data(), 48));

	// A controller that goes away holding Guide and a button lets go of both
	Pad q;
	q.start(1000);
	q.g.guideState = true;
	q.g.inputResend = false;
	gipProtoReleaseInput(&q.g);
	q.tx("07300102005b", 1000);
	CHECK(q.next(1000) == 48 && q.out[0] == GIP_CMD_INPUT);
	for (unsigned i = 4; i < 4 + GIP_SERIES_STAMP_AT; i++)
		CHECK(!q.out[i]);
	CHECK(q.g.inputResend && q.next(1000) == 0);
	puts("PASS input report");
}

int main()
{
	modeTable();
	descriptors();
	bootGuard();
	handshake();
	metadata();
	deviceId();
	power();
	security();
	malformed();
	rumble();
	padTones();
	input();
	return 0;
}
