// ble_console.cpp -- config panel over Bluetooth LE (see ble_console.h).
#include "ble_console.h"
#include "ble_console_gatt.h"
#include "config.h"
#include "identity.h"
#include "jc2_wake.h"
#include "radio.h"
#include "xbox_link.h"
#include "src/libjoycon2/jc2_ll.h"
#include <Arduino.h>
#include <nrf.h>
#include <string.h>

// The Joy-Con 2 profile uses both link slots in mode 14 and the right one for
// a wake excursion; the console never overlaps either, so the slot is free.
#define CON_SIDE JC2_SIDE_LEFT

// Let USB enumerate and rf_link settle before the Link Layer takes TIMER0 and
// the radio vectors (same hold-off Joy-Con 2 mode uses).
#define CON_START_MS 1500u

// Advertising costs rf_link ~4 ms of radio per event, so it runs far slower
// than the Joy-Con 2 profile's 18.5 ms: 100 ms keeps the picker responsive for
// well under 5% of the air time.
#define CON_ADV_US 100000u

// Connection parameters asked of the central (1.25 ms / 10 ms units). A browser
// connects at 7.5-15 ms, which leaves rf_link too few usable gaps; 30-45 ms
// costs about one 4 ms poll per interval. The 5 s supervision timeout rides out
// the events lost to a flash erase or a long rf_link cycle. Values sit inside
// Apple's accessory limits (min >= 15 ms, max >= min + 15 ms, timeout 2-6 s),
// the strictest of the hosts.
#define CON_CI_MIN 24u
#define CON_CI_MAX 36u
#define CON_SUP_10MS 500u

// rf_link gap sizing. A gap is only taken when the next BLE event is at least
// one whole rf_link cycle away, so a cycle normally never overruns into it.
#define GAP_MARGIN_US 300u
#define GAP_MIN_US 1500u
#define GAP_MAX_US 12000u
// A reacquiring multi-bond cycle can exceed a fast connection interval, so no
// gap ever qualifies. Controllers outrank the panel: past this long without
// one, rf_link runs anyway and the BLE event it overruns is skipped (the link
// retransmits; supervision is seconds away).
#define GAP_STARVE_US 15000u
// ...except in the first moments of a new link, which the Link Layer abandons
// after six missed intervals until the central's first packet has arrived.
#define GAP_PROTECT_MS 300u

static bool s_run;
static bool s_wasLink;
static uint8_t s_epoch;
static uint32_t s_linkMs;
static uint32_t s_subMs;
static bool s_paramAsked;
static char s_name[16];
static uint8_t s_nameLen;
static volatile uint32_t s_rxDropped;

// host -> device: single producer (bottom half), single consumer (loop).
static uint8_t s_rx[512];
static volatile uint16_t s_rxHead, s_rxTail;

// device -> host: loop() only. Sized for the largest frame the panel can ask
// for, the 770 B lizard map, which is written in one piece.
static uint8_t s_tx[1024];
static uint16_t s_txHead, s_txLen;
static uint32_t s_txDropped;

static uint8_t s_gapDepth;
static bool s_gapHeld;
static uint32_t s_gapT0;
static uint32_t s_gapNeedUs = GAP_MIN_US;
static uint32_t s_gapPeak[2];
static uint32_t s_gapPeakMs;
static uint32_t s_gapLastUs;
static uint32_t s_gapForced;

static inline void put16(uint8_t *p, uint16_t v)
{
	p[0] = (uint8_t)v;
	p[1] = (uint8_t)(v >> 8);
}

// GATT sink: bottom-half IRQ context.
static void rxPush(const uint8_t *d, uint16_t len)
{
	uint16_t head = s_rxHead;

	for (uint16_t i = 0; i < len; i++) {
		uint16_t next = (uint16_t)((head + 1u) % sizeof s_rx);

		if (next == s_rxTail) {
			s_rxDropped += (uint32_t)(len - i);
			break;
		}
		s_rx[head] = d[i];
		head = next;
	}
	s_rxHead = head;
}

// ---- link lifecycle (loop context) ---------------------------------------

static bool conAllowed()
{
	return g_usbMode != MODE_SW_JC2 && !jc2WakeRadioOwned();
}

static void conStartAdv()
{
	static const uint8_t flags[3] = { 0x02, 0x01, 0x06 };
	uint8_t adv[3 + 18];
	uint8_t rsp[2 + sizeof s_name];

	memcpy(adv, flags, 3);
	adv[3] = 17;
	adv[4] = 0x07; // complete list of 128-bit service UUIDs
	memcpy(&adv[5], BLE_GATT_SVC_UUID, 16);
	rsp[0] = (uint8_t)(1u + s_nameLen);
	rsp[1] = 0x09; // complete local name
	memcpy(&rsp[2], s_name, s_nameLen);
	jc2_ll_start_adv(CON_SIDE, adv, sizeof adv, rsp,
			 (uint8_t)(2u + s_nameLen));
}

static void conStart()
{
	static jc2_ll_callbacks_t cbs;
	uint8_t mac[6];

	// Same tail as the USB serial, so the Bluetooth picker entry can be
	// matched to the unit the panel shows.
	size_t ul = strlen(g_unit);
	snprintf(s_name, sizeof s_name, "OpenPuck %s",
		 ul >= 4 ? &g_unit[ul - 4] : g_unit);
	s_nameLen = (uint8_t)strlen(s_name);

	// Static random address off the factory one. The XOR keeps it apart
	// from the address Joy-Con 2 mode derives from the same FICR bytes: a
	// host that cached that mode's GATT table under this address would never
	// rediscover ours.
	jc2_ll_read_device_mac(mac);
	mac[3] ^= 0xB6;
	mac[5] |= 0xC0;

	jc2_ll_init(&cbs);
	bleGattInit(CON_SIDE, s_name, rxPush);
	jc2_ll_set_profile(bleGattProfile());
	jc2_ll_set_mac(CON_SIDE, mac);
	jc2_ll_set_adv_params(true, CON_ADV_US);
	// The BLE radio IRQs are priority 0 and timing-critical; keep the
	// fault-diag timers below them (as Joy-Con 2 mode does).
	NVIC_SetPriority(WDT_IRQn, 2);
	NVIC_SetPriority(TIMER4_IRQn, 2);
	s_wasLink = false;
	s_gapNeedUs = GAP_MIN_US;
	s_gapLastUs = jc2_ll_now_us();
	conStartAdv();
	s_run = true;
}

static void conStop()
{
	jc2_ll_stop_adv();
	jc2_ll_drop(CON_SIDE);
	jc2_ll_set_profile(NULL);
	jc2_ll_set_adv_params(false, 0);
	s_run = false;
	s_wasLink = false;
	bleGattLinkReset();
	s_txLen = 0;
}

void bleConsoleYield()
{
	if (!s_run)
		return;
	// Reached from inside loop()'s radio bracket (the wake excursion starts
	// in pollRadioCoex): give the gap back first, so the next user gets a
	// Link Layer that is scheduling normally.
	if (s_gapHeld) {
		jc2_ll_release_gap();
		s_gapHeld = false;
	}
	conStop();
}

void bleConsoleGoodbye()
{
	if (!s_run || !jc2_ll_is_connected(CON_SIDE))
		return;
	uint32_t waitMs = 20u + 4u * bleConsoleIntervalMs();
	if (waitMs > 250u)
		waitMs = 250u;
	// 0x13 = remote user terminated connection
	jc2_ll_disconnect(CON_SIDE, 0x13);
	uint32_t t0 = millis();
	while (jc2_ll_is_connected(CON_SIDE) &&
	       (uint32_t)(millis() - t0) < waitMs) {
		jc2_ll_poll();
		delay(1);
	}
}

void bleConsoleSetEnable(bool on)
{
	g_bleConsoleEn = on ? 1 : 0;
	saveCfg();
}

// Ask for the slower interval once the browser has finished discovery: asking
// earlier just stretches the dozen request/response round trips that precede
// the first status frame.
static void conParamTask(uint32_t now)
{
	const jc2_link_diag_t *d = jc2_ll_get_diag(CON_SIDE);

	if (s_paramAsked)
		return;
	if (bleGattSubscribed() && s_subMs == 0)
		s_subMs = now | 1u;
	if (!(s_subMs && (uint32_t)(now - s_subMs) >= 1500u) &&
	    (uint32_t)(now - s_linkMs) < 6000u)
		return;
	s_paramAsked = true;
	if (d->conn_interval_125 >= CON_CI_MIN && d->sup_timeout_10ms >= 200u)
		return;
	uint16_t lo = CON_CI_MIN, hi = CON_CI_MAX;
	if (d->conn_interval_125 > CON_CI_MIN && d->conn_interval_125 <= 60u) {
		lo = d->conn_interval_125;
		hi = (uint16_t)(lo + 12u);
	}
	// L2CAP Connection Parameter Update Request (code 0x12), CID 5
	uint8_t req[12] = { 0x12, 0x01, 0x08, 0x00 };
	put16(&req[4], lo);
	put16(&req[6], hi);
	put16(&req[8], 0);
	put16(&req[10], CON_SUP_10MS);
	(void)jc2_ll_send_l2cap(CON_SIDE, 0x0005u, req, sizeof req);
}

static void conTxPump()
{
	if (!bleGattSubscribed()) {
		s_txLen = 0;
		return;
	}
	// One PDU leaves per connection event, so a deep queue only adds
	// latency ahead of the next reply; two keeps the link fed.
	while (s_txLen && jc2_ll_tx_queue_depth(CON_SIDE) < 2u) {
		uint8_t chunk[BLE_GATT_MTU - 3u];
		uint16_t n = (uint16_t)(bleGattAttMax() - 3u);

		if (n > s_txLen)
			n = s_txLen;
		for (uint16_t i = 0; i < n; i++)
			chunk[i] = s_tx[(s_txHead + i) % sizeof s_tx];
		if (!bleGattNotify(chunk, n))
			break;
		s_txHead = (uint16_t)((s_txHead + n) % sizeof s_tx);
		s_txLen = (uint16_t)(s_txLen - n);
	}
}

void bleConsoleTask()
{
	uint32_t now = millis();
	bool want = g_bleConsoleEn && conAllowed();

	if (!s_run) {
		if (want && now >= CON_START_MS)
			conStart();
		return;
	}
	if (!want) {
		bleConsoleGoodbye();
		conStop();
		return;
	}
	jc2_ll_poll();
	bool link = jc2_ll_is_connected(CON_SIDE);
	if (link != s_wasLink) {
		s_wasLink = link;
		s_txLen = 0;
		s_rxTail = s_rxHead;
		if (link) {
			s_epoch++;
			s_linkMs = now;
			s_subMs = 0;
			s_paramAsked = false;
		} else {
			bleGattLinkReset();
		}
	}
	if (!link) {
		// The Link Layer stops advertising when it accepts a
		// connection; nothing restarts it after the link ends.
		if (!jc2_ll_is_advertising())
			conStartAdv();
		return;
	}
	conParamTask(now);
	conTxPump();
}

bool bleConsoleUp()
{
	return s_run && s_wasLink && bleGattSubscribed();
}

uint8_t bleConsoleEpoch()
{
	return s_epoch;
}

int bleConsoleRead()
{
	uint16_t tail = s_rxTail;

	if (tail == s_rxHead)
		return -1;
	uint8_t b = s_rx[tail];
	s_rxTail = (uint16_t)((tail + 1u) % sizeof s_rx);
	return b;
}

uint16_t bleConsoleRoom()
{
	return bleConsoleUp() ? (uint16_t)(sizeof s_tx - s_txLen) : 0;
}

bool bleConsoleWrite(const uint8_t *data, uint16_t len)
{
	if (len > bleConsoleRoom()) {
		s_txDropped++;
		return false;
	}
	uint16_t at = (uint16_t)((s_txHead + s_txLen) % sizeof s_tx);
	for (uint16_t i = 0; i < len; i++)
		s_tx[(at + i) % sizeof s_tx] = data[i];
	s_txLen = (uint16_t)(s_txLen + len);
	return true;
}

uint8_t bleConsoleStatus()
{
	uint8_t st = 0;

	if (g_bleConsoleEn)
		st |= BLECON_ST_ENABLED;
	if (s_run)
		st |= BLECON_ST_RUNNING;
	if (s_run && s_wasLink)
		st |= BLECON_ST_LINKED;
	if (g_bleConsoleEn && !conAllowed())
		st |= BLECON_ST_BLOCKED;
	return st;
}

uint8_t bleConsoleIntervalMs()
{
	if (!s_run || !s_wasLink)
		return 0;
	uint32_t ms = (jc2_ll_get_diag(CON_SIDE)->conn_interval_125 * 5u) / 4u;
	return ms > 255u ? 255u : (uint8_t)ms;
}

void bleConsolePrintStatus()
{
	const jc2_link_diag_t *d = jc2_ll_get_diag(CON_SIDE);
	jc2_gap_stats_t gs;

	jc2_ll_get_gap_stats(&gs, true);
	Serial.printf("# BLECON en=%u run=%u adv=%u link=%u sub=%u name=\"%s\" "
		      "ci=%u sup=%u phy=%u/%u dle=%u mtu=%u disc=%u:0x%02X\n",
		      (unsigned)g_bleConsoleEn, (unsigned)s_run,
		      (unsigned)(s_run && jc2_ll_is_advertising()),
		      (unsigned)s_wasLink, (unsigned)bleGattSubscribed(),
		      s_name, d->conn_interval_125, d->sup_timeout_10ms,
		      d->phy_tx, d->phy_rx, d->dle_tx_octets,
		      (unsigned)bleGattMtu(), d->disc_cnt, d->last_disc_reason);
	Serial.printf("# BLECON gap need=%luus grants=%lu skips=%lu forced=%lu "
		      "rxDrop=%lu txDrop=%lu\n",
		      (unsigned long)s_gapNeedUs, (unsigned long)gs.grants,
		      (unsigned long)gs.skips, (unsigned long)s_gapForced,
		      (unsigned long)s_rxDropped, (unsigned long)s_txDropped);
}

// ---- ESB / BLE radio arbitration (radio.h) --------------------------------

bool rfRadioEnter()
{
	if (s_gapDepth) {
		s_gapDepth++;
		return true;
	}
	// The Xbox-over-BLE link is the other radio owner: while it scans,
	// links, or streams, the ESB tasks run only inside Link Layer gaps,
	// exactly as they do for the console's own link.
	if (s_run || xboxLinkRadioBusy()) {
		uint32_t nowUs = jc2_ll_now_us();

		if (!jc2_ll_acquire_gap(s_gapNeedUs)) {
			bool starved = (uint32_t)(nowUs - s_gapLastUs) >=
				       GAP_STARVE_US;
			bool settling = s_wasLink &&
					(uint32_t)(millis() - s_linkMs) <
						GAP_PROTECT_MS;

			if (!starved || settling || !jc2_ll_acquire_gap(0))
				return false;
			s_gapForced++;
		}
		s_gapHeld = true;
		s_gapT0 = nowUs;
	}
	s_gapDepth = 1;
	return true;
}

void rfRadioLeave()
{
	if (s_gapDepth == 0 || --s_gapDepth != 0 || !s_gapHeld)
		return;
	uint32_t nowUs = jc2_ll_now_us();
	uint32_t took = (uint32_t)(nowUs - s_gapT0);
	uint32_t nowMs = millis();

	jc2_ll_release_gap();
	s_gapHeld = false;
	s_gapLastUs = nowUs;

	// Size the next gap off the longest rf_link cycle of the last
	// 250-500 ms: a quiet link needs ~1.5 ms, a reacquiring one with four
	// bonds ~9 ms, and the mix changes at runtime.
	if ((uint32_t)(nowMs - s_gapPeakMs) >= 250u) {
		s_gapPeakMs = nowMs;
		s_gapPeak[1] = s_gapPeak[0];
		s_gapPeak[0] = 0;
	}
	if (took > s_gapPeak[0])
		s_gapPeak[0] = took;
	uint32_t need =
		(s_gapPeak[0] > s_gapPeak[1] ? s_gapPeak[0] : s_gapPeak[1]) +
		GAP_MARGIN_US;
	s_gapNeedUs = need < GAP_MIN_US ? GAP_MIN_US :
		      need > GAP_MAX_US ? GAP_MAX_US :
					  need;
}
