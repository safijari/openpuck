/*
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Braden Mund
 */

#include "jc2_ll_loopback.h"
#include "jc2_crypto.h"
#include "jc2_port.h"

#include <string.h>

#if defined(JC2_HOST_TEST)

static jc2_ll_callbacks_t s_lb_cbs = { 0 };
static jc2_ll_conn_t s_lb_conns[JC2_LL_LINKS];
static jc2_link_diag_t s_lb_diags[JC2_LL_LINKS];
static uint8_t s_lb_macs[JC2_LL_LINKS][6];

static bool s_lb_adv = false;
static uint8_t s_lb_adv_side = 0u;
static uint8_t s_lb_adv_data[31];
static uint8_t s_lb_adv_len = 0u;
static uint8_t s_lb_scan_rsp[31];
static uint8_t s_lb_scan_rsp_len = 0u;

static uint32_t s_lb_now_us = 1000u;
static uint32_t s_lb_gap_free_us = 0xFFFFFFFFu;
static bool s_lb_gap_held = false;
static jc2_gap_stats_t s_lb_gap_stats = { 0 };
static uint32_t s_lb_prng_state = 0xA53C9E47u;

/* OpenPuck delta (NOTICE.md item 4): central-role loopback state. */
#define LB_SCAN_RING_DEPTH 8u
typedef struct {
	bool armed;
	uint8_t addr_type;
	uint8_t addr[6];
	jc2_adv_filter_t filter;
	uint8_t pdu[JC2_CIND_LEN];
} lb_target_t;

static bool s_lb_scan = false;
static bool s_lb_scan_report = false;
static jc2_scan_rec_t s_lb_scan_ring[LB_SCAN_RING_DEPTH];
static uint8_t s_lb_scan_head = 0u;
static uint8_t s_lb_scan_tail = 0u;
static lb_target_t s_lb_targets[JC2_LL_LINKS];

/* The Joy-Con 2 callbacks never see a central-role link. */
static const jc2_ll_callbacks_t *lb_cbs(uint8_t link)
{
	static const jc2_ll_callbacks_t none;

	return link < JC2_MAX_LINKS ? &s_lb_cbs : &none;
}

uint32_t jc2_port_irq_lock(void)
{
	return 0u;
}

void jc2_port_irq_unlock(uint32_t key)
{
	(void)key;
}

uint32_t jc2_port_bh_lock(void)
{
	return 0u;
}

void jc2_port_bh_unlock(uint32_t key)
{
	(void)key;
}

void jc2_port_dmb(void)
{
}

void jc2_port_random_bytes(uint8_t *out, size_t len)
{
	size_t i;

	if (!out)
		return;
	for (i = 0u; i < len; i++) {
		s_lb_prng_state = s_lb_prng_state * 1664525u + 1013904223u;
		out[i] = (uint8_t)(s_lb_prng_state >> 24);
	}
}

bool jc2_port_aes128_ecb_be(const uint8_t key_be[16], const uint8_t pt_be[16],
			    uint8_t ct_be[16])
{
	(void)key_be;
	(void)pt_be;
	(void)ct_be;
	/* Always exercise portable software AES-128 in host tests. */
	return false;
}

void jc2_lb_reset(void)
{
	memset(&s_lb_cbs, 0, sizeof(s_lb_cbs));
	memset(s_lb_conns, 0, sizeof(s_lb_conns));
	memset(s_lb_diags, 0, sizeof(s_lb_diags));
	memset(s_lb_macs, 0, sizeof(s_lb_macs));
	s_lb_adv = false;
	s_lb_adv_side = 0u;
	s_lb_adv_len = 0u;
	s_lb_scan_rsp_len = 0u;
	s_lb_now_us = 1000u;
	s_lb_gap_free_us = 0xFFFFFFFFu;
	s_lb_gap_held = false;
	memset(&s_lb_gap_stats, 0, sizeof(s_lb_gap_stats));
	s_lb_prng_state = 0xA53C9E47u;
	s_lb_scan = false;
	s_lb_scan_report = false;
	s_lb_scan_head = 0u;
	s_lb_scan_tail = 0u;
	memset(s_lb_targets, 0, sizeof(s_lb_targets));
}

void jc2_lb_set_now_us(uint32_t now_us)
{
	s_lb_now_us = now_us;
}

void jc2_lb_advance_us(uint32_t delta_us)
{
	s_lb_now_us += delta_us;
}

void jc2_lb_set_gap_budget_us(uint32_t free_us)
{
	s_lb_gap_free_us = free_us;
}

bool jc2_lb_get_adv(uint8_t *out_side, uint8_t out_mac[6], uint8_t out_adv[31],
		    uint8_t *out_adv_len, uint8_t out_scan_rsp[31],
		    uint8_t *out_scan_rsp_len)
{
	if (!s_lb_adv)
		return false;
	if (out_side)
		*out_side = s_lb_adv_side;
	if (out_mac)
		memcpy(out_mac, s_lb_macs[s_lb_adv_side & JC2_LINK_MASK], 6);
	if (out_adv && s_lb_adv_len > 0u)
		memcpy(out_adv, s_lb_adv_data, s_lb_adv_len);
	if (out_adv_len)
		*out_adv_len = s_lb_adv_len;
	if (out_scan_rsp && s_lb_scan_rsp_len > 0u)
		memcpy(out_scan_rsp, s_lb_scan_rsp, s_lb_scan_rsp_len);
	if (out_scan_rsp_len)
		*out_scan_rsp_len = s_lb_scan_rsp_len;
	return true;
}

bool jc2_lb_connect(jc2_lb_central_t *cent, uint8_t side, uint8_t pdu_hdr,
		    const uint8_t pay34[34])
{
	jc2_ll_conn_t *c;

	side &= JC2_LINK_MASK;
	c = &s_lb_conns[side];
	if (!cent || !pay34 || c->active)
		return false;
	if (!jc2_ll_accept_connect_ind(c, side, pdu_hdr, pay34, s_lb_now_us,
				       &s_lb_diags[side]))
		return false;

	memset(cent, 0, sizeof(*cent));
	cent->side = side;
	s_lb_adv = false;
	if (s_lb_cbs.on_connected)
		s_lb_cbs.on_connected(side, c->peer_addr, c->peer_addr_type,
				      s_lb_cbs.user_ctx);
	return true;
}

bool jc2_lb_exchange(jc2_lb_central_t *cent, uint8_t rx_llid,
		     const uint8_t *rx_plain, uint8_t rx_plain_len,
		     uint8_t *out_tx_llid, uint8_t *out_tx_plain,
		     uint8_t *out_tx_plain_len, uint8_t *out_tx_raw_hdr)
{
	jc2_ll_conn_t *c;
	uint8_t rx_hdr;
	uint8_t rx_air[255];
	uint8_t rx_air_len;
	bool was_enc_rx;
	bool is_new = false;
	bool term_acked = false;
	const uint8_t *tx_ptr;
	uint8_t tx_hdr;
	uint8_t tx_air_len;
	uint8_t tx_sn;

	if (!cent)
		return false;
	c = &s_lb_conns[cent->side & JC2_LINK_MASK];
	if (!c->active)
		return false;

	if (!c->staged_valid)
		(void)jc2_ll_stage_next_tx(c, &s_lb_cbs);

	rx_hdr = (uint8_t)((rx_llid & 0x03u) | ((cent->nesn & 1u) << 2) |
			   ((cent->sn & 1u) << 3));
	if (cent->enc_tx && rx_plain_len > 0u) {
		if (!rx_plain || rx_plain_len > 251u)
			return false;
		jc2_ble_ccm_encrypt(cent->sk_be, cent->iv8, cent->m2s_ccm_cnt++,
				    true, rx_hdr, rx_plain, rx_plain_len,
				    rx_air);
		rx_air_len = (uint8_t)(rx_plain_len + 4u);
	} else {
		rx_air_len = rx_plain_len;
		if (rx_air_len > 0u && rx_plain)
			memcpy(rx_air, rx_plain, rx_air_len);
	}

	was_enc_rx = c->enc_rx;
	tx_ptr = jc2_ll_arq_step_rx(c, rx_hdr, rx_air, rx_air_len, &is_new,
				    &term_acked, &s_lb_diags[c->side]);
	tx_hdr = tx_ptr[0];
	tx_air_len = tx_ptr[1];
	tx_sn = (uint8_t)((tx_hdr >> 3) & 1u);

	if (is_new)
		cent->sn ^= 1u;
	if (tx_sn == cent->nesn)
		cent->nesn ^= 1u;

	if (out_tx_raw_hdr)
		*out_tx_raw_hdr = tx_hdr;
	if (out_tx_llid)
		*out_tx_llid = (uint8_t)(tx_hdr & 0x03u);

	if (cent->enc_rx && tx_air_len > 0u) {
		uint8_t dec[251];

		if (!jc2_ble_ccm_decrypt(cent->sk_be, cent->iv8,
					 cent->s2m_ccm_cnt++, false, tx_hdr,
					 &tx_ptr[2], tx_air_len, dec))
			return false;
		if (out_tx_plain)
			memcpy(out_tx_plain, dec, (size_t)(tx_air_len - 4u));
		if (out_tx_plain_len)
			*out_tx_plain_len = (uint8_t)(tx_air_len - 4u);
	} else {
		if (out_tx_plain && tx_air_len > 0u)
			memcpy(out_tx_plain, &tx_ptr[2], tx_air_len);
		if (out_tx_plain_len)
			*out_tx_plain_len = tx_air_len;
	}

	if (term_acked && s_lb_cbs.on_disconnected)
		s_lb_cbs.on_disconnected(c->side, c->terminate_reason,
					 s_lb_cbs.user_ctx);

	if (c->active && is_new && rx_air_len > 0u) {
		if (was_enc_rx) {
			uint8_t pt[251];

			if (!jc2_ble_ccm_decrypt(c->sk_be, c->iv,
						 c->rx_ccm_cnt++, true, rx_hdr,
						 rx_air, rx_air_len, pt)) {
				c->active = false;
				s_lb_diags[c->side].disc_cnt++;
				s_lb_diags[c->side].last_disc_reason = 0x3Du;
				jc2_ll_log_evt(JC2_EVT_DISCONNECTED, c->side,
					       0x3Du);
				if (s_lb_cbs.on_disconnected)
					s_lb_cbs.on_disconnected(
						c->side, 0x3Du,
						s_lb_cbs.user_ctx);
				return true;
			}
			jc2_ll_process_rx_pdu(c, rx_hdr, pt,
					      (uint8_t)(rx_air_len - 4u),
					      &s_lb_diags[c->side], &s_lb_cbs);
		} else {
			jc2_ll_process_rx_pdu(c, rx_hdr, rx_air, rx_air_len,
					      &s_lb_diags[c->side], &s_lb_cbs);
		}
	}

	if (c->active) {
		s_lb_now_us += c->interval_us;
		c->anchor_us += c->interval_us;
		c->event_counter++;
		if (!jc2_ll_apply_pending_instants(c)) {
			s_lb_diags[c->side].disc_cnt++;
			s_lb_diags[c->side].last_disc_reason = 0x28u;
			if (s_lb_cbs.on_disconnected)
				s_lb_cbs.on_disconnected(c->side, 0x28u,
							 s_lb_cbs.user_ctx);
			return true;
		}
		jc2_ll_next_data_channel(c);
		if (!c->staged_valid)
			(void)jc2_ll_stage_next_tx(c, &s_lb_cbs);
	}
	return true;
}

jc2_ll_conn_t *jc2_lb_get_conn(uint8_t side)
{
	return &s_lb_conns[side & JC2_LINK_MASK];
}

void jc2_ll_read_device_mac(uint8_t out_mac[6])
{
	static const uint8_t host_mac[6] = {
		0x11, 0x22, 0x33, 0xEB, 0xF1, 0x48
	};

	if (out_mac)
		memcpy(out_mac, host_mac, 6);
}

void jc2_ll_init(const jc2_ll_callbacks_t *cbs)
{
	jc2_lb_reset();
	if (cbs)
		s_lb_cbs = *cbs;
}

void jc2_ll_set_mac(uint8_t side, const uint8_t mac_le[6])
{
	if (mac_le)
		memcpy(s_lb_macs[side & JC2_LINK_MASK], mac_le, 6);
}

void jc2_ll_start_adv(uint8_t side, const uint8_t *adv_data, uint8_t adv_len,
		      const uint8_t *scan_rsp, uint8_t scan_rsp_len)
{
	if (adv_len > 31u)
		adv_len = 31u;
	if (scan_rsp_len > 31u)
		scan_rsp_len = 31u;
	s_lb_adv = true;
	s_lb_adv_side = side & JC2_LINK_MASK;
	s_lb_adv_len = adv_len;
	if (adv_len > 0u && adv_data)
		memcpy(s_lb_adv_data, adv_data, adv_len);
	s_lb_scan_rsp_len = scan_rsp_len;
	if (scan_rsp_len > 0u && scan_rsp)
		memcpy(s_lb_scan_rsp, scan_rsp, scan_rsp_len);
}

void jc2_ll_stop_adv(void)
{
	s_lb_adv = false;
}

bool jc2_ll_is_advertising(void)
{
	return s_lb_adv;
}

uint8_t jc2_ll_adv_side(void)
{
	return s_lb_adv_side;
}

bool jc2_ll_is_connected(uint8_t side)
{
	return s_lb_conns[side & JC2_LINK_MASK].active;
}

bool jc2_ll_is_secured(uint8_t side)
{
	const jc2_ll_conn_t *c = &s_lb_conns[side & JC2_LINK_MASK];

	return c->active && c->secured;
}

uint16_t jc2_ll_get_cccd(uint8_t side, uint16_t cccd_handle)
{
	const jc2_ll_conn_t *c = &s_lb_conns[side & JC2_LINK_MASK];

	if (!c->active)
		return 0u;
	if (cccd_handle == JC2_HDL_INPUT05_CCCD)
		return c->cccd_000a;
	if (cccd_handle == JC2_HDL_INPUT0708_CCCD)
		return c->cccd_000e;
	if (cccd_handle == JC2_HDL_CMD_RESP_CCCD)
		return c->cccd_001a;
	if (cccd_handle == JC2_HDL_EXT_RESP_CCCD)
		return c->cccd_001e;
	if (cccd_handle == JC2_HDL_UNK22_CCCD)
		return c->cccd_0022;
	if (cccd_handle == JC2_HDL_UNK26_CCCD)
		return c->cccd_0026;
	return 0u;
}

uint16_t jc2_ll_get_mtu(uint8_t side)
{
	const jc2_ll_conn_t *c = &s_lb_conns[side & JC2_LINK_MASK];

	return c->active ? c->mtu : 0u;
}

uint8_t jc2_ll_tx_queue_depth(uint8_t side)
{
	const jc2_ll_conn_t *c = &s_lb_conns[side & JC2_LINK_MASK];

	if (!c->active)
		return 0u;
	return (uint8_t)((uint8_t)(c->tx_q_tail - c->tx_q_head) +
			 (uint8_t)(c->ll_q_tail - c->ll_q_head));
}

bool jc2_ll_notify(uint8_t side, uint16_t val_handle, const uint8_t *data,
		   uint16_t len, bool is_input_hvn)
{
	jc2_ll_conn_t *c = &s_lb_conns[side & JC2_LINK_MASK];
	bool ok;

	ok = jc2_ll_enqueue_att_ntf(c, val_handle, data, len, is_input_hvn);
	if (!ok && is_input_hvn && c->active)
		s_lb_diags[side & JC2_LINK_MASK].hvx_drop++;
	return ok;
}

void jc2_ll_disconnect(uint8_t side, uint8_t reason)
{
	jc2_ll_conn_t *c = &s_lb_conns[side & JC2_LINK_MASK];

	if (!c->active || c->terminate_pending)
		return;
	{
		uint8_t term[2] = { 0x02u, reason };

		c->terminate_reason = reason;
		c->terminate_pending = true;
		if (!jc2_ll_enqueue_ctrl_pdu(c, term, sizeof(term), true)) {
			c->active = false;
			s_lb_diags[c->side].disc_cnt++;
			s_lb_diags[c->side].last_disc_reason = reason;
			jc2_ll_log_evt(JC2_EVT_DISCONNECTED, c->side, reason);
			if (s_lb_cbs.on_disconnected)
				s_lb_cbs.on_disconnected(c->side, reason,
							 s_lb_cbs.user_ctx);
		}
	}
}

void jc2_ll_set_adv_params(bool random_addr, uint32_t interval_us)
{
	(void)random_addr;
	(void)interval_us;
}

bool jc2_ll_send_l2cap(uint8_t side, uint16_t cid, const uint8_t *data,
		       uint16_t len)
{
	jc2_ll_conn_t *c = &s_lb_conns[side & JC2_LINK_MASK];

	return c->active && jc2_ll_enqueue_l2cap(c, cid, data, len, false);
}

void jc2_ll_drop(uint8_t side)
{
	s_lb_conns[side & JC2_LINK_MASK].active = false;
}

void jc2_ll_poll(void)
{
	uint8_t s;

	for (s = 0u; s < JC2_LL_LINKS; s++) {
		if (s_lb_conns[s].active && !s_lb_conns[s].staged_valid)
			(void)jc2_ll_stage_next_tx(&s_lb_conns[s], lb_cbs(s));
	}
}

/*
 * OpenPuck delta (NOTICE.md item 4): central role. jc2_lb_hear_adv() stands in
 * for the scanner's radio: it applies the same target match as the nRF52 ISR.
 */
bool jc2_lb_hear_adv(uint8_t ch, uint8_t hdr, const uint8_t *payload,
		     uint8_t len, uint8_t *out_link, uint8_t out_cind[36])
{
	uint8_t i;

	if (!s_lb_scan || len > 37u)
		return false;
	for (i = 0u; i < JC2_LL_LINKS; i++) {
		lb_target_t *t = &s_lb_targets[i];
		uint32_t end_us;
		uint32_t delay;

		if (!t->armed || s_lb_conns[i].active ||
		    !jc2_ll_adv_is_connectable_from(hdr, payload, len, t->addr,
						    t->addr_type,
						    s_lb_macs[i]) ||
		    (t->filter && !t->filter(hdr, payload, len)))
			continue;
		end_us = s_lb_now_us + 502u;
		delay = jc2_ll_first_event_delay(NULL, end_us, 0u);
		jc2_ll_cind_set_win_offset(
			t->pdu,
			(uint16_t)((delay - 1250u - JC2_CIND_WIN_LEAD_US) /
				   1250u));
		t->armed = false;
		jc2_ll_initiate_commit(&s_lb_conns[i], end_us, end_us + delay);
		if (out_link)
			*out_link = i;
		if (out_cind)
			memcpy(out_cind, t->pdu, JC2_CIND_LEN);
		return true;
	}
	if (s_lb_scan_report && len >= 6u &&
	    (uint8_t)(s_lb_scan_head - s_lb_scan_tail) < LB_SCAN_RING_DEPTH) {
		jc2_scan_rec_t *it = &s_lb_scan_ring[s_lb_scan_head &
						     (LB_SCAN_RING_DEPTH - 1u)];

		it->ch = ch;
		it->hdr = hdr;
		it->len = len;
		memcpy(it->data, payload, len);
		s_lb_scan_head++;
	}
	return false;
}

void jc2_ll_scan_start(uint32_t dwell_us, uint32_t pause_us, bool report)
{
	(void)dwell_us;
	(void)pause_us;
	s_lb_scan = true;
	s_lb_scan_report = report;
}

void jc2_ll_scan_stop(void)
{
	s_lb_scan = false;
	s_lb_scan_report = false;
	s_lb_scan_tail = s_lb_scan_head;
}

bool jc2_ll_scan_active(void)
{
	return s_lb_scan;
}

bool jc2_ll_scan_pop(jc2_scan_rec_t *out)
{
	if (!out || s_lb_scan_tail == s_lb_scan_head)
		return false;
	*out = s_lb_scan_ring[s_lb_scan_tail & (LB_SCAN_RING_DEPTH - 1u)];
	s_lb_scan_tail++;
	return true;
}

bool jc2_ll_connect_arm(uint8_t link, const uint8_t peer_addr[6],
			uint8_t peer_addr_type, uint16_t interval_125,
			uint16_t latency, uint16_t timeout_10ms)
{
	lb_target_t *t = &s_lb_targets[link & JC2_LINK_MASK];

	link &= JC2_LINK_MASK;
	if (!peer_addr || t->armed ||
	    !jc2_ll_initiate_prepare(&s_lb_conns[link], link, s_lb_macs[link],
				     0u, peer_addr, peer_addr_type,
				     interval_125, latency, timeout_10ms,
				     t->pdu, &s_lb_diags[link]))
		return false;
	memcpy(t->addr, peer_addr, 6);
	t->addr_type = peer_addr_type & 1u;
	t->armed = true;
	return true;
}

void jc2_ll_set_connect_filter(uint8_t link, jc2_adv_filter_t filter)
{
	s_lb_targets[link & JC2_LINK_MASK].filter = filter;
}

void jc2_ll_connect_disarm(uint8_t link)
{
	s_lb_targets[link & JC2_LINK_MASK].armed = false;
}

bool jc2_ll_connect_armed(uint8_t link)
{
	return s_lb_targets[link & JC2_LINK_MASK].armed;
}

bool jc2_ll_is_established(uint8_t link)
{
	const jc2_ll_conn_t *c = &s_lb_conns[link & JC2_LINK_MASK];

	return c->active && c->established;
}

bool jc2_ll_start_enc(uint8_t link, const uint8_t ltk_le[16],
		      const uint8_t rand[8], uint16_t ediv)
{
	return jc2_ll_enc_start(&s_lb_conns[link & JC2_LINK_MASK], ltk_le, rand,
				ediv);
}

uint8_t jc2_ll_enc_error(uint8_t link)
{
	return s_lb_conns[link & JC2_LINK_MASK].enc_error;
}

static void lb_kill(jc2_ll_conn_t *c, uint8_t reason)
{
	c->active = false;
	s_lb_diags[c->side].disc_cnt++;
	s_lb_diags[c->side].last_disc_reason = reason;
	jc2_ll_log_evt(JC2_EVT_DISCONNECTED, c->side, reason);
}

bool jc2_lb_master_tx(uint8_t link, uint8_t *out_air, uint8_t *out_len)
{
	jc2_ll_conn_t *c = &s_lb_conns[link & JC2_LINK_MASK];
	const uint8_t *tx;

	if (!c->active)
		return false;
	if (!c->staged_valid)
		(void)jc2_ll_stage_next_tx(c, lb_cbs(c->side));
	tx = jc2_ll_master_tx(c);
	*out_len = (uint8_t)(tx[1] + 2u);
	memcpy(out_air, tx, *out_len);
	return true;
}

void jc2_lb_master_rx(uint8_t link, const uint8_t *rx_air, bool can_store)
{
	jc2_ll_conn_t *c = &s_lb_conns[link & JC2_LINK_MASK];
	bool is_new = false;
	bool term_acked = false;

	if (!c->active)
		return;
	c->event_counter++;
	c->anchor_us += c->interval_us;
	jc2_ll_next_data_channel(c);
	if (!rx_air) {
		c->missed_evts++;
		return;
	}
	c->established = true;
	c->missed_evts = 0u;
	jc2_ll_master_rx(c, rx_air[0], rx_air[1], can_store, &is_new,
			 &term_acked, &s_lb_diags[c->side]);
	if (term_acked || !is_new || rx_air[1] == 0u)
		return;
	if (c->enc_rx) {
		uint8_t pt[251];

		if (!jc2_ble_ccm_decrypt(c->sk_be, c->iv, c->rx_ccm_cnt++,
					 false, rx_air[0], &rx_air[2],
					 rx_air[1], pt)) {
			lb_kill(c, 0x3Du);
			return;
		}
		jc2_ll_process_rx_pdu(c, rx_air[0], pt,
				      (uint8_t)(rx_air[1] - 4u),
				      &s_lb_diags[c->side], lb_cbs(c->side));
	} else {
		jc2_ll_process_rx_pdu(c, rx_air[0], &rx_air[2], rx_air[1],
				      &s_lb_diags[c->side], lb_cbs(c->side));
	}
}

void jc2_lb_link_loss(uint8_t link, uint8_t reason)
{
	jc2_ll_conn_t *c = &s_lb_conns[link & JC2_LINK_MASK];

	if (c->active)
		lb_kill(c, reason);
}

uint32_t jc2_ll_lock_bottom_half(void)
{
	return jc2_port_bh_lock();
}

void jc2_ll_unlock_bottom_half(uint32_t prev_key)
{
	jc2_port_bh_unlock(prev_key);
}

uint32_t jc2_ll_now_us(void)
{
	return s_lb_now_us;
}

uint32_t jc2_ll_remaining_gap_us(void)
{
	return s_lb_gap_free_us;
}

bool jc2_ll_acquire_gap(uint32_t min_free_us)
{
	if (s_lb_gap_held || s_lb_gap_free_us < min_free_us) {
		s_lb_gap_stats.skips++;
		return false;
	}
	s_lb_gap_held = true;
	s_lb_gap_stats.grants++;
	return true;
}

void jc2_ll_release_gap(void)
{
	s_lb_gap_held = false;
}

const jc2_link_diag_t *jc2_ll_get_diag(uint8_t side)
{
	return &s_lb_diags[side & JC2_LINK_MASK];
}

void jc2_ll_get_gap_stats(jc2_gap_stats_t *out, bool reset)
{
	if (out)
		*out = s_lb_gap_stats;
	if (reset)
		memset(&s_lb_gap_stats, 0, sizeof(s_lb_gap_stats));
}

#else /* Target firmware build: jc2_ll_loopback is host-test only */

typedef int jc2_ll_loopback_unused_tu_t;

#endif /* defined(JC2_HOST_TEST) */
