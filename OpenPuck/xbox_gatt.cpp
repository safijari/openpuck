// xbox_gatt.cpp -- see xbox_gatt.h.
#include "xbox_gatt.h"

#include <string.h>

enum {
	ATT_ERROR = 0x01,
	ATT_MTU_REQ = 0x02,
	ATT_MTU_RSP = 0x03,
	ATT_FIND_INFO_REQ = 0x04,
	ATT_FIND_INFO_RSP = 0x05,
	ATT_READ_TYPE_REQ = 0x08,
	ATT_READ_TYPE_RSP = 0x09,
	ATT_READ_REQ = 0x0A,
	ATT_READ_RSP = 0x0B,
	ATT_READ_GROUP_REQ = 0x10,
	ATT_READ_GROUP_RSP = 0x11,
	ATT_WRITE_REQ = 0x12,
	ATT_WRITE_RSP = 0x13,
	ATT_NOTIFY = 0x1B,
	ATT_INDICATE = 0x1D,
	ATT_CONFIRM = 0x1E,
	ATT_WRITE_CMD = 0x52,
};

#define ERR_INSUFF_AUTHENTICATION 0x05u
#define ERR_NOT_FOUND 0x0Au
#define ERR_INSUFF_ENCRYPTION 0x0Fu

#define PROP_NOTIFY 0x10u

enum { SVC_HID, SVC_BATT, SVC_DIS, SVC_COUNT };
static const uint16_t SVC_UUID[SVC_COUNT] = { 0x1812, 0x180F, 0x180A };

#define Q_DEPTH (sizeof(((xbox_gatt_t *)0)->q) / sizeof(xbox_gatt_pdu_t))

static uint16_t rd16(const uint8_t *p)
{
	return (uint16_t)(p[0] | (p[1] << 8));
}

static void wr16(uint8_t *p, uint16_t v)
{
	p[0] = (uint8_t)v;
	p[1] = (uint8_t)(v >> 8);
}

static bool queue(xbox_gatt_t *g, const uint8_t *data, uint8_t len)
{
	xbox_gatt_pdu_t *q = &g->q[g->qt % Q_DEPTH];

	if ((uint8_t)(g->qt - g->qh) >= Q_DEPTH || len > XBG_PDU_MAX)
		return false;
	q->len = len;
	memcpy(q->data, data, len);
	g->qt++;
	return true;
}

static void request(xbox_gatt_t *g, const uint8_t *data, uint8_t len)
{
	g->req_op = data[0];
	(void)queue(g, data, len);
}

// Read By Group Type / Read By Type / Find Information over a handle range.
static void search(xbox_gatt_t *g, uint8_t op, uint16_t from, uint16_t to,
		   uint16_t uuid)
{
	uint8_t p[7] = { op };

	wr16(&p[1], from);
	wr16(&p[3], to);
	wr16(&p[5], uuid);
	request(g, p, op == ATT_FIND_INFO_REQ ? 5 : 7);
}

static void readHandle(xbox_gatt_t *g, uint16_t handle)
{
	uint8_t p[3] = { ATT_READ_REQ };

	wr16(&p[1], handle);
	request(g, p, 3);
}

static void subscribe(xbox_gatt_t *g, uint16_t cccd)
{
	uint8_t p[5] = { ATT_WRITE_REQ };

	wr16(&p[1], cccd);
	wr16(&p[3], 0x0001);
	request(g, p, 5);
}

static void fail(xbox_gatt_t *g, uint8_t err)
{
	g->state = XBG_FAILED;
	g->fail_err = err;
	g->req_op = 0;
}

// Pick the input and output report out of what was discovered.
static bool resolveReports(xbox_gatt_t *g)
{
	for (uint8_t i = 0; i < g->nrep; i++) {
		const xbox_gatt_report_t *r = &g->rep[i];

		if (r->type == 1 && r->id == 1 && r->cccd) {
			g->h_input = r->val;
			g->h_input_cccd = r->cccd;
		} else if (r->type == 2 && r->id == 3) {
			g->h_output = r->val;
		}
	}
	return g->h_input != 0;
}

// Issue the request for the current state, moving on to later states while the
// current one has nothing left to ask.
static void advance(xbox_gatt_t *g)
{
	for (;;) {
		switch (g->state) {
		case XBG_SERVICES:
			if (g->cursor) {
				search(g, ATT_READ_GROUP_REQ, g->cursor, 0xFFFF,
				       0x2800);
				return;
			}
			if (!g->svc[SVC_HID][0]) {
				fail(g, 0);
				return;
			}
			g->state = XBG_CHARS;
			g->idx = 0;
			g->cursor = g->svc[0][0];
			break;

		case XBG_CHARS:
			if (g->idx < SVC_COUNT && g->cursor &&
			    g->cursor <= g->svc[g->idx][1]) {
				search(g, ATT_READ_TYPE_REQ, g->cursor,
				       g->svc[g->idx][1], 0x2803);
				return;
			}
			if (++g->idx < SVC_COUNT) {
				g->cursor = g->svc[g->idx][0];
				break;
			}
			g->state = XBG_DESCS;
			g->idx = 0;
			g->cursor = g->nrep ? g->rep[0].val + 1u : 0;
			break;

		case XBG_DESCS: {
			// The battery level rides along as the last entry: its
			// CCCD is found the same way.
			bool batt = g->idx == g->nrep && g->h_batt;
			uint16_t end = batt		? g->h_batt_end :
				       g->idx < g->nrep ? g->rep[g->idx].end :
							  0;

			if (g->cursor && g->cursor <= end) {
				search(g, ATT_FIND_INFO_REQ, g->cursor, end, 0);
				return;
			}
			if (g->idx++ < g->nrep) {
				g->cursor = g->idx < g->nrep ?
						    g->rep[g->idx].val + 1u :
						    g->h_batt + 1u;
				break;
			}
			g->state = XBG_REFS;
			g->idx = 0;
			break;
		}

		case XBG_REFS:
			while (g->idx < g->nrep && !g->rep[g->idx].ref)
				g->idx++;
			if (g->idx < g->nrep) {
				readHandle(g, g->rep[g->idx].ref);
				return;
			}
			if (!resolveReports(g)) {
				fail(g, 0);
				return;
			}
			g->state = XBG_PNP;
			if (g->h_pnp) {
				readHandle(g, g->h_pnp);
				return;
			}
			// fallthrough
		case XBG_PNP:
			g->state = XBG_BATTERY;
			if (g->h_batt) {
				readHandle(g, g->h_batt);
				return;
			}
			// fallthrough
		case XBG_BATTERY:
			g->state = XBG_SUB_BATTERY;
			if (g->h_batt_cccd) {
				subscribe(g, g->h_batt_cccd);
				return;
			}
			// fallthrough
		case XBG_SUB_BATTERY:
			g->state = XBG_SUB_INPUT;
			subscribe(g, g->h_input_cccd);
			return;

		case XBG_SUB_INPUT:
			g->state = XBG_READY;
			return;

		default:
			return;
		}
	}
}

void xboxGattStart(xbox_gatt_t *g)
{
	uint8_t p[3] = { ATT_MTU_REQ };

	memset(g, 0, sizeof *g);
	wr16(&p[1], XBG_MTU);
	request(g, p, 3);
	g->state = XBG_MTU_REQ;
}

// A list response must move the search forward, or a broken peer would keep it
// going forever. 0 = searched to the end.
static uint16_t nextFrom(uint16_t cursor, uint16_t last)
{
	return last < cursor || last == 0xFFFF ? 0 : (uint16_t)(last + 1u);
}

static void onServices(xbox_gatt_t *g, const uint8_t *p, uint16_t len)
{
	uint8_t sz = p[1];
	uint16_t last = 0;

	if (sz != 6 && sz != 20) {
		fail(g, 0);
		return;
	}
	for (uint16_t o = 2; o + sz <= len; o += sz) {
		last = rd16(&p[o + 2]);
		if (sz != 6)
			continue;
		for (int i = 0; i < SVC_COUNT; i++) {
			if (rd16(&p[o + 4]) == SVC_UUID[i] && !g->svc[i][0]) {
				g->svc[i][0] = rd16(&p[o]);
				g->svc[i][1] = last;
			}
		}
	}
	g->cursor = nextFrom(g->cursor, last);
}

static void onChars(xbox_gatt_t *g, const uint8_t *p, uint16_t len)
{
	uint8_t sz = p[1];
	uint16_t last = 0;
	uint16_t svcEnd = g->svc[g->idx][1];

	if (sz != 7 && sz != 21) {
		fail(g, 0);
		return;
	}
	for (uint16_t o = 2; o + sz <= len; o += sz) {
		uint16_t val = rd16(&p[o + 3]);
		uint16_t uuid = sz == 7 ? rd16(&p[o + 5]) : 0;

		last = rd16(&p[o]);
		// A characteristic extends to the next declaration.
		if (g->idx == SVC_HID && g->nrep &&
		    g->rep[g->nrep - 1].end == svcEnd)
			g->rep[g->nrep - 1].end = (uint16_t)(last - 1u);
		if (g->idx == SVC_BATT && g->h_batt && g->h_batt_end == svcEnd)
			g->h_batt_end = (uint16_t)(last - 1u);

		if (g->idx == SVC_HID && uuid == 0x2A4D &&
		    g->nrep < XBG_REPORTS) {
			xbox_gatt_report_t *r = &g->rep[g->nrep++];

			r->val = val;
			r->end = svcEnd;
			r->props = p[o + 2];
		} else if (g->idx == SVC_BATT && uuid == 0x2A19) {
			g->h_batt = val;
			g->h_batt_end = svcEnd;
		} else if (g->idx == SVC_DIS && uuid == 0x2A50) {
			g->h_pnp = val;
		}
	}
	g->cursor = nextFrom(g->cursor, last);
}

static void onDescs(xbox_gatt_t *g, const uint8_t *p, uint16_t len)
{
	uint8_t sz = p[1] == 1 ? 4 : 18;
	uint16_t last = 0;

	for (uint16_t o = 2; o + sz <= len; o += sz) {
		uint16_t uuid = sz == 4 ? rd16(&p[o + 2]) : 0;

		last = rd16(&p[o]);
		if (g->idx == g->nrep) {
			if (uuid == 0x2902)
				g->h_batt_cccd = last;
		} else if (uuid == 0x2902) {
			g->rep[g->idx].cccd = last;
		} else if (uuid == 0x2908) {
			g->rep[g->idx].ref = last;
		}
	}
	g->cursor = nextFrom(g->cursor, last);
}

static void onRead(xbox_gatt_t *g, const uint8_t *v, uint16_t len)
{
	switch (g->state) {
	case XBG_REFS:
		if (len >= 2) {
			g->rep[g->idx].id = v[0];
			g->rep[g->idx].type = v[1];
		}
		g->idx++;
		break;
	case XBG_PNP:
		if (len >= 7) {
			g->vid = rd16(&v[1]);
			g->pid = rd16(&v[3]);
			g->version = rd16(&v[5]);
		}
		break;
	default:
		if (len >= 1) {
			g->battery = v[0] > 100 ? 100 : v[0];
			g->battery_new = true;
		}
		break;
	}
}

static void onError(xbox_gatt_t *g, uint8_t err)
{
	switch (g->state) {
	case XBG_MTU_REQ:
		g->state = XBG_SERVICES;
		g->cursor = 1;
		break;
	case XBG_SERVICES:
	case XBG_CHARS:
	case XBG_DESCS:
		if (err != ERR_NOT_FOUND) {
			fail(g, err);
			return;
		}
		g->cursor = 0;
		break;
	case XBG_REFS:
		g->idx++;
		break;
	case XBG_SUB_INPUT:
		fail(g, err);
		return;
	default:
		break;
	}
	advance(g);
}

// The pad may act as a client too. An unanswered request would stall its side
// for 30 s and then cost us the link.
static void answerPeerRequest(xbox_gatt_t *g, const uint8_t *pdu, uint16_t len)
{
	uint8_t p[5];

	if (pdu[0] == ATT_MTU_REQ) {
		p[0] = ATT_MTU_RSP;
		wr16(&p[1], XBG_MTU);
		(void)queue(g, p, 3);
		return;
	}
	p[0] = ATT_ERROR;
	p[1] = pdu[0];
	wr16(&p[2], len >= 3 ? rd16(&pdu[1]) : 0);
	p[4] = ERR_NOT_FOUND;
	(void)queue(g, p, 5);
}

static void onValue(xbox_gatt_t *g, uint16_t handle, const uint8_t *v,
		    uint16_t len)
{
	if (handle == g->h_input && handle) {
		g->input_len =
			(uint8_t)(len > XBG_INPUT_MAX ? XBG_INPUT_MAX : len);
		memcpy(g->input, v, g->input_len);
		g->input_new = true;
	} else if (handle == g->h_batt && handle && len) {
		g->battery = v[0] > 100 ? 100 : v[0];
		g->battery_new = true;
	}
}

void xboxGattRx(xbox_gatt_t *g, const uint8_t *pdu, uint16_t len)
{
	uint8_t op;

	if (len == 0 || g->state == XBG_IDLE || g->state == XBG_FAILED)
		return;
	op = pdu[0];
	if (op == ATT_NOTIFY || op == ATT_INDICATE) {
		if (len >= 3)
			onValue(g, rd16(&pdu[1]), &pdu[3],
				(uint16_t)(len - 3u));
		if (op == ATT_INDICATE) {
			uint8_t c = ATT_CONFIRM;

			(void)queue(g, &c, 1);
		}
		return;
	}
	if (!(op & 1u)) {
		// Even opcodes are requests, except commands (bit 6).
		if (!(op & 0x40u))
			answerPeerRequest(g, pdu, len);
		return;
	}
	if (!g->req_op)
		return;
	if (op == ATT_ERROR) {
		if (len < 5 || pdu[1] != g->req_op)
			return;
		g->req_op = 0;
		if (g->state == XBG_READY)
			return;
		if (pdu[4] == ERR_INSUFF_AUTHENTICATION ||
		    pdu[4] == ERR_INSUFF_ENCRYPTION)
			fail(g, pdu[4]);
		else
			onError(g, pdu[4]);
		return;
	}
	// A response's opcode is its request's plus one.
	if (op != g->req_op + 1u)
		return;
	g->req_op = 0;

	switch (op) {
	case ATT_MTU_RSP:
		g->state = XBG_SERVICES;
		g->cursor = 1;
		break;
	case ATT_READ_GROUP_RSP:
	case ATT_READ_TYPE_RSP:
	case ATT_FIND_INFO_RSP:
		if (len < 2)
			fail(g, 0);
		else if (op == ATT_READ_GROUP_RSP)
			onServices(g, pdu, len);
		else if (op == ATT_READ_TYPE_RSP)
			onChars(g, pdu, len);
		else
			onDescs(g, pdu, len);
		break;
	case ATT_READ_RSP:
		onRead(g, &pdu[1], (uint16_t)(len - 1u));
		break;
	default:
		break;
	}
	if (g->state != XBG_FAILED && g->state != XBG_READY)
		advance(g);
}

bool xboxGattPop(xbox_gatt_t *g, xbox_gatt_pdu_t *out)
{
	if (g->qh == g->qt)
		return false;
	*out = g->q[g->qh % Q_DEPTH];
	g->qh++;
	return true;
}

bool xboxGattWriteOutput(xbox_gatt_t *g, const uint8_t *rep, uint8_t len)
{
	uint8_t p[XBG_PDU_MAX] = { ATT_WRITE_CMD };

	if (g->state != XBG_READY || !g->h_output || len > sizeof p - 3u)
		return false;
	wr16(&p[1], g->h_output);
	memcpy(&p[3], rep, len);
	return queue(g, p, (uint8_t)(len + 3u));
}

void xboxGattReadBattery(xbox_gatt_t *g)
{
	if (g->state == XBG_READY && g->h_batt && !g->req_op)
		readHandle(g, g->h_batt);
}
