// Report decode / encode (xbox_hid.cpp).
#include "check.h"
#include "xbox_hid.h"

static void put16(uint8_t *p, unsigned v)
{
	p[0] = (uint8_t)v;
	p[1] = (uint8_t)(v >> 8);
}

static void rest(uint8_t *r)
{
	memset(r, 0, XBOX_IN_LEN);
	for (int i = 0; i < 8; i += 2)
		put16(&r[i], 0x8000);
}

static uint32_t buttons(int off, uint8_t v)
{
	uint8_t r[XBOX_IN_LEN];
	PuckInput in;

	rest(r);
	r[off] = v;
	xboxParseInput(r, &in);
	return in.buttons;
}

static void testButtons()
{
	CHECK_EQ(buttons(13, 0x01), TB_A);
	CHECK_EQ(buttons(13, 0x02), TB_B);
	CHECK_EQ(buttons(13, 0x08), TB_X);
	CHECK_EQ(buttons(13, 0x10), TB_Y);
	CHECK_EQ(buttons(13, 0x40), TB_LB);
	CHECK_EQ(buttons(13, 0x80), TB_RB);
	CHECK_EQ(buttons(14, 0x04), TB_MENU);
	CHECK_EQ(buttons(14, 0x08), TB_VIEW);
	CHECK_EQ(buttons(14, 0x10), TB_STEAM);
	CHECK_EQ(buttons(14, 0x20), TB_L3);
	CHECK_EQ(buttons(14, 0x40), TB_R3);
	CHECK_EQ(buttons(15, 0x01), 0);
	static const uint32_t DIR[9] = { 0,	  TB_DUP, TB_DUP | TB_DRT,
					 TB_DRT,  TB_DDN | TB_DRT,
					 TB_DDN,  TB_DDN | TB_DLF,
					 TB_DLF,  TB_DUP | TB_DLF };
	for (int d = 0; d < 9; d++)
		CHECK_EQ(buttons(12, (uint8_t)d), DIR[d]);
	// no input may ever form the mode-switch chord
	for (int off = 12; off < 16; off++)
		CHECK_EQ(buttons(off, 0xFF) & CHORD_BACK4, 0);
}

static void testAxes()
{
	uint8_t r[XBOX_IN_LEN];
	PuckInput in;

	rest(r);
	xboxParseInput(r, &in);
	CHECK(!in.lx && !in.ly && !in.rx && !in.ry);
	CHECK(!in.lt && !in.rt && !in.buttons);
	CHECK_EQ(in.az, 16384);
	put16(&r[0], 0x7FFF);
	put16(&r[2], 0x7FFF);
	xboxParseInput(r, &in);
	CHECK(!in.lx && !in.ly);

	// HID 0 is left / up; PuckInput is negative left, positive up
	for (int i = 0; i < 8; i += 2)
		put16(&r[i], 0);
	xboxParseInput(r, &in);
	CHECK_EQ(in.lx, -32768);
	CHECK_EQ(in.ly, 32767);
	CHECK_EQ(in.rx, -32768);
	CHECK_EQ(in.ry, 32767);
	for (int i = 0; i < 8; i += 2)
		put16(&r[i], 0xFFFF);
	xboxParseInput(r, &in);
	CHECK_EQ(in.lx, 32767);
	CHECK_EQ(in.ly, -32768);
	CHECK_EQ(in.ry, -32768);

	put16(&r[8], 0x3FF);
	put16(&r[10], 0x200);
	xboxParseInput(r, &in);
	CHECK_EQ(in.lt, 255);
	CHECK_EQ(in.rt, 128);
	CHECK_EQ(in.buttons, TB_L2);
}

static void testRumble()
{
	uint8_t o[XBOX_OUT_LEN];

	// [enable: weak 1, strong 2][trig L][trig R][strong][weak][on][off][n]
	xboxBuildRumble(o, 255, 0);
	CHECK_EQ(o[0], 3);
	CHECK_EQ(o[1] | o[2], 0);
	CHECK_EQ(o[3], 100);
	CHECK_EQ(o[4], 0);
	CHECK_EQ(o[5], 255);
	CHECK_EQ(o[6] | o[7], 0);
	xboxBuildRumble(o, 0, 128);
	CHECK_EQ(o[3], 0);
	CHECK_EQ(o[4], 50);
	// a stop has to address the motors it stops
	xboxBuildRumble(o, 0, 0);
	CHECK_EQ(o[0], 3);
	CHECK_EQ(o[3] | o[4] | o[5], 0);
}

// The synthesized report must decode back to the same input with the decoders
// every consumer uses.
static void testReport45()
{
	PuckInput in;
	uint8_t rep[XBOX_REP45_LEN];
	int16_t v[6];

	memset(&in, 0, sizeof in);
	in.buttons = TB_A | TB_L3 | TB_STEAM | TB_L2;
	in.lx = -32768;
	in.ly = 32767;
	in.rx = 1234;
	in.ry = -4321;
	in.lt = 255;
	in.rt = 77;
	in.az = 16384;
	xboxBuildReport45(rep, 9, &in);
	CHECK_EQ(rep[0], 0x45);
	CHECK_EQ(rep[1], 9);
	CHECK_EQ(btnsOf(rep), in.buttons);
	CHECK_EQ(trigU8(u16off(rep, 4)), 255);
	CHECK_EQ(trigU8(u16off(rep, 6)), 77);
	CHECK_EQ(s16off(rep, 8), in.lx);
	CHECK_EQ(s16off(rep, 10), in.ly);
	CHECK_EQ(s16off(rep, 12), in.rx);
	CHECK_EQ(s16off(rep, 14), in.ry);
	for (int i = 0; i < 6; i++)
		v[i] = (int16_t)(rep[0x22 + 2 * i] | rep[0x23 + 2 * i] << 8);
	CHECK(!v[0] && !v[1] && v[2] == 16384 && !v[3] && !v[4] && !v[5]);
}

int main()
{
	testButtons();
	testAxes();
	testRumble();
	testReport45();
	return finish("xbox_hid");
}
