#include "haptics.h"
#include "host.h"
#include "mode_ps5.h"

using host::Bytes;

// Boot with `slots` controllers connected and nothing left in the queues.
static void start(uint8_t slots)
{
	for (uint8_t s = 0; s < slots; s++)
		host::link(s);
	host::boot(g_ps5Ctl, MODE_PS5);
	host::run(10);
	host::relays.clear();
}

static void enqueue(uint8_t slot, uint8_t rid, uint8_t value)
{
	CHECK(relayEnqueue(rid, &value, 1, false, slot));
}

// First byte of everything relayed to `slot`, in order.
static Bytes relayed(uint8_t slot)
{
	Bytes values;
	for (const host::Relay &relay : host::relays)
		if (relay.slot == slot)
			values.push_back(relay.data.at(0));
	return values;
}

TEST(relay_sends_one_entry_per_slot_per_poll)
{
	start(2);
	for (uint8_t i = 1; i <= 3; i++)
		enqueue(0, 0x87, i);
	enqueue(1, 0x87, 9);
	CHECK(relayPending());
	host::run(1);
	CHECK_BYTES(relayed(0), { 1 });
	CHECK_BYTES(relayed(1), { 9 });
	host::run(5);
	CHECK_BYTES(relayed(0), { 1, 2, 3 });
	CHECK_BYTES(relayed(1), { 9 });
	CHECK(!relayPending());
}

TEST(relay_full_queue_keeps_the_latest_31)
{
	start(2);
	enqueue(1, 0x87, 0xAA);
	Bytes expected;
	for (uint8_t i = 0; i < 40; i++) {
		enqueue(0, 0x87, i);
		if (i >= 9)
			expected.push_back(i);
	}
	host::run(40);
	CHECK(relayed(0) == expected);
	CHECK_BYTES(relayed(1), { 0xAA });
}

TEST(relay_broadcast_skips_unbonded_slots)
{
	start(2);
	enqueue(0xFF, 0x9F, 7);
	// Bonding later must not deliver what was sent before
	host::link(2);
	host::run(5);
	CHECK_BYTES(relayed(0), { 7 });
	CHECK_BYTES(relayed(1), { 7 });
	for (const host::Relay &relay : host::relays)
		CHECK(relay.slot != 2 || relay.rid != 0x9F);
}

TEST(relay_rejects_bad_slots_and_truncates_long_payloads)
{
	start(1);
	uint8_t data[RELAY_MAXP + 1] = { 1 };
	CHECK(!relayEnqueue(0x87, data, 1, false, NSLOT));
	CHECK(relayEnqueue(0x87, data, sizeof data, false, 0));
	CHECK(relayEnqueue(0x83, nullptr, 0, false, 0, true));
	host::run(2);
	CHECK_EQ(host::relays.size(), 2);
	CHECK_EQ(host::relays[0].data.size(), RELAY_MAXP);
	CHECK(!host::relays[0].expectsReply);
	CHECK_EQ(host::relays[1].data.size(), 0);
	CHECK(host::relays[1].expectsReply);
}

TEST(relay_clear_empties_only_that_slot)
{
	start(2);
	enqueue(0, 0x87, 1);
	enqueue(1, 0x87, 2);
	relayClearSlot(0);
	relayClearSlot(NSLOT);
	host::run(3);
	CHECK_BYTES(relayed(0), {});
	CHECK_BYTES(relayed(1), { 2 });
}

TEST(reconnect_cancels_haptics_that_are_on)
{
	start(2);
	const uint8_t on82[] = { 1, 1, 0xF7 }, off82[] = { 1, 1, 0 };
	const uint8_t on80[] = { 4, 0xFF }, off80[] = { 0, 0 };
	for (uint8_t slot = 0; slot < 2; slot++) {
		enqueue(slot, 0x87, 0x11);
		relayEnqueue(0x82, on82, sizeof on82, true, slot);
		relayEnqueue(0x80, on80, sizeof on80, true, slot);
		relayEnqueue(0x82, off82, sizeof off82, true, slot);
		relayEnqueue(0x80, off80, sizeof off80, true, slot);
		enqueue(slot, 0x87, 0x22);
	}
	hapticOnReconnect(0);
	// Cancelled entries do not use up a poll turn
	host::run(4);
	CHECK_EQ(relayed(0).size(), 4);
	// The reconnect itself queues an IMU setting last
	host::run(4);
	std::vector<std::pair<uint8_t, uint8_t> > sent;
	for (const host::Relay &relay : host::relays)
		if (relay.slot == 0)
			sent.push_back({ relay.rid, relay.data.at(0) });
	CHECK_EQ(sent.size(), 5);
	sent.pop_back();
	CHECK(sent ==
	      (std::vector<std::pair<uint8_t, uint8_t> >{ { 0x87, 0x11 },
							  { 0x82, 1 },
							  { 0x80, 0 },
							  { 0x87, 0x22 } }));
	CHECK_BYTES(relayed(1), { 0x11, 1, 4, 1, 0, 0x22 });
}
