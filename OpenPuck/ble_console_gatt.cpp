// ble_console_gatt.cpp -- the BLE config console's ATT/GATT server (see
// ble_console_gatt.h). Pure protocol over the libjoycon2 Link Layer API, so the
// host tests can drive it through the loopback central.
#include "ble_console_gatt.h"
#include <string.h>

enum {
	H_GAP_SVC = 1,
	H_NAME_DECL,
	H_NAME_VAL,
	H_APPR_DECL,
	H_APPR_VAL,
	H_GATT_SVC,
	H_CON_SVC,
	H_TX_DECL,
	H_TX_VAL,
	H_TX_CCCD,
	H_RX_DECL,
	H_RX_VAL,
	H_LAST = H_RX_VAL,
};

#define UUID_PRIMARY 0x2800u
#define UUID_CHAR 0x2803u
#define UUID_CCCD 0x2902u
#define UUID_GAP 0x1800u
#define UUID_GATT 0x1801u
#define UUID_NAME 0x2A00u
#define UUID_APPEARANCE 0x2A01u

#define ATT_ERR_INVALID_HANDLE 0x01u
#define ATT_ERR_READ_NOT_PERM 0x02u
#define ATT_ERR_WRITE_NOT_PERM 0x03u
#define ATT_ERR_INVALID_PDU 0x04u
#define ATT_ERR_NOT_SUPPORTED 0x06u
#define ATT_ERR_INVALID_OFFSET 0x07u
#define ATT_ERR_NOT_FOUND 0x0Au
#define ATT_ERR_BAD_GROUP_TYPE 0x10u

// b6f4000N-9c8e-4f2a-a1d3-0b7e5c9a2f10, little-endian; [12] carries N.
#define CON_UUID(n)                                       \
	{ 0x10, 0x2F, 0x9A, 0x5C, 0x7E, 0x0B, 0xD3, 0xA1, \
	  0x2A, 0x4F, 0x8E, 0x9C, (n),	0x00, 0xF4, 0xB6 }
const uint8_t BLE_GATT_SVC_UUID[16] = CON_UUID(0x01);
static const uint8_t UUID_CON_TX[16] = CON_UUID(0x02);
static const uint8_t UUID_CON_RX[16] = CON_UUID(0x03);

// LL features honestly on offer: Data Length Extension, 2M PHY, Channel
// Selection #2. No encryption bit -- there is no pairing to back it.
static const uint8_t CON_LL_FEATURES[8] = { 0x20, 0x41, 0, 0, 0, 0, 0, 0 };

static uint8_t s_side;
static char s_name[20];
static uint8_t s_nameLen;
static void (*s_sink)(const uint8_t *data, uint16_t len);

// Written by the ATT server (bottom-half IRQ), read from loop().
static volatile uint16_t s_mtu = 23;
static volatile bool s_notify;

static inline void put16(uint8_t *p, uint16_t v)
{
	p[0] = (uint8_t)v;
	p[1] = (uint8_t)(v >> 8);
}

static inline uint16_t get16(const uint8_t *p)
{
	return (uint16_t)(p[0] | (p[1] << 8));
}

// ---- GATT database -------------------------------------------------------

static uint8_t attTypeOf(uint16_t h, uint8_t out[16])
{
	uint16_t t;

	switch (h) {
	case H_GAP_SVC:
	case H_GATT_SVC:
	case H_CON_SVC:
		t = UUID_PRIMARY;
		break;
	case H_NAME_DECL:
	case H_APPR_DECL:
	case H_TX_DECL:
	case H_RX_DECL:
		t = UUID_CHAR;
		break;
	case H_NAME_VAL:
		t = UUID_NAME;
		break;
	case H_APPR_VAL:
		t = UUID_APPEARANCE;
		break;
	case H_TX_CCCD:
		t = UUID_CCCD;
		break;
	case H_TX_VAL:
		memcpy(out, UUID_CON_TX, 16);
		return 16;
	case H_RX_VAL:
		memcpy(out, UUID_CON_RX, 16);
		return 16;
	default:
		return 0;
	}
	put16(out, t);
	return 2;
}

static uint8_t charDecl(uint8_t *out, uint8_t props, uint16_t valHandle)
{
	uint8_t n;

	out[0] = props;
	put16(&out[1], valHandle);
	n = attTypeOf(valHandle, &out[3]);
	return (uint8_t)(3 + n);
}

// Attribute value, or -1 when the attribute is not readable.
static int attValueOf(uint16_t h, uint8_t out[24])
{
	switch (h) {
	case H_GAP_SVC:
		put16(out, UUID_GAP);
		return 2;
	case H_GATT_SVC:
		put16(out, UUID_GATT);
		return 2;
	case H_CON_SVC:
		memcpy(out, BLE_GATT_SVC_UUID, 16);
		return 16;
	case H_NAME_DECL:
		return charDecl(out, 0x02, H_NAME_VAL);
	case H_APPR_DECL:
		return charDecl(out, 0x02, H_APPR_VAL);
	case H_TX_DECL:
		return charDecl(out, 0x10, H_TX_VAL);
	case H_RX_DECL:
		return charDecl(out, 0x0C, H_RX_VAL);
	case H_NAME_VAL:
		memcpy(out, s_name, s_nameLen);
		return s_nameLen;
	case H_APPR_VAL:
		put16(out, 0);
		return 2;
	case H_TX_CCCD:
		put16(out, s_notify ? 1 : 0);
		return 2;
	default:
		return -1;
	}
}

static uint16_t groupEnd(uint16_t h)
{
	if (h == H_GAP_SVC)
		return H_APPR_VAL;
	if (h == H_GATT_SVC)
		return H_GATT_SVC;
	return H_LAST;
}

// Largest ATT PDU that goes out in ONE LL PDU. The Link Layer never fragments
// on TX, so until the central has agreed to longer packets this stays at the
// 27-octet default whatever ATT MTU was negotiated.
uint16_t bleGattAttMax()
{
	uint16_t dle = jc2_ll_get_diag(s_side)->dle_tx_octets;
	uint16_t cap = (dle >= 27u) ? (uint16_t)(dle - 4u) : 23u;

	if (cap > s_mtu)
		cap = s_mtu;
	return cap < 23u ? 23u : cap;
}

static void attSend(const uint8_t *pdu, uint16_t len)
{
	(void)jc2_ll_send_l2cap(s_side, 0x0004u, pdu, len);
}

static void attError(uint8_t op, uint16_t handle, uint8_t code)
{
	uint8_t e[5] = { 0x01, op, (uint8_t)handle, (uint8_t)(handle >> 8),
			 code };

	attSend(e, sizeof e);
}

static void attFindInfo(const uint8_t *d, uint16_t len, uint16_t cap)
{
	uint8_t rsp[BLE_GATT_MTU];
	uint16_t n = 2;
	uint8_t fmtLen = 0;

	if (len < 5) {
		attError(d[0], 0, ATT_ERR_INVALID_PDU);
		return;
	}
	uint16_t start = get16(&d[1]), end = get16(&d[3]);
	if (start == 0 || start > end) {
		attError(d[0], start, ATT_ERR_INVALID_HANDLE);
		return;
	}
	for (uint16_t h = start; h <= end && h <= H_LAST; h++) {
		uint8_t uuid[16];
		uint8_t ul = attTypeOf(h, uuid);

		if (fmtLen == 0)
			fmtLen = ul;
		if (ul != fmtLen || n + 2u + ul > cap)
			break;
		put16(&rsp[n], h);
		memcpy(&rsp[n + 2], uuid, ul);
		n = (uint16_t)(n + 2u + ul);
	}
	if (n == 2) {
		attError(d[0], start, ATT_ERR_NOT_FOUND);
		return;
	}
	rsp[0] = 0x05;
	rsp[1] = (fmtLen == 2) ? 0x01 : 0x02;
	attSend(rsp, n);
}

static void attFindByType(const uint8_t *d, uint16_t len, uint16_t cap)
{
	uint8_t rsp[BLE_GATT_MTU];
	uint16_t n = 1;

	if (len < 7) {
		attError(d[0], 0, ATT_ERR_INVALID_PDU);
		return;
	}
	uint16_t start = get16(&d[1]), end = get16(&d[3]);
	uint16_t vlen = (uint16_t)(len - 7u);
	if (start == 0 || start > end) {
		attError(d[0], start, ATT_ERR_INVALID_HANDLE);
		return;
	}
	if (get16(&d[5]) == UUID_PRIMARY) {
		for (uint16_t h = start; h <= end && h <= H_LAST; h++) {
			uint8_t type[16], val[24];

			if (attTypeOf(h, type) != 2 ||
			    get16(type) != UUID_PRIMARY)
				continue;
			int vl = attValueOf(h, val);
			if (vl != (int)vlen || memcmp(val, &d[7], vlen))
				continue;
			if (n + 4u > cap)
				break;
			put16(&rsp[n], h);
			put16(&rsp[n + 2], groupEnd(h));
			n = (uint16_t)(n + 4u);
		}
	}
	if (n == 1) {
		attError(d[0], start, ATT_ERR_NOT_FOUND);
		return;
	}
	rsp[0] = 0x07;
	attSend(rsp, n);
}

// Read By Type (grouped = false) and Read By Group Type (grouped = true)
// differ only in the per-entry end handle.
static void attReadByType(const uint8_t *d, uint16_t len, uint16_t cap,
			  bool grouped)
{
	uint8_t rsp[BLE_GATT_MTU];
	uint16_t n = 2;
	uint8_t each = 0;
	const uint8_t hdr = grouped ? 4 : 2;

	if (len != 7 && len != 21) {
		attError(d[0], 0, ATT_ERR_INVALID_PDU);
		return;
	}
	uint16_t start = get16(&d[1]), end = get16(&d[3]);
	uint8_t wantLen = (uint8_t)(len - 5u);
	if (start == 0 || start > end) {
		attError(d[0], start, ATT_ERR_INVALID_HANDLE);
		return;
	}
	if (grouped && (wantLen != 2 || get16(&d[5]) != UUID_PRIMARY)) {
		attError(d[0], start, ATT_ERR_BAD_GROUP_TYPE);
		return;
	}
	for (uint16_t h = start; h <= end && h <= H_LAST; h++) {
		uint8_t type[16], val[24];

		if (attTypeOf(h, type) != wantLen ||
		    memcmp(type, &d[5], wantLen))
			continue;
		int vl = attValueOf(h, val);
		if (vl < 0) {
			if (n == 2) {
				attError(d[0], h, ATT_ERR_READ_NOT_PERM);
				return;
			}
			break;
		}
		if (each == 0)
			each = (uint8_t)(hdr + vl);
		if (hdr + vl != each || n + each > cap)
			break;
		put16(&rsp[n], h);
		if (grouped)
			put16(&rsp[n + 2], groupEnd(h));
		memcpy(&rsp[n + hdr], val, (size_t)vl);
		n = (uint16_t)(n + each);
	}
	if (n == 2) {
		attError(d[0], start, ATT_ERR_NOT_FOUND);
		return;
	}
	rsp[0] = grouped ? 0x11 : 0x09;
	rsp[1] = each;
	attSend(rsp, n);
}

static void attRead(const uint8_t *d, uint16_t len, uint16_t cap, bool blob)
{
	uint8_t rsp[1 + 24], val[24];

	if (len < (blob ? 5u : 3u)) {
		attError(d[0], 0, ATT_ERR_INVALID_PDU);
		return;
	}
	uint16_t h = get16(&d[1]);
	uint16_t off = blob ? get16(&d[3]) : 0;
	if (h == 0 || h > H_LAST) {
		attError(d[0], h, ATT_ERR_INVALID_HANDLE);
		return;
	}
	int vl = attValueOf(h, val);
	if (vl < 0) {
		attError(d[0], h, ATT_ERR_READ_NOT_PERM);
		return;
	}
	if (off > (uint16_t)vl) {
		attError(d[0], h, ATT_ERR_INVALID_OFFSET);
		return;
	}
	uint16_t n = (uint16_t)(vl - off);
	if (n > cap - 1u)
		n = (uint16_t)(cap - 1u);
	rsp[0] = blob ? 0x0D : 0x0B;
	memcpy(&rsp[1], &val[off], n);
	attSend(rsp, (uint16_t)(1u + n));
}

static void attWrite(const uint8_t *d, uint16_t len)
{
	const bool req = (d[0] == 0x12);
	uint8_t err = 0;

	if (len < 3) {
		if (req)
			attError(d[0], 0, ATT_ERR_INVALID_PDU);
		return;
	}
	uint16_t h = get16(&d[1]);
	if (h == H_RX_VAL)
		s_sink(&d[3], (uint16_t)(len - 3u));
	else if (h == H_TX_CCCD && len >= 5)
		s_notify = (d[3] & 1u) != 0;
	else
		err = (h == 0 || h > H_LAST) ? ATT_ERR_INVALID_HANDLE :
					       ATT_ERR_WRITE_NOT_PERM;
	if (!req)
		return;
	if (err) {
		attError(d[0], h, err);
	} else {
		uint8_t ok = 0x13;

		attSend(&ok, 1);
	}
}

static void attRx(const uint8_t *d, uint16_t len)
{
	uint16_t cap = bleGattAttMax();

	switch (d[0]) {
	case 0x02: {
		uint8_t rsp[3] = { 0x03, (uint8_t)BLE_GATT_MTU,
				   (uint8_t)(BLE_GATT_MTU >> 8) };
		uint16_t peer = (len >= 3) ? get16(&d[1]) : 23u;

		if (peer < 23u)
			peer = 23u;
		attSend(rsp, sizeof rsp);
		s_mtu = (peer < BLE_GATT_MTU) ? peer : BLE_GATT_MTU;
		return;
	}
	case 0x04:
		attFindInfo(d, len, cap);
		return;
	case 0x06:
		attFindByType(d, len, cap);
		return;
	case 0x08:
		attReadByType(d, len, cap, false);
		return;
	case 0x10:
		attReadByType(d, len, cap, true);
		return;
	case 0x0A:
		attRead(d, len, cap, false);
		return;
	case 0x0C:
		attRead(d, len, cap, true);
		return;
	case 0x12:
	case 0x52:
		attWrite(d, len);
		return;
	default:
		break;
	}
	// Anything else that expects an answer must get one, or the central's
	// ATT bearer stalls for its 30 s transaction timeout. Requests are the
	// even opcodes without the command bit; 0x1E is a confirmation.
	if (!(d[0] & 0x40u) && !(d[0] & 1u) && d[0] != 0x1E)
		attError(d[0], 0, ATT_ERR_NOT_SUPPORTED);
}

static void conL2capRx(uint8_t side, uint16_t cid, const uint8_t *d,
		       uint16_t len, void *ctx)
{
	(void)ctx;
	if (side != s_side || len == 0)
		return;
	if (cid == 0x0004u) {
		attRx(d, len);
	} else if (cid == 0x0006u && d[0] == 0x01) {
		// SMP Pairing Request -> Pairing Failed / Pairing Not Supported.
		// Unanswered, an OS-initiated pairing hangs for 30 s first.
		static const uint8_t fail[2] = { 0x05, 0x05 };

		(void)jc2_ll_send_l2cap(s_side, 0x0006u, fail, sizeof fail);
	} else if (cid == 0x0005u && len >= 4 && d[0] != 0x01 && d[0] != 0x13) {
		// LE signalling: reject any request (0x01 / 0x13 are replies to
		// ours).
		uint8_t rej[6] = { 0x01, d[1], 0x02, 0x00, 0x00, 0x00 };

		(void)jc2_ll_send_l2cap(s_side, 0x0005u, rej, sizeof rej);
	}
}

static const jc2_ll_profile_t CON_PROFILE = { conL2capRx, CON_LL_FEATURES,
					      NULL };

void bleGattInit(uint8_t side, const char *name,
		 void (*sink)(const uint8_t *data, uint16_t len))
{
	s_side = side & 1u;
	s_sink = sink;
	strncpy(s_name, name, sizeof s_name - 1u);
	s_name[sizeof s_name - 1u] = 0;
	s_nameLen = (uint8_t)strlen(s_name);
	bleGattLinkReset();
}

void bleGattLinkReset()
{
	s_notify = false;
	s_mtu = 23;
}

const jc2_ll_profile_t *bleGattProfile()
{
	return &CON_PROFILE;
}

bool bleGattSubscribed()
{
	return s_notify;
}

uint16_t bleGattMtu()
{
	return s_mtu;
}

bool bleGattNotify(const uint8_t *data, uint16_t len)
{
	return s_notify && jc2_ll_notify(s_side, H_TX_VAL, data, len, false);
}
