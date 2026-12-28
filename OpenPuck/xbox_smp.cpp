// xbox_smp.cpp -- see xbox_smp.h.
#include "xbox_smp.h"

#include <string.h>

#include "src/libjoycon2/jc2_crypto.h"
#include "src/libjoycon2/jc2_port.h"

enum {
	OP_PAIRING_REQ = 0x01,
	OP_PAIRING_RSP = 0x02,
	OP_CONFIRM = 0x03,
	OP_RANDOM = 0x04,
	OP_FAILED = 0x05,
	OP_ENC_INFO = 0x06,
	OP_CENTRAL_IDENT = 0x07,
	OP_IDENT_INFO = 0x08,
	OP_IDENT_ADDR = 0x09,
	OP_SIGNING_INFO = 0x0A,
	OP_SECURITY_REQ = 0x0B,
};

#define DIST_ENC 0x01u
#define DIST_ID 0x02u
#define AUTH_BONDING 0x01u
#define IO_NO_INPUT_NO_OUTPUT 0x03u

#define KEY_BIT(op) ((uint8_t)(1u << ((op) - OP_ENC_INFO)))
#define Q_DEPTH (sizeof(((xbox_smp_t *)0)->q) / sizeof(xbox_smp_pdu_t))

// Just Works: the temporary key is zero.
static const uint8_t TK[16] = { 0 };

static void reverse16(uint8_t out[16], const uint8_t in[16])
{
	for (int i = 0; i < 16; i++)
		out[i] = in[15 - i];
}

// AES takes its operands most significant octet first, the Security Manager
// carries them least significant first.
void xboxSmpE(const uint8_t key[16], const uint8_t in[16], uint8_t out[16])
{
	uint8_t k[16], p[16], c[16];

	reverse16(k, key);
	reverse16(p, in);
	jc2_aes128_ecb_be(k, p, c);
	reverse16(out, c);
}

void xboxSmpC1(const uint8_t k[16], const uint8_t r[16], const uint8_t preq[7],
	       const uint8_t pres[7], uint8_t iat, const uint8_t ia[6],
	       uint8_t rat, const uint8_t ra[6], uint8_t out[16])
{
	uint8_t p1[16], p2[16], t[16];

	p1[0] = iat;
	p1[1] = rat;
	memcpy(&p1[2], preq, 7);
	memcpy(&p1[9], pres, 7);
	memcpy(&p2[0], ra, 6);
	memcpy(&p2[6], ia, 6);
	memset(&p2[12], 0, 4);
	for (int i = 0; i < 16; i++)
		t[i] = r[i] ^ p1[i];
	xboxSmpE(k, t, t);
	for (int i = 0; i < 16; i++)
		t[i] ^= p2[i];
	xboxSmpE(k, t, out);
}

void xboxSmpS1(const uint8_t k[16], const uint8_t r1[16], const uint8_t r2[16],
	       uint8_t out[16])
{
	uint8_t r[16];

	memcpy(&r[0], r2, 8);
	memcpy(&r[8], r1, 8);
	xboxSmpE(k, r, out);
}

static void queue(xbox_smp_t *s, uint8_t op, const uint8_t *data, uint8_t len)
{
	xbox_smp_pdu_t *q = &s->q[s->qt % Q_DEPTH];

	if ((uint8_t)(s->qt - s->qh) >= Q_DEPTH)
		return;
	q->len = (uint8_t)(len + 1u);
	q->data[0] = op;
	memcpy(&q->data[1], data, len);
	s->qt++;
}

static void fail(xbox_smp_t *s, uint8_t reason, bool tell)
{
	s->state = XBS_FAILED;
	s->fail_reason = reason;
	s->qh = s->qt = 0;
	if (tell)
		queue(s, OP_FAILED, &reason, 1);
}

void xboxSmpStart(xbox_smp_t *s, uint8_t iat, const uint8_t ia[6], uint8_t rat,
		  const uint8_t ra[6])
{
	static const uint8_t req[7] = {
		OP_PAIRING_REQ,		IO_NO_INPUT_NO_OUTPUT,
		0x00 /* no OOB data */, AUTH_BONDING,
		16 /* key size */,	DIST_ENC | DIST_ID,
		DIST_ENC | DIST_ID,
	};

	memset(s, 0, sizeof *s);
	s->iat = iat;
	s->rat = rat;
	memcpy(s->ia, ia, 6);
	memcpy(s->ra, ra, 6);
	memcpy(s->preq, req, 7);
	jc2_port_random_bytes(s->mrand, 16);
	queue(s, req[0], &req[1], 6);
	s->state = XBS_WAIT_RSP;
}

static void sendOurKeys(xbox_smp_t *s)
{
	uint8_t dist = s->pres[5];
	uint8_t buf[16];

	// These keys would serve a connection with the roles swapped, which
	// never happens. They go out because the pad only considers itself
	// bonded once it has received everything it agreed to.
	if (dist & DIST_ENC) {
		jc2_port_random_bytes(buf, 16);
		queue(s, OP_ENC_INFO, buf, 16);
		jc2_port_random_bytes(buf, 10);
		queue(s, OP_CENTRAL_IDENT, buf, 10);
	}
	if (dist & DIST_ID) {
		jc2_port_random_bytes(buf, 16);
		queue(s, OP_IDENT_INFO, buf, 16);
		buf[0] = s->iat;
		memcpy(&buf[1], s->ia, 6);
		queue(s, OP_IDENT_ADDR, buf, 7);
	}
	s->state = XBS_DONE;
}

static void onPairingRsp(xbox_smp_t *s, const uint8_t *pdu)
{
	uint8_t confirm[16];

	memcpy(s->pres, pdu, 7);
	s->key_size = pdu[4];
	if (s->key_size < 7u || s->key_size > 16u) {
		fail(s, XBS_ERR_KEY_SIZE, true);
		return;
	}
	// Without bonding and an LTK there is nothing to reconnect with. The
	// SC bit in the response is irrelevant: we did not offer it.
	if (!(pdu[3] & AUTH_BONDING) || !(pdu[6] & DIST_ENC)) {
		fail(s, XBS_ERR_AUTH_REQ, true);
		return;
	}
	s->want = KEY_BIT(OP_ENC_INFO) | KEY_BIT(OP_CENTRAL_IDENT);
	if (pdu[6] & DIST_ID)
		s->want |= KEY_BIT(OP_IDENT_INFO) | KEY_BIT(OP_IDENT_ADDR);
	xboxSmpC1(TK, s->mrand, s->preq, s->pres, s->iat, s->ia, s->rat, s->ra,
		  confirm);
	queue(s, OP_CONFIRM, confirm, 16);
	s->state = XBS_WAIT_CONFIRM;
}

static void onRandom(xbox_smp_t *s, const uint8_t srand[16])
{
	uint8_t expect[16];

	xboxSmpC1(TK, srand, s->preq, s->pres, s->iat, s->ia, s->rat, s->ra,
		  expect);
	if (memcmp(expect, s->sconfirm, 16) != 0) {
		fail(s, XBS_ERR_CONFIRM, true);
		return;
	}
	xboxSmpS1(TK, srand, s->mrand, s->stk);
	// A shortened key keeps its least significant octets.
	memset(&s->stk[s->key_size], 0, 16u - s->key_size);
	s->state = XBS_WAIT_ENC;
}

static void onKey(xbox_smp_t *s, const uint8_t *pdu)
{
	uint8_t bit = KEY_BIT(pdu[0]);

	switch (pdu[0]) {
	case OP_ENC_INFO:
		memcpy(s->key.ltk, &pdu[1], 16);
		break;
	case OP_CENTRAL_IDENT:
		s->key.ediv = (uint16_t)(pdu[1] | (pdu[2] << 8));
		memcpy(s->key.rand, &pdu[3], 8);
		break;
	default:
		// The pad always uses its public address, so its identity key
		// has no use here.
		break;
	}
	s->want &= (uint8_t)~bit;
	if (!s->want)
		sendOurKeys(s);
}

void xboxSmpRx(xbox_smp_t *s, const uint8_t *pdu, uint16_t len)
{
	// Fixed PDU lengths by opcode, 0 = not one we handle.
	static const uint8_t LEN[] = { 0, 7, 7, 17, 17, 2, 17, 11, 17, 8, 17 };
	uint8_t op;

	if (len == 0 || s->state == XBS_IDLE || s->state == XBS_DONE ||
	    s->state == XBS_FAILED)
		return;
	op = pdu[0];
	// The pad asking for security is what we are doing already.
	if (op == OP_SECURITY_REQ)
		return;
	if (op >= sizeof LEN || LEN[op] == 0) {
		fail(s, 0x07 /* command not supported */, true);
		return;
	}
	if (len != LEN[op]) {
		fail(s, XBS_ERR_INVALID, true);
		return;
	}
	if (op == OP_FAILED) {
		fail(s, pdu[1] ? pdu[1] : XBS_ERR_UNSPECIFIED, false);
		return;
	}
	if (s->state == XBS_WAIT_RSP && op == OP_PAIRING_RSP) {
		onPairingRsp(s, pdu);
	} else if (s->state == XBS_WAIT_CONFIRM && op == OP_CONFIRM) {
		memcpy(s->sconfirm, &pdu[1], 16);
		queue(s, OP_RANDOM, s->mrand, 16);
		s->state = XBS_WAIT_RANDOM;
	} else if (s->state == XBS_WAIT_RANDOM && op == OP_RANDOM) {
		onRandom(s, &pdu[1]);
	} else if (s->state == XBS_WAIT_KEYS && op >= OP_ENC_INFO) {
		onKey(s, pdu);
	} else {
		fail(s, XBS_ERR_UNSPECIFIED, true);
	}
}

void xboxSmpEncrypted(xbox_smp_t *s)
{
	if (s->state == XBS_WAIT_ENC)
		s->state = XBS_WAIT_KEYS;
}

bool xboxSmpPop(xbox_smp_t *s, xbox_smp_pdu_t *out)
{
	if (s->qh == s->qt)
		return false;
	*out = s->q[s->qh % Q_DEPTH];
	s->qh++;
	return true;
}
