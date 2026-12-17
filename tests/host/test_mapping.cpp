#include "host.h"
#include "gamepad_util.h"

using host::Bytes;

TEST(stick_scaling_covers_full_range)
{
	CHECK_EQ(swStick(0, false), 0x80);
	CHECK_EQ(swStick(INT16_MIN, false), 0x00);
	CHECK_EQ(swStick(INT16_MAX, false), 0xFF);
	// Inverting the minimum has no int8 twin; it must clamp, not wrap to 0
	CHECK_EQ(swStick(INT16_MIN, true), 0xFF);
}

TEST(trigger_saturates_at_half_scale)
{
	CHECK_EQ(trigU8(0), 0);
	CHECK_EQ(trigU8(0x4000), 0x80);
	CHECK_EQ(trigU8(0x8000), 0xFF);
	CHECK_EQ(trigU8(0xFFFF), 0xFF);
}

TEST(hat_reports_all_eight_directions)
{
	CHECK_EQ(psHatNibble(0), 8);
	CHECK_EQ(psHatNibble(TB_DUP), 0);
	CHECK_EQ(psHatNibble(TB_DUP | TB_DRT), 1);
	CHECK_EQ(psHatNibble(TB_DRT), 2);
	CHECK_EQ(psHatNibble(TB_DRT | TB_DDN), 3);
	CHECK_EQ(psHatNibble(TB_DDN), 4);
	CHECK_EQ(psHatNibble(TB_DDN | TB_DLF), 5);
	CHECK_EQ(psHatNibble(TB_DLF), 6);
	CHECK_EQ(psHatNibble(TB_DLF | TB_DUP), 7);
}

TEST(pad_blend_uses_the_stronger_source_per_axis)
{
	g_padStick[0] = PS_LEFT;
	g_in[0].buttons = TB_LPADT;
	g_in[0].lx = INT16_MIN;
	g_in[0].ly = 100;
	g_in[0].lpx = INT16_MAX;
	g_in[0].lpy = -5000;
	g_in[0].rx = 42;
	int16_t lx, ly, rx, ry;
	slotSticks(0, &lx, &ly, &rx, &ry);
	CHECK_EQ(lx, INT16_MIN);
	CHECK_EQ(ly, -5000);
	CHECK_EQ(rx, 42);
}

TEST(untouched_pad_leaves_stick_alone)
{
	g_padStick[1] = PS_RIGHT;
	g_in[0].rx = 1000;
	g_in[0].rpx = 30000;
	int16_t lx, ly, rx, ry;
	slotSticks(0, &lx, &ly, &rx, &ry);
	CHECK_EQ(rx, 1000);
}

TEST(paddles_remap_to_configured_buttons)
{
	const uint8_t back[4] = { 1, 12, 19, 0 };
	for (int i = 0; i < 4; i++)
		g_back[i] = back[i];
	CHECK_EQ(psButtonsFromSteam(TB_L4), TB_L4 | TB_A);
	CHECK_EQ(psButtonsFromSteam(TB_R4), TB_R4 | TB_DUP);
	CHECK_EQ(psButtonsFromSteam(TB_L5), TB_L5 | TB_L2);
	CHECK_EQ(psButtonsFromSteam(TB_R5), TB_R5);
}

TEST(mode_switch_chord_hides_its_buttons)
{
	for (uint8_t &code : g_back)
		code = 0;
	const uint32_t back4 = TB_L4 | TB_R4 | TB_L5 | TB_R5;
	CHECK_EQ(psButtonsFromSteam(back4 | TB_A | TB_B | TB_DUP), back4);
	// Three paddles are ordinary play, not the chord
	CHECK_EQ(psButtonsFromSteam(TB_L4 | TB_R4 | TB_L5 | TB_A),
		 TB_L4 | TB_R4 | TB_L5 | TB_A);
}

TEST(touch_point_packs_twelve_bit_coordinates)
{
	Bytes point(4);
	touchPackPoint(point.data(), 0, true, 0x123, 0x456);
	CHECK_BYTES(point, { 0x00, 0x23, 0x61, 0x45 });
	touchPackPoint(point.data(), 0, false, 0x123, 0x456);
	CHECK_BYTES(point, { 0x80, 0x00, 0x00, 0x00 });
}

TEST(touch_id_changes_only_on_new_contact)
{
	Bytes pts(8);
	touchPackPadsStateful(0, pts.data(), true, false, 10, 10, 0, 0);
	uint8_t first = pts[0];
	CHECK(!(first & 0x80));
	touchPackPadsStateful(0, pts.data(), true, false, 20, 10, 0, 0);
	CHECK_EQ(pts[0], first);
	touchPackPadsStateful(0, pts.data(), false, false, 0, 0, 0, 0);
	CHECK_EQ(pts[0], first | 0x80);
	touchPackPadsStateful(0, pts.data(), true, false, 10, 10, 0, 0);
	CHECK_EQ(pts[0], first + 1);
}

TEST(imu_clock_unwraps_sixteen_bit_ticks)
{
	CHECK_EQ(tritonTimestamp47Us(0, 0xFFFF), 0xFFFFu * 32);
	CHECK_EQ(tritonTimestamp47Us(0, 0x0001), 0x10001u * 32);
	// Each slot keeps its own clock
	CHECK_EQ(tritonTimestamp47Us(1, 5), 5 * 32);
	tritonTimestamp47Reset(0);
	CHECK_EQ(tritonTimestamp47Us(0, 3), 3 * 32);
}
