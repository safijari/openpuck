// sim_pad.h -- a simulated Xbox controller on the far side of the loopback
// Link Layer: advertiser, peripheral Link Layer, pairing responder and GATT
// server. Written from the specification and sharing no protocol code with the
// firmware except the AES/CCM primitives and c1/s1, which test_xbox_smp and the
// Joy-Con 2 suites check against published vectors.
#pragma once
#include <stdint.h>
#include <string.h>

#include <deque>
#include <vector>

#include "check.h"
#include "src/libjoycon2/jc2_crypto.h"
#include "src/libjoycon2/jc2_ll_loopback.h"
#include "xbox_smp.h"

typedef std::vector<uint8_t> Bytes;

struct SimAttr {
	uint16_t handle, type;
	Bytes value;
	uint16_t group_end;
};

struct SimPad {
	uint8_t mac[6];
	bool on = false; // advertising when not connected
	bool pairing = false; // pairing-mode advert
	bool mouse = false; // another Swift Pair device: no output report 3
	bool send_param_req = false;
	int deaf = 0; // CONNECT_INDs still to miss

	// keys that survive a disconnect
	bool bonded = false;
	uint8_t ltk[16], rnd[8];
	uint16_t ediv = 0;

	int link = -1;
	uint16_t interval = 0;
	uint8_t init_a[6];
	bool sn, nesn;
	bool have_tx;
	bool refused; // the puck had no room for our last packet
	Bytes cur; // [hdr][plaintext...], on the air until acknowledged
	Bytes cur_air;
	std::deque<Bytes> txq; // [llid][payload]
	bool enc_rx, enc_tx;
	uint8_t sk[16], iv[8];
	uint64_t cnt_rx, cnt_tx;
	bool secured, with_stk;
	Bytes l2;
	int params_rejected = 0;

	uint8_t preq[7], pres[7], srand_[16], mconf[16], stk[16];
	bool have_stk;
	int keys_got;

	std::vector<SimAttr> db;
	uint16_t h_in = 0, h_in_cccd = 0, h_out = 0;
	bool subscribed = false;
	std::vector<Bytes> outputs;
	int requests_unencrypted = 0;

	explicit SimPad(uint8_t id)
	{
		for (int i = 0; i < 6; i++)
			mac[i] = (uint8_t)(id + i * 0x11);
	}

	static void p16(Bytes &b, uint16_t v)
	{
		b.push_back((uint8_t)v);
		b.push_back((uint8_t)(v >> 8));
	}
	static uint16_t g16(const uint8_t *p)
	{
		return (uint16_t)(p[0] | p[1] << 8);
	}

	// ---- GATT database -------------------------------------------------
	uint16_t next = 1;
	uint16_t attr(uint16_t type, Bytes v)
	{
		db.push_back({ next, type, v, 0 });
		return next++;
	}
	void service(Bytes uuid)
	{
		attr(0x2800, uuid);
	}
	void endService()
	{
		for (size_t i = db.size(); i--;)
			if (db[i].type == 0x2800) {
				db[i].group_end = (uint16_t)(next - 1);
				return;
			}
	}
	uint16_t chr(uint16_t uuid, uint8_t props, Bytes v)
	{
		Bytes d = { props };

		p16(d, (uint16_t)(next + 1));
		p16(d, uuid);
		attr(0x2803, d);
		return attr(uuid, v);
	}
	void buildDb()
	{
		db.clear();
		next = 1;
		service({ 0x00, 0x18 });
		chr(0x2A00, 0x02, { 'X', 'b', 'o', 'x' });
		endService();
		service({ 0x0A, 0x18 });
		chr(0x2A29, 0x02, { 'M', 'S' });
		chr(0x2A50, 0x02, { 2, 0x5E, 0x04, 0x13, 0x0B, 0x09, 0x05 });
		endService();
		service({ 0x0F, 0x18 });
		chr(0x2A19, 0x12, { 87 });
		attr(0x2902, { 0, 0 });
		endService();
		// a vendor service with a 128-bit UUID in between
		service(Bytes(16, 0x5F));
		endService();
		next = 0x30; // handles need not be contiguous
		service({ 0x12, 0x18 });
		chr(0x2A4A, 0x02, { 0x11, 0x01, 0, 2 });
		chr(0x2A4B, 0x02, Bytes(200, 0x05));
		// the output report first, the descriptors in unusual order
		if (!mouse) {
			h_out = chr(0x2A4D, 0x0C, Bytes(8, 0));
			attr(0x2908, { 3, 2 });
		}
		chr(0x2A4D, 0x12, Bytes(1, 0));
		attr(0x2902, { 0, 0 });
		attr(0x2908, { 4, 1 });
		h_in = chr(0x2A4D, 0x12, Bytes(16, 0));
		attr(0x2908, { 1, 1 });
		h_in_cccd = attr(0x2902, { 0, 0 });
		chr(0x2A4C, 0x04, { 0 });
		endService();
	}

	// ---- Link Layer ----------------------------------------------------
	Bytes advert()
	{
		Bytes p(mac, mac + 6);
		Bytes ad = { 2, 1, 6 };
		if (pairing)
			ad.insert(ad.end(), { 6, 0xFF, 6, 0, 3, 0, 0x80 });
		else
			ad.insert(ad.end(), { 5, 0xFF, 6, 0, 0, 0 });
		p.insert(p.end(), ad.begin(), ad.end());
		return p;
	}
	void advertise()
	{
		Bytes p = advert();
		uint8_t l, ind[36];

		if (!on || link >= 0)
			return;
		if (!jc2_lb_hear_adv(37, 0x00, p.data(), (uint8_t)p.size(), &l,
				     ind))
			return;
		if (deaf > 0) {
			deaf--;
			jc2_lb_link_loss(l, 0x3E);
			return;
		}
		CHECK_EQ(ind[0] & 0x0F, 5);
		CHECK_EQ(ind[1], 34);
		CHECK(!memcmp(&ind[8], mac, 6));
		memcpy(init_a, &ind[2], 6);
		interval = g16(&ind[24]);
		CHECK_EQ(ind[21], 2); // WinSize
		CHECK(g16(&ind[22]) <= interval); // WinOffset
		CHECK_EQ(g16(&ind[26]), 0);
		CHECK((ind[35] & 0x1F) >= 5 && (ind[35] & 0x1F) <= 16);
		link = l;
		sn = nesn = false;
		refused = have_tx = enc_rx = enc_tx = secured = with_stk = false;
		have_stk = false;
		keys_got = 0;
		cnt_rx = cnt_tx = 0;
		txq.clear();
		l2.clear();
		subscribed = false;
		buildDb();
	}
	void drop()
	{
		if (link >= 0)
			jc2_lb_link_loss((uint8_t)link, 0x08);
		link = -1;
	}
	void push(uint8_t llid, Bytes p)
	{
		p.insert(p.begin(), llid);
		txq.push_back(p);
	}
	void l2cap(uint16_t cid, const Bytes &p)
	{
		Bytes f;

		p16(f, (uint16_t)p.size());
		p16(f, cid);
		f.insert(f.end(), p.begin(), p.end());
		for (size_t o = 0; o < f.size(); o += 27)
			push(o ? 1 : 2,
			     Bytes(f.begin() + (long)o,
				   f.begin() + (long)(o + 27 < f.size() ?
							      o + 27 :
							      f.size())));
	}

	// One connection event. lost_down: the pad hears nothing; lost_up: the
	// puck does not hear the answer; full: it has no room to take it.
	void event(bool lost_down, bool lost_up, bool full)
	{
		uint8_t air[260], n;

		if (link < 0)
			return;
		if (!jc2_lb_master_tx((uint8_t)link, air, &n)) {
			link = -1;
			return;
		}
		if (lost_down) {
			jc2_lb_master_rx((uint8_t)link, nullptr, true);
			return;
		}
		CHECK_EQ(air[1] + 2, n);
		bool rsn = air[0] & 8, rnesn = air[0] & 4;
		if (refused)
			CHECK_EQ(rnesn, sn); // so it must not be acknowledged
		refused = false;
		if (rnesn != sn) {
			sn = !sn;
			have_tx = false;
		}
		bool terminated = false;
		if (rsn == nesn) {
			nesn = !nesn;
			if (air[1])
				terminated = !receive(air);
		}
		if (terminated) {
			// acknowledge the terminate, then be gone
			uint8_t e[2] = { (uint8_t)(1 | (nesn ? 4 : 0) |
						   (sn ? 8 : 0)),
					 0 };
			jc2_lb_master_rx((uint8_t)link, e, true);
			link = -1;
			return;
		}
		answer(air);
		refused = full && !lost_up && air[1];
		jc2_lb_master_rx((uint8_t)link, lost_up ? nullptr : air, !full);
		if (!jc2_ll_is_connected((uint8_t)link))
			link = -1;
	}
	void answer(uint8_t *air)
	{
		if (!have_tx) {
			Bytes p = { 1 };

			if (!txq.empty()) {
				p = txq.front();
				txq.pop_front();
			}
			uint8_t len = (uint8_t)(p.size() - 1);
			cur_air.assign(2, 0);
			cur_air[0] = p[0];
			if (len && enc_tx) {
				cur_air.resize(2u + len + 4u);
				jc2_ble_ccm_encrypt(sk, iv, cnt_tx++, false,
						    p[0], &p[1], len,
						    &cur_air[2]);
				len = (uint8_t)(len + 4);
			} else {
				cur_air.insert(cur_air.end(), p.begin() + 1,
					       p.end());
			}
			cur_air[1] = len;
			have_tx = true;
			afterTx(p);
		}
		memcpy(air, cur_air.data(), cur_air.size());
		air[0] = (uint8_t)((cur_air[0] & 3) | (nesn ? 4 : 0) |
				   (sn ? 8 : 0));
	}
	void afterTx(const Bytes &p)
	{
		// from LL_START_ENC_REQ on, we expect encrypted packets
		if (p[0] == 3 && p.size() > 1 && p[1] == 0x05) {
			enc_rx = true;
			cnt_rx = 0;
		}
	}
	bool receive(const uint8_t *air)
	{
		uint8_t pt[256];
		uint8_t n = air[1];

		if (enc_rx) {
			CHECK(n >= 5);
			bool ok = jc2_ble_ccm_decrypt(sk, iv, cnt_rx++, true,
						      air[0], &air[2], n, pt);
			CHECK(ok);
			if (!ok)
				return false;
			n = (uint8_t)(n - 4);
		} else {
			memcpy(pt, &air[2], n);
		}
		if ((air[0] & 3) == 3)
			return control(pt, n);
		if ((air[0] & 3) == 2)
			l2.clear();
		l2.insert(l2.end(), pt, pt + n);
		if (l2.size() >= 4 && l2.size() == 4u + g16(&l2[0])) {
			Bytes f(l2.begin() + 4, l2.end());
			uint16_t cid = g16(&l2[2]);

			l2.clear();
			if (cid == 4)
				att(f);
			else if (cid == 6)
				smp(f);
			else if (cid == 5 && f[0] == 0x13 && g16(&f[4]) == 1)
				params_rejected++;
		}
		return true;
	}
	bool control(const uint8_t *p, uint8_t n)
	{
		static const uint8_t zero[8] = { 0 };

		switch (p[0]) {
		case 0x02:
			return false;
		case 0x03: { // LL_ENC_REQ [rand 8][ediv 2][SKDm 8][IVm 4]
			CHECK_EQ(n, 23);
			const uint8_t *key = nullptr;
			if (have_stk && !memcmp(&p[1], zero, 8) && !g16(&p[9]))
				key = stk;
			else if (bonded && !memcmp(&p[1], rnd, 8) &&
				 g16(&p[9]) == ediv)
				key = ltk;
			if (!key) {
				push(3, { 0x0D, 0x06 });
				break;
			}
			with_stk = key == stk;
			Bytes rsp = { 0x04 };
			for (int i = 0; i < 8; i++)
				rsp.push_back((uint8_t)(0xA0 + i));
			memcpy(iv, &p[19], 4);
			for (int i = 0; i < 4; i++) {
				rsp.push_back((uint8_t)(0xB0 + i));
				iv[4 + i] = (uint8_t)(0xB0 + i);
			}
			jc2_ble_derive_sk(key, &p[11], &rsp[1], sk);
			push(3, rsp);
			push(3, { 0x05 });
			break;
		}
		case 0x06: // LL_START_ENC_RSP
			CHECK(enc_rx);
			enc_tx = true;
			cnt_tx = 0;
			push(3, { 0x06 });
			secured = true;
			if (with_stk)
				sendKeys();
			if (send_param_req)
				l2cap(5, { 0x12, 7, 8, 0, 24, 0, 40, 0, 0, 0,
					   0xC8, 0 });
			break;
		case 0x08:
			push(3, { 0x09, 1, 0, 0, 0, 0, 0, 0, 0 });
			break;
		case 0x0C:
			push(3, { 0x0C, 9, 6, 0, 0, 0 });
			break;
		default:
			break;
		}
		return true;
	}

	// ---- pairing responder ----------------------------------------------
	void smp(const Bytes &f)
	{
		static const uint8_t tk[16] = { 0 };
		uint8_t c[16];

		switch (f[0]) {
		case 1: {
			memcpy(preq, f.data(), 7);
			// supports secure connections too, as the real pad may
			Bytes r = { 2, 3, 0, 0x09, 16, (uint8_t)(f[5] & 3),
				    (uint8_t)(f[6] & 3) };
			memcpy(pres, r.data(), 7);
			l2cap(6, r);
			break;
		}
		case 3: {
			memcpy(mconf, &f[1], 16);
			for (int i = 0; i < 16; i++)
				srand_[i] = (uint8_t)(mac[0] + i * 7);
			xboxSmpC1(tk, srand_, preq, pres, 0, init_a, 0, mac, c);
			Bytes r = { 3 };
			r.insert(r.end(), c, c + 16);
			l2cap(6, r);
			break;
		}
		case 4: {
			xboxSmpC1(tk, &f[1], preq, pres, 0, init_a, 0, mac, c);
			CHECK(!memcmp(c, mconf, 16));
			xboxSmpS1(tk, srand_, &f[1], stk);
			have_stk = true;
			Bytes r = { 4 };
			r.insert(r.end(), srand_, srand_ + 16);
			l2cap(6, r);
			break;
		}
		case 6:
		case 7:
		case 8:
		case 9:
			CHECK(secured);
			if (f[0] == 9) {
				CHECK_EQ(f[1], 0);
				CHECK(!memcmp(&f[2], init_a, 6));
			}
			if (++keys_got == 4) {
				bonded = true;
				pairing = false;
			}
			break;
		default:
			CHECK(!"unexpected SMP PDU");
		}
	}
	void sendKeys()
	{
		Bytes a = { 6 }, b = { 7 }, c = { 8 }, d = { 9, 0 };

		for (int i = 0; i < 16; i++) {
			ltk[i] = (uint8_t)(mac[1] ^ (i * 13 + 1));
			a.push_back(ltk[i]);
			c.push_back((uint8_t)i);
		}
		ediv = (uint16_t)(0x1200 + mac[0]);
		p16(b, ediv);
		for (int i = 0; i < 8; i++) {
			rnd[i] = (uint8_t)(mac[2] + i);
			b.push_back(rnd[i]);
		}
		d.insert(d.end(), mac, mac + 6);
		l2cap(6, a);
		l2cap(6, b);
		l2cap(6, c);
		l2cap(6, d);
	}

	// ---- GATT server, ATT_MTU 23 ----------------------------------------
	SimAttr *find(uint16_t h)
	{
		for (auto &a : db)
			if (a.handle == h)
				return &a;
		return nullptr;
	}
	void att(const Bytes &f)
	{
		uint8_t op = f[0];
		Bytes r;

		if (!secured)
			requests_unencrypted++;
		if (op == 0x02) {
			l2cap(4, { 3, 23, 0 });
			return;
		}
		if (op == 0x52) {
			CHECK_EQ(g16(&f[1]), h_out);
			outputs.push_back(Bytes(f.begin() + 3, f.end()));
			return;
		}
		if (op == 0x0A || op == 0x12) {
			SimAttr *a = find(g16(&f[1]));

			CHECK(a);
			if (op == 0x0A) {
				r = { 0x0B };
				r.insert(r.end(), a->value.begin(),
					 a->value.end());
				if (r.size() > 23)
					r.resize(23);
			} else {
				a->value.assign(f.begin() + 3, f.end());
				if (a->handle == h_in_cccd)
					subscribed = a->value[0] & 1;
				r = { 0x13 };
			}
			l2cap(4, r);
			return;
		}
		uint16_t from = g16(&f[1]), to = g16(&f[3]);
		CHECK(from && from <= to);
		size_t rec = 0;
		r = { (uint8_t)(op + 1), 0 };
		for (auto &a : db) {
			Bytes e;

			if (a.handle < from || a.handle > to)
				continue;
			if (op == 0x04) {
				p16(e, a.handle);
				p16(e, a.type);
			} else {
				if (a.type != g16(&f[5]))
					continue;
				p16(e, a.handle);
				if (op == 0x10)
					p16(e, a.group_end);
				e.insert(e.end(), a.value.begin(),
					 a.value.end());
			}
			if (!rec)
				rec = e.size();
			if (e.size() != rec || r.size() + rec > 23)
				break;
			r.insert(r.end(), e.begin(), e.end());
		}
		if (!rec) {
			l2cap(4, { 1, op, f[1], f[2], 0x0A });
			return;
		}
		r[1] = op == 0x04 ? 1 : (uint8_t)rec;
		l2cap(4, r);
	}
	void input(uint16_t lx, uint8_t main, uint8_t center = 0)
	{
		Bytes n = { 0x1B };

		p16(n, h_in);
		p16(n, lx);
		for (int i = 0; i < 3; i++)
			p16(n, 0x8000);
		n.insert(n.end(), { 0, 0, 0, 0, 0, main, center, 0 });
		l2cap(4, n);
	}
};
