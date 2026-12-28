// The whole path -- pairing, reconnect, order, coexistence of two pads --
// against simulated controllers (sim_pad.h), with injected time.
#include "check.h"
#include "sim_pad.h"

#include <initializer_list>

#include "bonds.h"
#include "config.h"
#include "controllers.h"
#include "haptics.h"
#include "rf_link.h"
#include "triton.h"
#include "xbox_hid.h"
#include "xbox_link.h"

Slot g_slot[NSLOT];
PuckInput g_in[NSLOT];
unsigned long g_connReplyMs[NSLOT];
volatile uint8_t g_battery[NSLOT];
uint8_t g_xbtAuto = 1;
void saveCfg()
{
}

static std::deque<RelayMsg> s_relay[NSLOT];
void relayClearSlot(uint8_t slot)
{
	s_relay[slot].clear();
}
bool hapticPopRelayMsg(int slot, RelayMsg *out)
{
	if (s_relay[slot].empty())
		return false;
	*out = s_relay[slot].front();
	s_relay[slot].pop_front();
	return true;
}

struct Sink : IController {
	int count[NSLOT] = {};
	uint8_t last[NSLOT][46] = {};
	void begin() override
	{
	}
	void onReport45(int slot, const uint8_t *rep, bool fresh,
			uint8_t len) override
	{
		CHECK(fresh);
		CHECK_EQ(len, 46);
		count[slot]++;
		memcpy(last[slot], rep, 46);
	}
};
static Sink s_sink;
IController *g_active = &s_sink;

static uint32_t s_ms;
static uint32_t s_rng = 1;
static int s_loss; // percent, each way
static uint32_t s_stall = 1; // loop() period, ms
static std::vector<SimPad *> s_world;

static bool chance(int percent)
{
	s_rng = s_rng * 1103515245u + 12345u;
	return (int)((s_rng >> 16) % 100u) < percent;
}

static void run(uint32_t ms)
{
	for (uint32_t t = 0; t < ms; t++) {
		s_ms++;
		jc2_lb_set_now_us(s_ms * 1000u);
		if (s_ms % 10 == 0)
			for (SimPad *p : s_world)
				p->event(chance(s_loss), chance(s_loss),
					 chance(s_loss));
		if (s_ms % 30 == 0)
			for (SimPad *p : s_world)
				p->advertise();
		if (s_ms % s_stall == 0)
			xboxLinkPoll(s_ms);
	}
}

static xbt_info_t info()
{
	xbt_info_t i;

	xboxLinkInfo(&i);
	return i;
}

static void boot(bool wipe, std::initializer_list<int> steamSlots = {})
{
	for (SimPad *p : s_world)
		p->drop();
	jc2_lb_reset();
	xboxLinkTestReset(wipe);
	for (int s : steamSlots) {
		g_slot[s].used = true;
		g_slot[s].rec[0] = (uint8_t)(1 + s);
	}
	g_xbtAuto = 1;
	g_xbtTestMode = 0;
	s_loss = 0;
	s_ms += 2000;
	xboxLinkInit();
	xboxLinkPoll(s_ms);
}

static void pairOne(SimPad &p)
{
	p.on = p.pairing = true;
	xboxLinkPair();
	run(3000);
	CHECK_EQ(info().pair, XBT_PAIR_DONE);
	CHECK(p.bonded);
	CHECK(p.link >= 2);
	CHECK(p.subscribed);
	CHECK_EQ(p.requests_unencrypted, 0);
}

static void relay(int slot, uint8_t rid, Bytes d)
{
	RelayMsg m = {};

	m.rid = rid;
	m.len = (uint8_t)d.size();
	m.isHaptic = rid != 0x9F;
	memcpy(m.data, d.data(), d.size());
	s_relay[slot].push_back(m);
}

static void testPairAndStream()
{
	SimPad a(0x10);

	s_world = { &a };
	a.send_param_req = true;
	boot(true);
	run(500);
	CHECK(!xboxLinkRadioBusy()); // nothing paired: no radio time taken
	CHECK_EQ(a.link, -1);
	// a pad that is merely switched on is not picked up
	a.on = true;
	xboxLinkPair();
	run(2000);
	CHECK_EQ(info().pair, XBT_PAIR_SCANNING);
	CHECK_EQ(info().pair_secs, 58);
	a.pairing = true;
	run(3000);

	xbt_info_t i = info();
	CHECK_EQ(i.pair, XBT_PAIR_DONE);
	CHECK_EQ(i.pad[0].state, XBP_READY);
	CHECK_EQ(i.pad[0].slot, 0);
	CHECK_EQ(i.pad[0].pid, 0x0B13);
	CHECK_EQ(i.pad[0].battery, 87);
	CHECK_EQ(i.pad[0].interval_125, 8);
	CHECK_EQ(a.interval, 8);
	CHECK(!memcmp(i.pad[0].addr, a.mac, 6));
	CHECK_EQ(i.pad[1].state, XBP_EMPTY);
	CHECK_EQ(a.params_rejected, 1);
	CHECK(g_slot[0].used && g_slot[0].ble);

	a.input(0xFFFF, 0x01);
	run(30);
	CHECK_EQ(g_in[0].buttons, TB_A);
	CHECK_EQ(g_in[0].lx, 32767);
	CHECK_EQ(s_sink.last[0][0], 0x45);
	CHECK_EQ(btnsOf(s_sink.last[0]), TB_A);
	// an idle pad stays connected and keeps reporting
	int n = s_sink.count[0];
	run(5000);
	CHECK(s_ms - g_connReplyMs[0] < 5);
	CHECK(s_sink.count[0] - n >= 400);

	// rumble: 0x80 [type][intensity][low u16][gain][high u16][gain]
	a.outputs.clear();
	for (int k = 0; k < 5; k++)
		relay(0, 0x80, { 4, 0, 0xFF, 0, 0xFF, 0, 0, 0x80, 0 });
	run(200);
	CHECK_EQ(a.outputs.size(), 1);
	if (!a.outputs.empty()) {
		CHECK_EQ(a.outputs[0].size(), 8);
		CHECK_EQ(a.outputs[0][3], 100);
		CHECK_EQ(a.outputs[0][4], 50);
	}
	relay(0, 0x80, Bytes(9, 0));
	run(100);
	CHECK_EQ(a.outputs.size(), 2);
	CHECK_EQ(a.outputs.back()[3], 0);
	xboxLinkIdentify(0);
	run(100);
	CHECK_EQ(a.outputs.size(), 3);
	CHECK_EQ(a.outputs.back()[7], 2);

	// link loss releases the input and shows the slot as gone
	a.input(0xFFFF, 0x01);
	run(30);
	a.on = false;
	a.drop();
	run(20);
	CHECK_EQ(g_in[0].buttons, 0);
	CHECK_EQ(btnsOf(s_sink.last[0]), 0);
	CHECK_EQ(g_connReplyMs[0], 0);
	CHECK_EQ(info().pad[0].state, XBP_SEARCHING);
	// and it comes back by itself, with the stored key
	a.on = true;
	run(3000);
	CHECK_EQ(info().pad[0].state, XBP_READY);
	CHECK(!a.with_stk && a.secured);
}

static void testTwoPadsKeepOrder()
{
	SimPad a(0x10), b(0x20);

	s_world = { &a, &b };
	boot(true, { 1 }); // a Steam Controller sits in slot 1
	pairOne(a);
	pairOne(b);
	CHECK_EQ(info().pad[0].slot, 0);
	CHECK_EQ(info().pad[1].slot, 2);
	CHECK_EQ(info().pad[0].state, XBP_READY);
	a.input(0x8000, 0x01);
	b.input(0x8000, 0x02);
	run(50);
	CHECK_EQ(g_in[0].buttons, TB_A);
	CHECK_EQ(g_in[2].buttons, TB_B);

	// reboot; b is switched on long before a
	a.on = b.on = false;
	boot(false, { 1 });
	b.on = true;
	run(3000);
	a.on = true;
	run(3000);
	a.input(0x8000, 0x01);
	b.input(0x8000, 0x02);
	run(50);
	CHECK_EQ(g_in[0].buttons, TB_A);
	CHECK_EQ(g_in[2].buttons, TB_B);

	// swap takes effect at once, without touching the links
	int la = a.link, lb = b.link;
	xboxLinkSwap();
	run(50);
	CHECK_EQ(a.link, la);
	CHECK_EQ(b.link, lb);
	CHECK_EQ(g_in[0].buttons, TB_B);
	CHECK_EQ(g_in[2].buttons, TB_A);
	CHECK_EQ(g_battery[0], 87);
	// and is remembered
	a.on = b.on = false;
	boot(false, { 1 });
	a.on = true;
	run(3000);
	a.input(0x8000, 0x01);
	run(50);
	CHECK_EQ(g_in[2].buttons, TB_A);
	CHECK_EQ(g_in[0].buttons, 0);

	// a Steam Controller bond imported into slot 0 displaces b; it stays
	// ahead of a
	a.on = false;
	boot(false, { 0, 1 });
	CHECK(info().pad[0].slot != 0xFF && info().pad[1].slot != 0xFF);
	CHECK(info().pad[1].slot < info().pad[0].slot);
	CHECK(!g_slot[0].ble && !g_slot[1].ble);

	// unpairing one leaves the other's place alone
	uint8_t sa = info().pad[0].slot;
	xboxLinkUnpair(1);
	CHECK_EQ(info().pad[1].state, XBP_EMPTY);
	CHECK_EQ(info().pad[0].slot, sa);
	boot(false, { 0, 1 });
	CHECK_EQ(info().pad[1].state, XBP_EMPTY);
	CHECK_EQ(info().pad[0].slot, sa);
}

static void testLossyLink()
{
	for (int seed = 1; seed <= 12; seed++) {
		SimPad a(0x10), b(0x20);

		s_world = { &a, &b };
		boot(true);
		s_rng = (uint32_t)seed * 7919u;
		s_loss = 25;
		a.on = a.pairing = true;
		xboxLinkPair();
		run(12000);
		CHECK_EQ(info().pair, XBT_PAIR_DONE);
		b.on = b.pairing = true;
		xboxLinkPair();
		run(12000);
		CHECK_EQ(info().pair, XBT_PAIR_DONE);
		CHECK_EQ(info().pad[0].state, XBP_READY);
		CHECK_EQ(info().pad[1].state, XBP_READY);
		b.input(0x8000, 0x08);
		run(500);
		CHECK_EQ(g_in[1].buttons, TB_X);
	}
}

// A loop() held up for several connection events, as by a flash erase, and
// CONNECT_INDs the pad did not hear.
static void testSlowLoopAndMissedConnect()
{
	SimPad a(0x10);

	s_world = { &a };
	boot(true);
	s_stall = 45;
	a.deaf = 3;
	pairOne(a);
	CHECK_EQ(a.deaf, 0);
	a.deaf = 2;
	a.drop();
	run(8000);
	CHECK_EQ(info().pad[0].state, XBP_READY);
	s_stall = 1;
}

static void testPairingErrors()
{
	SimPad a(0x10), b(0x20), c(0x30), m(0x40);

	s_world = { &a, &b, &c, &m };
	m.mouse = true;
	boot(true);
	xboxLinkPair();
	run(59000);
	CHECK_EQ(info().pair, XBT_PAIR_SCANNING);
	run(2000);
	CHECK_EQ(info().pair, XBT_PAIR_FAILED);
	CHECK_EQ(info().pair_err, XBT_ERR_TIMEOUT);
	CHECK(!xboxLinkRadioBusy());

	// a Swift Pair mouse is tried, turned down, and does not end the scan
	m.on = m.pairing = true;
	xboxLinkPair();
	run(3000);
	CHECK_EQ(info().pair, XBT_PAIR_SCANNING);
	CHECK_EQ(info().pad[0].state, XBP_EMPTY);
	CHECK(!g_slot[0].used);
	m.pairing = true;
	a.on = a.pairing = true;
	run(4000);
	CHECK_EQ(info().pair, XBT_PAIR_DONE);
	CHECK(!memcmp(info().pad[0].addr, a.mac, 6));
	m.on = false;

	// cancel in the middle
	b.on = b.pairing = true;
	xboxLinkPair();
	run(150);
	xboxLinkPairCancel();
	run(1000);
	CHECK_EQ(info().pair, XBT_PAIR_IDLE);
	CHECK_EQ(info().pad[1].state, XBP_EMPTY);
	CHECK_EQ(b.link, -1);
	b.pairing = true;
	pairOne(b);

	// both positions taken
	c.on = c.pairing = true;
	xboxLinkPair();
	run(500);
	CHECK_EQ(info().pair_err, XBT_ERR_FULL);
	CHECK_EQ(c.link, -1);
	c.on = false;

	// a known pad that forgot us says so, and can be paired again in place
	a.drop();
	a.bonded = false;
	run(1500);
	CHECK_EQ(info().pad[0].err, XBT_ERR_KEY_LOST);
	a.pairing = true;
	xboxLinkPair();
	run(3000);
	CHECK_EQ(info().pair, XBT_PAIR_DONE);
	CHECK_EQ(info().pad[0].state, XBP_READY);
	CHECK_EQ(info().pad[0].slot, 0);
	CHECK_EQ(info().pad[1].state, XBP_READY);

	boot(true, { 0, 1, 2, 3 });
	xboxLinkPair();
	CHECK_EQ(info().pair_err, XBT_ERR_NO_SLOT);
}

static void testLifecycle()
{
	SimPad a(0x10);

	s_world = { &a };
	boot(true);
	pairOne(a);

	// put into pairing mode for another host: hands off
	a.drop();
	a.pairing = true;
	run(5000);
	CHECK_EQ(a.link, -1);
	CHECK_EQ(info().pad[0].state, XBP_SEARCHING);
	a.pairing = false;
	run(2000);
	CHECK_EQ(info().pad[0].state, XBP_READY);

	// disconnect holds until the pad has been off for a while
	xboxLinkDisconnect(0);
	run(1000);
	CHECK_EQ(a.link, -1);
	CHECK_EQ(info().pad[0].state, XBP_HOLD);
	run(20000);
	CHECK_EQ(info().pad[0].state, XBP_HOLD);
	a.on = false;
	run(11000);
	CHECK_EQ(info().pad[0].state, XBP_SEARCHING);
	a.on = true;
	run(2000);
	CHECK_EQ(info().pad[0].state, XBP_READY);
	// Steam's "turn off controller" does the same; Connect overrides it
	relay(0, 0x9F, { 0x6F, 0x66, 0x66, 0x21 });
	run(1000);
	CHECK_EQ(info().pad[0].state, XBP_HOLD);
	xboxLinkConnect(0);
	run(2000);
	CHECK_EQ(info().pad[0].state, XBP_READY);

	// auto-reconnect off
	xboxLinkSetAuto(false);
	CHECK_EQ(info().pad[0].state, XBP_READY);
	a.drop();
	run(3000);
	CHECK_EQ(info().pad[0].state, XBP_OFF);
	CHECK(!xboxLinkRadioBusy());
	xboxLinkConnect(0);
	run(2000);
	CHECK_EQ(info().pad[0].state, XBP_READY);
	xboxLinkSetAuto(true);

	xboxLinkAction(XBT_ACT_UNPAIR | 0);
	CHECK(!g_slot[0].used);
	run(1000);
	CHECK_EQ(a.link, -1);
	CHECK_EQ(info().pad[0].state, XBP_EMPTY);
	CHECK(!xboxLinkRadioBusy());

	g_xbtTestMode = MODE_SW_JC2;
	run(10);
	xboxLinkPair();
	CHECK_EQ(info().pair_err, XBT_ERR_BLOCKED);
	CHECK(info().blocked);
}

int main()
{
	testPairAndStream();
	testTwoPadsKeepOrder();
	testLossyLink();
	testSlowLoopAndMissedConnect();
	testPairingErrors();
	testLifecycle();
	return finish("xbox_link");
}
