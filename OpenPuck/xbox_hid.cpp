// xbox_hid.cpp -- see xbox_hid.h. Pure transforms: no BLE, no slots, no globals,
// so the host tests pin the exact numbers the link runs with.
#include "xbox_hid.h"

#include <string.h>

// Input notification layout (fw 5.x unified descriptor; docs/XBOXBT.md §1).
enum {
	XB_LX = 0,
	XB_LY = 2,
	XB_RX = 4,
	XB_RY = 6,
	XB_LT = 8,
	XB_RT = 10,
	XB_DIR = 12,
	XB_MAIN = 13,
	XB_CENTER = 14,
};

// Sticks arrive 0..0xFFFF centered at 0x7FFF. Subtracting the center first
// lands them on PuckInput's int16 center-0 axis (rest reads -1, inside the
// deadzone); a plain signed cast would put rest at +32767 -- full deflection.
static int16_t xboxAxis(const uint8_t *r, int off, bool flip)
{
	int v = (r[off] | (r[off + 1] << 8)) - 32768;

	if (flip)
		v = -1 - v;
	return (int16_t)(v > -XBOX_STICK_DZ && v < XBOX_STICK_DZ ? 0 : v);
}

// Triggers are 10-bit (0..0x3FF); >>2 brings them onto the 0..255 scale every
// mode builder expects.
static uint8_t xboxTrig(const uint8_t *r, int off)
{
	int v = (r[off] | (r[off + 1] << 8)) >> 2;

	return (uint8_t)(v > 255 ? 255 : v);
}

void xboxParseInput(const uint8_t *rep, PuckInput *out)
{
	uint32_t b = 0;

	// Main byte: A B . X Y . LB RB (bits 2/5 unused by the descriptor).
	if (rep[XB_MAIN] & 0x01u)
		b |= TB_A;
	if (rep[XB_MAIN] & 0x02u)
		b |= TB_B;
	if (rep[XB_MAIN] & 0x08u)
		b |= TB_X;
	if (rep[XB_MAIN] & 0x10u)
		b |= TB_Y;
	if (rep[XB_MAIN] & 0x40u)
		b |= TB_LB;
	if (rep[XB_MAIN] & 0x80u)
		b |= TB_RB;

	// Center byte. TB_VIEW/TB_MENU are named backwards with respect to the
	// physical buttons (triton.h): TB_VIEW is the Start-side bit, TB_MENU the
	// Select-side one. Xbox Start -> TB_VIEW, Xbox View -> TB_MENU.
	if (rep[XB_CENTER] & 0x04u)
		b |= TB_MENU; // View
	if (rep[XB_CENTER] & 0x08u)
		b |= TB_VIEW; // Start (Menu)
	if (rep[XB_CENTER] & 0x10u)
		b |= TB_STEAM; // Xbox guide
	if (rep[XB_CENTER] & 0x20u)
		b |= TB_L3;
	if (rep[XB_CENTER] & 0x40u)
		b |= TB_R3;

	// D-pad is a compass code with shared boundaries (2/4/6/8 are diagonals),
	// so each direction is a range test and diagonals light two bits.
	uint8_t d = rep[XB_DIR];
	if (d == 1u || d == 2u || d == 8u)
		b |= TB_DUP;
	if (d >= 2u && d <= 4u)
		b |= TB_DRT;
	if (d >= 4u && d <= 6u)
		b |= TB_DDN;
	if (d >= 6u && d <= 8u)
		b |= TB_DLF;
	// The Share button (octet 15) is dropped on purpose -- mapping it onto TB_QAM would leak into
	// QAM's wake/remap semantics (docs/XBOXBT.md §2).

	uint8_t lt = xboxTrig(rep, XB_LT);
	uint8_t rt = xboxTrig(rep, XB_RT);
	if (lt >= XBOX_TRIG_FULL)
		b |= TB_L2;
	if (rt >= XBOX_TRIG_FULL)
		b |= TB_R2;

	memset(out, 0, sizeof(*out));
	out->buttons = b;
	out->lx = xboxAxis(rep, XB_LX, false);
	out->ly = xboxAxis(rep, XB_LY, true);
	out->rx = xboxAxis(rep, XB_RX, false);
	out->ry = xboxAxis(rep, XB_RY, true);
	out->lt = lt;
	out->rt = rt;
	// 1 g on Z, in the Steam Controller's +/-2 g scale: lying flat.
	out->az = 16384;
}

// Output report 3: [enable bits][left trigger][right trigger][strong][weak]
// [sustain][release][repeats]; magnitudes 0..100, times in 10 ms.
#define RUMBLE_EN_WEAK 0x01u
#define RUMBLE_EN_STRONG 0x02u

static uint8_t percent(uint8_t v)
{
	return (uint8_t)((v * 100u + 127u) / 255u);
}

void xboxBuildRumble(uint8_t *out, uint8_t low, uint8_t high)
{
	memset(out, 0, XBOX_OUT_LEN);
	out[0] = RUMBLE_EN_WEAK | RUMBLE_EN_STRONG;
	out[3] = percent(low);
	out[4] = percent(high);
	out[5] = low || high ? XBOX_RUMBLE_SUSTAIN : 0u;
}

void xboxBuildIdentify(uint8_t *out)
{
	xboxBuildRumble(out, 180, 180);
	out[5] = 15;
	out[6] = 15;
	out[7] = 2;
}

static void put16(uint8_t *p, int v)
{
	p[0] = (uint8_t)v;
	p[1] = (uint8_t)(v >> 8);
}

void xboxBuildReport45(uint8_t *rep, uint8_t seq, const PuckInput *in)
{
	memset(rep, 0, XBOX_REP45_LEN);
	rep[0] = 0x45;
	rep[1] = seq;
	for (int i = 0; i < 4; i++)
		rep[2 + i] = (uint8_t)(in->buttons >> (8 * i));
	// trigU8() undoes this shift; the report's full pull is 0x8000.
	put16(&rep[6], in->lt << 7);
	put16(&rep[8], in->rt << 7);
	put16(&rep[10], in->lx);
	put16(&rep[12], in->ly);
	put16(&rep[14], in->rx);
	put16(&rep[16], in->ry);
	for (int i = 0; i < 4; i++)
		rep[30 + i] = (uint8_t)(in->imuTimestampUs >> (8 * i));
	put16(&rep[34], in->ax);
	put16(&rep[36], in->ay);
	put16(&rep[38], in->az);
}
