#include "seriouspuck/rumble.hpp"

#include "check.hpp"

using namespace seriouspuck;

namespace
{

// [0][mask][LT][RT][left][right][on 10 ms][off 10 ms][repeat]
void test_ends_by_itself()
{
	RumblePlayer p;
	GipRumble r;
	const uint8_t cmd[] = { 0, 0x0F, 10, 20, 30, 200, 5, 0, 0 };
	p.apply(cmd, sizeof cmd, 100);
	CHECK(p.tick(100, r));
	CHECK_EQ(r.left_trigger, 10);
	CHECK_EQ(r.right_trigger, 20);
	CHECK_EQ(r.left, 30);
	CHECK_EQ(r.right, 100); // clamped
	CHECK(!p.tick(149, r));
	CHECK_EQ(r.left, 30);
	CHECK(p.tick(150, r));
	CHECK_EQ(r.left + r.right + r.left_trigger + r.right_trigger, 0);
}

void test_mask_leaves_other_motors_alone()
{
	RumblePlayer p;
	GipRumble r;
	const uint8_t left[] = { 0, 0x02, 9, 9, 40, 9, 255, 0, 255 };
	const uint8_t trigger[] = { 0, 0x04, 0, 70, 0, 0, 5, 0, 0 };
	p.apply(left, sizeof left, 0);
	p.apply(trigger, sizeof trigger, 0);
	p.tick(0, r);
	CHECK_EQ(r.left, 40);
	CHECK_EQ(r.right, 0);
	CHECK_EQ(r.left_trigger, 0);
	CHECK_EQ(r.right_trigger, 70);
	p.tick(60, r);
	CHECK_EQ(r.left, 40);
	CHECK_EQ(r.right_trigger, 0);
	// no duration: everything stops, whatever the mask
	const uint8_t none[] = { 0, 0x04, 0, 0, 0, 0, 0, 0, 0 };
	p.apply(none, sizeof none, 70);
	CHECK(p.tick(70, r));
	CHECK_EQ(r.left, 0);
}

void test_repeats_with_pauses()
{
	RumblePlayer p;
	GipRumble r;
	const uint8_t cmd[] = { 0, 0x01, 0, 0, 0, 50, 2, 3, 1 };
	p.apply(cmd, sizeof cmd, 0);
	const auto right = [&](uint32_t now) {
		p.tick(now, r);
		return r.right;
	};
	CHECK_EQ(right(10), 50);
	CHECK_EQ(right(20), 0);
	CHECK_EQ(right(49), 0);
	CHECK_EQ(right(50), 50);
	CHECK_EQ(right(70), 0);
	CHECK_EQ(right(500), 0);
}

void test_repeat_without_pause_is_steady()
{
	RumblePlayer p;
	GipRumble r;
	const uint8_t cmd[] = { 0, 0x02, 0, 0, 60, 0, 255, 0, 1 };
	p.apply(cmd, sizeof cmd, 0);
	CHECK(p.tick(0, r));
	CHECK(!p.tick(2550, r));
	CHECK_EQ(r.left, 60);
	CHECK(p.tick(5100, r));
	CHECK_EQ(r.left, 0);
}

void test_trigger_tone()
{
	TriggerTone t;
	uint8_t out[TriggerTone::kLength];
	CHECK(!t.tick(1, 0, 200, 0, out)); // nothing to end
	CHECK(t.tick(1, 100, 200, 0, out));
	CHECK_EQ(out[0], 1);
	CHECK_EQ((int8_t)out[1], 9);
	CHECK_EQ(out[2], 220);
	const int loud = (int8_t)out[1];
	CHECK(!t.tick(1, 100, 200, 49, out));
	CHECK(t.tick(1, 100, 200, 50, out)); // refreshed before it ends
	CHECK(t.tick(1, 20, 200, 51, out)); // a jump goes out at once
	CHECK((int8_t)out[1] < loud);
	CHECK(out[2] < 176);
	// never on the trackpad's own ring
	for (int s = 1; s <= 100; s++) {
		TriggerTone each;
		CHECK(each.tick(0, (uint8_t)s, 200, 0, out));
		CHECK(out[2] < 180 || out[2] > 195);
	}
	CHECK(t.tick(1, 0, 200, 60, out));
	CHECK_EQ((int8_t)out[1], -128);
	CHECK(!t.tick(1, 0, 200, 61, out));
}

} // namespace

int main()
{
	test_ends_by_itself();
	test_mask_leaves_other_motors_alone();
	test_repeats_with_pauses();
	test_repeat_without_pause_is_steady();
	test_trigger_tone();
	return test_result("rumble_test");
}
