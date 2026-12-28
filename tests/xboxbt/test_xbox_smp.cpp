// Pairing crypto against the Core Specification's sample data (Vol 3 Part H
// 2.2.3 and 2.2.4), and the refusals. A whole pairing runs in test_xbox_link.
#include "check.h"
#include "xbox_smp.h"

#include <stddef.h>

extern "C" void jc2_port_random_bytes(uint8_t *out, size_t len)
{
	static uint8_t n;

	while (len--)
		*out++ = ++n;
}

// The specification prints values most significant octet first.
static void msb(const char *hex, uint8_t *out, int n)
{
	for (int i = 0; i < n; i++) {
		unsigned v = 0;

		sscanf(&hex[2 * i], "%2x", &v);
		out[n - 1 - i] = (uint8_t)v;
	}
}

static void testVectors()
{
	uint8_t k[16] = { 0 }, r[16], want[16], got[16], r1[16], r2[16];
	uint8_t preq[7], pres[7], ia[6], ra[6];

	msb("5783D52156AD6F0E6388274EC6702EE0", r, 16);
	msb("07071000000101", preq, 7);
	msb("05000800000302", pres, 7);
	msb("A1A2A3A4A5A6", ia, 6);
	msb("B1B2B3B4B5B6", ra, 6);
	msb("1E1E3FEF878988EAD2A74DC5BEF13B86", want, 16);
	xboxSmpC1(k, r, preq, pres, 1, ia, 0, ra, got);
	CHECK(!memcmp(got, want, 16));

	msb("000F0E0D0C0B0A091122334455667788", r1, 16);
	msb("010203040506070899AABBCCDDEEFF00", r2, 16);
	msb("9A1FE1F0E8B0F49B5B4216AE796DA062", want, 16);
	xboxSmpS1(k, r1, r2, got);
	CHECK(!memcmp(got, want, 16));
}

static const uint8_t A[6] = { 1, 2, 3, 4, 5, 6 };
static const uint8_t B[6] = { 9, 8, 7, 6, 5, 4 };

static void begin(xbox_smp_t *s)
{
	xbox_smp_pdu_t p;

	xboxSmpStart(s, 0, A, 0, B);
	CHECK(xboxSmpPop(s, &p));
	CHECK_EQ(p.len, 7);
	CHECK_EQ(p.data[0], 0x01);
	CHECK_EQ(p.data[3], 0x01); // bonding, no secure connections, no MITM
	CHECK(!xboxSmpPop(s, &p));
}

static void expectFail(xbox_smp_t *s, uint8_t reason)
{
	xbox_smp_pdu_t p;

	CHECK_EQ(s->state, XBS_FAILED);
	CHECK_EQ(s->fail_reason, reason);
	CHECK(xboxSmpPop(s, &p));
	CHECK_EQ(p.data[0], 0x05);
	CHECK_EQ(p.data[1], reason);
}

static void testRefusals()
{
	const uint8_t noBond[7] = { 2, 3, 0, 0, 16, 3, 3 };
	const uint8_t noLtk[7] = { 2, 3, 0, 1, 16, 3, 2 };
	const uint8_t good[7] = { 2, 3, 0, 9, 16, 3, 3 };
	const uint8_t refused[2] = { 5, 3 };
	uint8_t big[17] = { 3 };
	xbox_smp_t s;
	xbox_smp_pdu_t p;

	begin(&s);
	xboxSmpRx(&s, noBond, 7);
	expectFail(&s, XBS_ERR_AUTH_REQ);
	begin(&s);
	xboxSmpRx(&s, noLtk, 7);
	expectFail(&s, XBS_ERR_AUTH_REQ);
	begin(&s);
	xboxSmpRx(&s, good, 6);
	expectFail(&s, XBS_ERR_INVALID);

	begin(&s);
	xboxSmpRx(&s, refused, 2);
	CHECK_EQ(s.state, XBS_FAILED);
	CHECK_EQ(s.fail_reason, 3);
	CHECK(!xboxSmpPop(&s, &p));

	// a random that does not match the confirm
	begin(&s);
	xboxSmpRx(&s, good, 7);
	CHECK(xboxSmpPop(&s, &p) && p.data[0] == 3);
	xboxSmpRx(&s, big, 17);
	CHECK(xboxSmpPop(&s, &p) && p.data[0] == 4);
	big[0] = 4;
	xboxSmpRx(&s, big, 17);
	expectFail(&s, XBS_ERR_CONFIRM);
}

int main()
{
	testVectors();
	testRefusals();
	return finish("xbox_smp");
}
