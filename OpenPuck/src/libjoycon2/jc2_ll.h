/*
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Braden Mund
 */

#ifndef JC2_LL_H
#define JC2_LL_H

#include "jc2_ll_core.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Target-neutral BLE 5.0 Link-Layer backend contract.
 * Implemented at link time by the active target driver (e.g. jc2_ll_nrf52.c on
 * nRF52840, jc2_ll_loopback.c under JC2_HOST_TEST, or a custom MCU backend) so
 * priority-0 radio ISRs incur zero virtual-dispatch overhead.
 *
 * Each connection event executes one RX + one TX PDU exchange and transmits
 * L2CAP ATT payloads in a single LL Data PDU, requiring BLE 4.2+ Data Length
 * Extension (DLE, 251-octet PDUs) on the peer central.
 */

/* Read the factory device MAC address (or deterministic fallback in host tests). */
void jc2_ll_read_device_mac(uint8_t out_mac[6]);

/* Hardware Link-Layer & dual-link BLE 5.0 scheduler API. */
void jc2_ll_init(const jc2_ll_callbacks_t *cbs);
void jc2_ll_set_mac(uint8_t side, const uint8_t mac_le[6]);
void jc2_ll_start_adv(uint8_t side, const uint8_t *adv_data, uint8_t adv_len,
		      const uint8_t *scan_rsp, uint8_t scan_rsp_len);
void jc2_ll_stop_adv(void);
bool jc2_ll_is_advertising(void);
uint8_t jc2_ll_adv_side(void);

bool jc2_ll_is_connected(uint8_t side);
bool jc2_ll_is_secured(uint8_t side);
uint16_t jc2_ll_get_cccd(uint8_t side, uint16_t cccd_handle);
uint16_t jc2_ll_get_mtu(uint8_t side);
uint8_t jc2_ll_tx_queue_depth(uint8_t side);
bool jc2_ll_notify(uint8_t side, uint16_t val_handle, const uint8_t *data,
		   uint16_t len, bool is_input_hvn);
void jc2_ll_disconnect(uint8_t side, uint8_t reason);
void jc2_ll_poll(void);

/*
 * OpenPuck delta (see NOTICE.md): primitives for a non-Joy-Con 2 host profile
 * (jc2_ll_set_profile() in jc2_ll_core.h).
 *
 * jc2_ll_set_adv_params: advertise AdvA as a random address instead of public,
 * and space advertising events interval_us apart (0 = the Joy-Con 2 default)
 * with the spec's pseudo-random advDelay added. Applies from the next
 * jc2_ll_start_adv().
 * jc2_ll_send_l2cap: queue one L2CAP frame on any CID; len is capped to a
 * single LL Data PDU like every other TX path here.
 * jc2_ll_drop: abandon a link locally, with no LL_TERMINATE_IND and no
 * on_disconnected callback, when the radio must change hands immediately. The
 * peer finds out through its supervision timeout.
 */
void jc2_ll_set_adv_params(bool random_addr, uint32_t interval_us);
bool jc2_ll_send_l2cap(uint8_t side, uint16_t cid, const uint8_t *data,
		       uint16_t len);
void jc2_ll_drop(uint8_t side);

/*
 * OpenPuck delta (NOTICE.md item 4): central role, on links JC2_MAX_LINKS and
 * up. No callbacks: the owner polls link state from loop context, reads the
 * disconnect reason from jc2_ll_get_diag(), and receives L2CAP frames through
 * jc2_ll_set_link_profile(). Coexists with advertising and with peripheral
 * links.
 *
 * jc2_ll_scan_start: listen dwell_us on one advertising channel, rest
 * pause_us, move to the next. With report set, every PDU heard goes to a ring
 * drained by jc2_ll_scan_pop(). Calling it again only changes the parameters.
 * jc2_ll_connect_arm: connect to this peer the next time the scanner hears it
 * advertise connectably. Uses the link's jc2_ll_set_mac() address as a public
 * one. Interval in 1.25 ms units, supervision timeout in 10 ms units. Give
 * links that should coexist the same interval; they are spaced apart then.
 * jc2_ll_is_connected() turns true when the CONNECT_IND is out,
 * jc2_ll_is_established() once the peer has answered on the new link.
 * jc2_ll_start_enc: encrypt with an LTK (rand/ediv as the peer distributed
 * them) or an STK (both zero). jc2_ll_is_secured() reports success,
 * jc2_ll_enc_error() the peer's refusal as an HCI error code (0x06 = it no
 * longer has the key).
 */
void jc2_ll_scan_start(uint32_t dwell_us, uint32_t pause_us, bool report);
void jc2_ll_scan_stop(void);
bool jc2_ll_scan_active(void);
bool jc2_ll_scan_pop(jc2_scan_rec_t *out);

bool jc2_ll_connect_arm(uint8_t link, const uint8_t peer_addr[6],
			uint8_t peer_addr_type, uint16_t interval_125,
			uint16_t latency, uint16_t timeout_10ms);
/*
 * Extra test an advert must pass before the link connects to it, called from
 * the radio ISR with ~100 us to spare. Set it before arming; NULL = none.
 */
typedef bool (*jc2_adv_filter_t)(uint8_t hdr, const uint8_t *payload,
				 uint8_t len);
void jc2_ll_set_connect_filter(uint8_t link, jc2_adv_filter_t filter);
void jc2_ll_connect_disarm(uint8_t link);
bool jc2_ll_connect_armed(uint8_t link);
bool jc2_ll_is_established(uint8_t link);
bool jc2_ll_start_enc(uint8_t link, const uint8_t ltk_le[16],
		      const uint8_t rand[8], uint16_t ediv);
uint8_t jc2_ll_enc_error(uint8_t link);

/* Mask/unmask bottom-half IRQ while leaving priority-0 radio IRQs unmasked. */
uint32_t jc2_ll_lock_bottom_half(void);
void jc2_ll_unlock_bottom_half(uint32_t prev_key);

/*
 * Generic radio-coexistence gap API.
 * Allows another 2.4 GHz protocol (or flash NVMC bond persistence) to borrow
 * exclusive radio ownership strictly inside idle windows between scheduled
 * BLE connection events.
 */
uint32_t jc2_ll_now_us(void);
uint32_t jc2_ll_remaining_gap_us(void);
bool jc2_ll_acquire_gap(uint32_t min_free_us);
void jc2_ll_release_gap(void);

const jc2_link_diag_t *jc2_ll_get_diag(uint8_t side);
void jc2_ll_get_gap_stats(jc2_gap_stats_t *out, bool reset);

#ifdef __cplusplus
}
#endif

#endif /* JC2_LL_H */
