// xbox_link.cpp -- see xbox_link.h.
//
// Everything runs in loop() context except l2capSink() (Link Layer bottom half)
// and the advert filters (radio ISR). The Link Layer sends the CONNECT_IND by
// itself once a target is armed; from then on this module polls the link state.
#include "xbox_link.h"

#include <string.h>

#include "bonds.h"
#include "config.h"
#include "controllers.h"
#include "haptics.h"
#include "rf_link.h"
#include "triton.h"
#include "xbox_gatt.h"
#include "xbox_hid.h"
#include "xbox_smp.h"
#include "src/libjoycon2/jc2_ll.h"
#include "src/libjoycon2/jc2_port.h"

#if !defined(OPK_HOST_TEST)
#include <Adafruit_LittleFS.h>
#include <Adafruit_TinyUSB.h>
#include <Arduino.h>
#include <InternalFileSystem.h>
#include "status_led.h"
using namespace Adafruit_LittleFS_Namespace;
#endif

// 10 ms, inside the 8.75-11.25 ms band these pads behave best at. Both links
// must use the same interval: that is what keeps their events apart.
#define PAD_INTERVAL_125 8u
#define PAD_LATENCY 0u
// Rides out flash erases and events lost to a long rf_link cycle.
#define PAD_SUP_10MS 400u

#define START_MS 1500u
#define PAIR_SCAN_MS 60000u
#define PAIR_SETUP_MS 20000u
// Give up on a candidate that stopped advertising, and listen for others.
#define PAIR_CATCH_MS 3000u
#define SETUP_MS 12000u
#define CLOSE_MS 400u
#define RETRY_MS 1000u
// A pad that lost our key answers every attempt with the same refusal.
#define RETRY_KEY_LOST_MS 15000u
// A held pad counts as switched off once it has been silent this long.
#define HOLD_SILENT_MS 10000u
#define BATTERY_MS 60000u
#define PUSH_MS 10u
#define RUMBLE_MIN_MS 20u
#define RUMBLE_REFRESH_MS 1000u

// Scanner duty. Each visit takes the radio from rf_link for the dwell time, so
// visits stay short, and rarer while something else is being played on.
#define SCAN_PAIR_US 3000u
#define SCAN_PAIR_PAUSE_US 3000u
#define SCAN_BG_US 2000u
#define SCAN_BG_PAUSE_US 10000u
#define SCAN_BG_BUSY_PAUSE_US 28000u

#define BOND_FILE "/xbt_bonds.bin"
#define BOND_MAGIC 0x58425432u // "XBT2"

#define CID_SIGNAL 0x0005u
#define CID_SMP 0x0006u

typedef struct {
	uint8_t used;
	uint8_t slot;
	uint8_t addr_type;
	uint8_t addr[6];
	uint8_t rsvd;
	uint16_t pid;
	xbox_smp_key_t key;
} xbt_bond_t;

typedef struct {
	uint32_t magic;
	xbt_bond_t pad[XBT_PADS];
} xbt_file_t;

// Phases of XBP_CONNECTING.
enum { PH_ESTABLISH, PH_SMP, PH_ENCRYPT, PH_KEYS, PH_GATT };

// Bottom half -> loop. Sized for a discovery response plus the notifications
// of one stalled loop() pass; a power of two.
#define RX_DEPTH 8u
#define RX_MAX XBG_MTU
typedef struct {
	uint16_t cid;
	uint8_t len;
	uint8_t data[RX_MAX];
} rx_ent_t;

typedef struct {
	xbt_bond_t bond;
	xbt_pad_state_t state;
	uint8_t phase;
	uint8_t err;
	bool pairing; // this link comes from the pairing flow
	uint8_t peer[6];
	uint8_t peer_type;
	uint32_t since; // entered the current state / phase
	uint32_t retry_at;
	uint32_t heard; // last advert while held
	xbt_pad_state_t after_close;
	xbt_err_t close_err;

	xbox_smp_t smp;
	xbox_gatt_t gatt;

	rx_ent_t rx[RX_DEPTH];
	volatile uint8_t rx_head, rx_tail;

	uint8_t seq;
	uint32_t pushed;
	uint32_t batt_at;
	bool guide;
	uint32_t guide_at;

	uint8_t rum_low, rum_high; // wanted by the host
	bool rum_dirty;
	bool identify;
	uint32_t rum_at;
} pad_t;

static pad_t s_pad[XBT_PADS];
static bool s_up; // Link Layer initialised by us
static uint8_t s_mac[6];
static bool s_blocked;
static uint32_t s_now;

static xbt_pair_state_t s_pair;
static xbt_err_t s_pairErr;
static uint32_t s_pairAt;
static int8_t s_pairPad = -1;
// Devices that turned out not to be controllers, for the rest of the scan.
static uint8_t s_reject[4][6];
static uint8_t s_nreject;

#define LINK(i) ((uint8_t)(XBT_LINK0 + (i)))

static void closePad(uint8_t i, xbt_pad_state_t after, xbt_err_t err);

// ---- platform seams -------------------------------------------------------

#if defined(OPK_HOST_TEST)
uint8_t g_xbtTestMode;
static xbt_file_t s_file;
static bool s_fileValid;

static uint8_t usbMode()
{
	return g_xbtTestMode;
}
static bool fileRead(xbt_file_t *f)
{
	*f = s_file;
	return s_fileValid;
}
static void fileWrite(const xbt_file_t *f)
{
	s_file = *f;
	s_fileValid = true;
}
static void wakeHost()
{
}
static bool steamPadLinked()
{
	return false;
}
#else
static uint8_t usbMode()
{
	return g_usbMode;
}
static bool fileRead(xbt_file_t *f)
{
	File h(InternalFS);
	bool ok = false;

	if (h.open(BOND_FILE, FILE_O_READ)) {
		ok = h.read((uint8_t *)f, sizeof *f) == (int)sizeof *f;
		h.close();
	}
	return ok;
}
static void fileWrite(const xbt_file_t *f)
{
	InternalFS.remove(BOND_FILE);
	File h(InternalFS);

	if (h.open(BOND_FILE, FILE_O_WRITE)) {
		h.write((const uint8_t *)f, sizeof *f);
		h.close();
	}
}
static void wakeHost()
{
	if (!USBDevice.suspended())
		return;
	USBDevice.remoteWakeup();
	ledWakePulse();
	if (g_active)
		g_active->wakeEvent();
}
static bool steamPadLinked()
{
	return anySlotLinkUp();
}
#endif

static void saveFile()
{
	xbt_file_t f;

	memset(&f, 0, sizeof f);
	f.magic = BOND_MAGIC;
	for (uint8_t i = 0; i < XBT_PADS; i++)
		f.pad[i] = s_pad[i].bond;
	fileWrite(&f);
}

// ---- bond slots -----------------------------------------------------------

static bool hasSlot(const pad_t *p)
{
	return p->bond.used && p->bond.slot < NSLOT;
}

static int freeSlot()
{
	for (int s = 0; s < NSLOT; s++)
		if (!g_slot[s].used)
			return s;
	return -1;
}

static void slotNeutral(uint8_t slot)
{
	memset(&g_in[slot], 0, sizeof g_in[slot]);
	g_in[slot].az = 16384;
	g_battery[slot] = 0;
	relayClearSlot(slot);
}

// The record tags the slot for the host-side bond queries; it is not an RF bond
// and saveBonds() never writes it.
static void slotClaim(const pad_t *p)
{
	Slot &s = g_slot[p->bond.slot];

	memset(s.rec, 0, sizeof s.rec);
	memcpy(s.rec, "XBT", 3);
	s.rec[3] = p->bond.addr_type;
	memcpy(&s.rec[4], p->bond.addr, 6);
	s.pendingQueryCmd = 0;
	s.ble = true;
	s.used = true;
}

static void slotRelease(uint8_t slot)
{
	if (slot >= NSLOT || !g_slot[slot].ble)
		return;
	g_connReplyMs[slot] = 0;
	g_slot[slot].used = false;
	g_slot[slot].ble = false;
	memset(g_slot[slot].rec, 0, sizeof g_slot[slot].rec);
	slotNeutral(slot);
}

// ---- output to the USB modes ----------------------------------------------

static void push(pad_t *p)
{
	uint8_t rep[XBOX_REP45_LEN];
	uint8_t slot = p->bond.slot;

	g_in[slot].imuTimestampUs = s_now * 1000u;
	xboxBuildReport45(rep, p->seq++, &g_in[slot]);
	p->pushed = s_now;
	if (g_active)
		g_active->onReport45(slot, rep, true, sizeof rep);
}

// Release everything the host still sees held, then let the slot go stale.
static void pushNeutral(pad_t *p)
{
	if (!hasSlot(p))
		return;
	slotNeutral(p->bond.slot);
	push(p);
}

// ---- Link Layer -----------------------------------------------------------

static void l2capSink(uint8_t link, uint16_t cid, const uint8_t *data,
		      uint16_t len, void *ctx)
{
	pad_t *p = &s_pad[(link - XBT_LINK0) % XBT_PADS];
	rx_ent_t *e;

	(void)ctx;
	if (len == 0 || len > RX_MAX ||
	    (uint8_t)(p->rx_head - p->rx_tail) >= RX_DEPTH)
		return;
	e = &p->rx[p->rx_head % RX_DEPTH];
	e->cid = cid;
	e->len = (uint8_t)len;
	memcpy(e->data, data, len);
	jc2_port_dmb();
	p->rx_head++;
}

// LE Encryption only: nothing we would then have to support as a central.
static const uint8_t LL_FEATURES[8] = { 0x01 };
static const jc2_ll_profile_t PROFILE = { l2capSink, LL_FEATURES, NULL };

// Microsoft's manufacturer data: 06 00 00 00 normally, 06 00 03 00 80 (Swift
// Pair) in pairing mode. Other Swift Pair devices send the same, so the final
// word is the GATT table; an Appearance other than gamepad only saves time.
bool xboxAdvIsPairing(uint8_t hdr, const uint8_t *payload, uint8_t len)
{
	bool swift = false;
	uint8_t i = 6;

	if ((hdr & 0x0Fu) != 0) // ADV_IND
		return false;
	while (i + 1u < len) {
		uint8_t n = payload[i];
		const uint8_t *ad = &payload[i + 1u];

		if (n == 0 || i + 1u + n > len)
			break;
		if (ad[0] == 0xFF && n >= 4 && ad[1] == 0x06 && ad[2] == 0x00 &&
		    ad[3] == 0x03)
			swift = true;
		if (ad[0] == 0x19 && n == 3 && (ad[1] != 0xC4 || ad[2] != 0x03))
			return false;
		i = (uint8_t)(i + 1u + n);
	}
	return swift;
}

// A paired pad put into pairing mode is meant for another host.
static bool advIsReconnect(uint8_t hdr, const uint8_t *payload, uint8_t len)
{
	return !xboxAdvIsPairing(hdr, payload, len);
}

static void radioUp()
{
	if (s_up)
		return;
	s_up = true;
	jc2_ll_read_device_mac(s_mac);
	// NULL: the console or the wake excursion may have callbacks installed.
	jc2_ll_init(NULL);
	for (uint8_t i = 0; i < XBT_PADS; i++) {
		jc2_ll_set_mac(LINK(i), s_mac);
		jc2_ll_set_link_profile(LINK(i), &PROFILE);
	}
#if !defined(OPK_HOST_TEST)
	// Keep the fault-diag timers below the radio IRQs (see ble_console).
	NVIC_SetPriority(WDT_IRQn, 2);
	NVIC_SetPriority(TIMER4_IRQn, 2);
#endif
}

static bool linked(uint8_t i)
{
	return s_up && jc2_ll_is_connected(LINK(i));
}

static bool arm(uint8_t i, const uint8_t addr[6], uint8_t type, bool pairing)
{
	pad_t *p = &s_pad[i];

	radioUp();
	jc2_ll_connect_disarm(LINK(i));
	p->rx_tail = p->rx_head;
	jc2_ll_set_connect_filter(LINK(i),
				  pairing ? xboxAdvIsPairing : advIsReconnect);
	if (!jc2_ll_connect_arm(LINK(i), addr, type, PAD_INTERVAL_125,
				PAD_LATENCY, PAD_SUP_10MS))
		return false;
	memcpy(p->peer, addr, 6);
	p->peer_type = type;
	p->pairing = pairing;
	return true;
}

static void scanTask()
{
	bool pairing = s_pair == XBT_PAIR_SCANNING;
	bool search = false, hold = false, ready = false;

	for (uint8_t i = 0; i < XBT_PADS; i++) {
		if (s_up && jc2_ll_connect_armed(LINK(i)))
			search = true;
		if (s_pad[i].state == XBP_HOLD)
			hold = true;
		if (s_pad[i].state == XBP_READY)
			ready = true;
	}
	if (pairing) {
		radioUp();
		jc2_ll_scan_start(SCAN_PAIR_US, SCAN_PAIR_PAUSE_US, true);
	} else if (search || hold) {
		radioUp();
		jc2_ll_scan_start(SCAN_BG_US,
				  ready || steamPadLinked() ?
					  SCAN_BG_BUSY_PAUSE_US :
					  SCAN_BG_PAUSE_US,
				  hold);
	} else if (s_up && jc2_ll_scan_active()) {
		jc2_ll_scan_stop();
	}
}

// ---- pairing --------------------------------------------------------------

static void pairEnd(xbt_err_t err)
{
	s_pair = err ? XBT_PAIR_FAILED : XBT_PAIR_DONE;
	s_pairErr = err;
	s_pairPad = -1;
}

static bool rejected(const uint8_t addr[6])
{
	for (uint8_t i = 0; i < s_nreject; i++)
		if (!memcmp(s_reject[i], addr, 6))
			return true;
	return false;
}

static int padByAddr(const uint8_t addr[6])
{
	for (uint8_t i = 0; i < XBT_PADS; i++)
		if (s_pad[i].bond.used && !memcmp(s_pad[i].bond.addr, addr, 6))
			return i;
	return -1;
}

static int freePad()
{
	for (uint8_t i = 0; i < XBT_PADS; i++)
		if (s_pad[i].state == XBP_EMPTY)
			return i;
	return -1;
}

// A pad in pairing mode was heard: connect to it on its next advert.
static void pairFound(const uint8_t addr[6], uint8_t type)
{
	int i = padByAddr(addr);

	if (rejected(addr) || s_pairPad >= 0)
		return;
	if (i < 0) {
		i = freePad();
		if (i < 0) {
			pairEnd(XBT_ERR_FULL);
			return;
		}
		if (freeSlot() < 0) {
			pairEnd(XBT_ERR_NO_SLOT);
			return;
		}
	}
	// A pad we already know is being paired again: it cannot still be on
	// the old link, whatever our side believes.
	if (linked((uint8_t)i)) {
		pushNeutral(&s_pad[i]);
		jc2_ll_drop(LINK(i));
	}
	if (!arm((uint8_t)i, addr, type, true))
		return;
	s_pairPad = (int8_t)i;
	s_pad[i].state = XBP_CONNECTING;
	s_pad[i].phase = PH_ESTABLISH;
	s_pad[i].since = s_now;
}

static void pairTask()
{
	jc2_scan_rec_t rec;

	while (s_up && jc2_ll_scan_pop(&rec)) {
		uint8_t type = (rec.hdr >> 6) & 1u;
		int i = padByAddr(rec.data);

		if (i >= 0)
			s_pad[i].heard = s_now;
		if (s_pair == XBT_PAIR_SCANNING &&
		    xboxAdvIsPairing(rec.hdr, rec.data, rec.len))
			pairFound(rec.data, type);
	}
	if (s_pair == XBT_PAIR_SCANNING && s_now - s_pairAt >= PAIR_SCAN_MS) {
		int8_t i = s_pairPad;

		pairEnd(XBT_ERR_TIMEOUT);
		if (i >= 0)
			closePad((uint8_t)i, XBP_SEARCHING, XBT_ERR_NONE);
	}
}

// ---- connection setup -----------------------------------------------------

static void setPhase(pad_t *p, uint8_t phase)
{
	p->phase = phase;
	p->since = s_now;
}

// Where a pad goes when its link is gone.
static void rest(uint8_t i, xbt_pad_state_t want)
{
	pad_t *p = &s_pad[i];

	if (!p->bond.used)
		want = XBP_EMPTY;
	else if (!hasSlot(p) || (want == XBP_SEARCHING && !g_xbtAuto))
		want = XBP_OFF;
	p->state = want;
	p->since = s_now;
	p->heard = s_now;
	p->pairing = false;
}

static void closePad(uint8_t i, xbt_pad_state_t after, xbt_err_t err)
{
	pad_t *p = &s_pad[i];

	if (s_up)
		jc2_ll_connect_disarm(LINK(i));
	if (p->state == XBP_READY)
		pushNeutral(p);
	if (hasSlot(p))
		g_connReplyMs[p->bond.slot] = 0;
	p->err = err;
	p->after_close = after;
	if (linked(i)) {
		// 0x13: remote user terminated connection
		jc2_ll_disconnect(LINK(i), 0x13);
		p->state = XBP_CLOSING;
		p->since = s_now;
	} else {
		rest(i, after);
	}
}

// Setup failed or the link broke.
static void linkFailed(uint8_t i, xbt_err_t err)
{
	pad_t *p = &s_pad[i];
	bool pairing = p->pairing;

	p->retry_at = s_now +
		      (err == XBT_ERR_KEY_LOST ? RETRY_KEY_LOST_MS : RETRY_MS);
	bool noAnswer = err == XBT_ERR_LOST && p->phase == PH_ESTABLISH;

	closePad(i, XBP_SEARCHING, err);
	if (!pairing || s_pairPad != (int8_t)i)
		return;
	// A CONNECT_IND is easily lost; the pad is still advertising.
	if (noAnswer) {
		s_pairPad = -1;
		s_pair = XBT_PAIR_SCANNING;
		return;
	}
	if (err == XBT_ERR_NOT_XBOX &&
	    s_nreject < sizeof s_reject / sizeof s_reject[0]) {
		memcpy(s_reject[s_nreject++], p->peer, 6);
		s_pairPad = -1;
		s_pair = XBT_PAIR_SCANNING;
		return;
	}
	pairEnd(err);
}

static void becomeReady(uint8_t i)
{
	pad_t *p = &s_pad[i];

	if (p->pairing) {
		xbt_bond_t *b = &p->bond;
		uint8_t slot = b->used ? b->slot : 0xFF;

		if (slot >= NSLOT) {
			int s = freeSlot();

			if (s < 0) {
				linkFailed(i, XBT_ERR_NO_SLOT);
				return;
			}
			slot = (uint8_t)s;
		}
		memset(b, 0, sizeof *b);
		b->used = 1;
		b->slot = slot;
		b->addr_type = p->peer_type;
		memcpy(b->addr, p->peer, 6);
		b->pid = p->gatt.pid;
		b->key = p->smp.key;
		slotClaim(p);
		saveFile();
		if (s_pairPad == (int8_t)i)
			pairEnd(XBT_ERR_NONE);
	}
	p->pairing = false;
	p->err = XBT_ERR_NONE;
	p->state = XBP_READY;
	p->batt_at = s_now;
	p->guide = false;
	p->rum_low = p->rum_high = 0;
	p->rum_dirty = false;
	p->identify = false;
	p->rum_at = s_now - RUMBLE_MIN_MS;
	slotNeutral(p->bond.slot);
	g_connReplyMs[p->bond.slot] = s_now ? s_now : 1;
	wakeHost();
}

static void rxTask(pad_t *p, uint8_t link)
{
	while (p->rx_tail != p->rx_head) {
		const rx_ent_t *e = &p->rx[p->rx_tail % RX_DEPTH];

		jc2_port_dmb();
		if (e->cid == XBG_CID) {
			xboxGattRx(&p->gatt, e->data, e->len);
		} else if (e->cid == CID_SMP) {
			// The pad's keys follow its last encryption PDU at
			// once, possibly ahead of setupTask() noticing.
			if (p->phase == PH_ENCRYPT && p->pairing &&
			    jc2_ll_is_secured(link)) {
				xboxSmpEncrypted(&p->smp);
				setPhase(p, PH_KEYS);
			}
			if (p->phase == PH_SMP || p->phase == PH_KEYS)
				xboxSmpRx(&p->smp, e->data, e->len);
		} else if (e->cid == CID_SIGNAL && e->len >= 4 &&
			   e->data[0] == 0x12) {
			// Connection Parameter Update Request: refused, both
			// pads have to keep the same interval.
			uint8_t rsp[6] = { 0x13, e->data[1], 2, 0, 1, 0 };

			(void)jc2_ll_send_l2cap(link, CID_SIGNAL, rsp,
						sizeof rsp);
		}
		jc2_port_dmb();
		p->rx_tail++;
	}
}

static void txTask(pad_t *p, uint8_t link)
{
	// The Link Layer sends one PDU per connection event; anything deeper
	// only delays the newest rumble.
	while (jc2_ll_tx_queue_depth(link) < 2u) {
		xbox_smp_pdu_t s;
		xbox_gatt_pdu_t g;

		if (xboxSmpPop(&p->smp, &s))
			(void)jc2_ll_send_l2cap(link, CID_SMP, s.data, s.len);
		else if (xboxGattPop(&p->gatt, &g))
			(void)jc2_ll_send_l2cap(link, XBG_CID, g.data, g.len);
		else
			break;
	}
}

static void setupTask(uint8_t i)
{
	pad_t *p = &s_pad[i];
	uint8_t link = LINK(i);

	if (p->phase == PH_ESTABLISH) {
		// Still waiting for the next advert of the pad being paired.
		if (jc2_ll_connect_armed(link)) {
			if (s_now - p->since >= PAIR_CATCH_MS)
				linkFailed(i, XBT_ERR_LOST);
			return;
		}
		if (p->pairing && s_pair == XBT_PAIR_SCANNING)
			s_pair = XBT_PAIR_LINKING;
	}
	if (!linked(i)) {
		// 0x05 authentication failure, 0x06 PIN or key missing
		uint8_t why = jc2_ll_get_diag(link)->last_disc_reason;
		bool key = p->phase != PH_ESTABLISH &&
			   (why == 0x05 || why == 0x06);

		linkFailed(i, !key	 ? XBT_ERR_LOST :
			      p->pairing ? XBT_ERR_AUTH :
					   XBT_ERR_KEY_LOST);
		return;
	}
	if (s_now - p->since >= (p->pairing ? PAIR_SETUP_MS : SETUP_MS)) {
		linkFailed(i, XBT_ERR_LOST);
		return;
	}

	switch (p->phase) {
	case PH_ESTABLISH:
		if (!jc2_ll_is_established(link))
			break;
		memset(&p->gatt, 0, sizeof p->gatt);
		memset(&p->smp, 0, sizeof p->smp);
		if (p->pairing) {
			xboxSmpStart(&p->smp, 0, s_mac, p->peer_type, p->peer);
			setPhase(p, PH_SMP);
		} else if (jc2_ll_start_enc(link, p->bond.key.ltk,
					    p->bond.key.rand,
					    p->bond.key.ediv)) {
			setPhase(p, PH_ENCRYPT);
		}
		break;

	case PH_SMP:
		if (p->smp.state == XBS_WAIT_ENC) {
			static const uint8_t zero[8] = { 0 };

			if (jc2_ll_start_enc(link, p->smp.stk, zero, 0))
				setPhase(p, PH_ENCRYPT);
		} else if (p->smp.state == XBS_FAILED) {
			linkFailed(i, XBT_ERR_AUTH);
		}
		break;

	case PH_ENCRYPT:
		if (jc2_ll_enc_error(link)) {
			linkFailed(i, p->pairing ? XBT_ERR_AUTH :
						   XBT_ERR_KEY_LOST);
		} else if (jc2_ll_is_secured(link)) {
			if (p->pairing) {
				xboxSmpEncrypted(&p->smp);
				setPhase(p, PH_KEYS);
			} else {
				xboxGattStart(&p->gatt);
				setPhase(p, PH_GATT);
			}
		}
		break;

	case PH_KEYS:
		if (p->smp.state == XBS_FAILED) {
			linkFailed(i, XBT_ERR_AUTH);
		} else if (p->smp.state == XBS_DONE) {
			xboxGattStart(&p->gatt);
			setPhase(p, PH_GATT);
		}
		break;

	case PH_GATT:
		// Output report 3 tells a gamepad from a mouse or keyboard,
		// which have an input report 1 as well.
		if (p->gatt.state == XBG_FAILED)
			linkFailed(i, p->gatt.fail_err ? XBT_ERR_AUTH :
							 XBT_ERR_NOT_XBOX);
		else if (p->gatt.state == XBG_READY && !p->gatt.h_output)
			linkFailed(i, XBT_ERR_NOT_XBOX);
		else if (p->gatt.state == XBG_READY)
			becomeReady(i);
		break;
	}
}

// ---- streaming ------------------------------------------------------------

static void rumbleTask(uint8_t i)
{
	pad_t *p = &s_pad[i];
	uint8_t rep[XBOX_OUT_LEN];
	RelayMsg m;

	while (hapticPopRelayMsg(p->bond.slot, &m)) {
		if (m.rid == 0x9F && !m.isHaptic) {
			// The Steam Controller's power-off. The pad has no such
			// command, but switches itself off when left alone.
			xboxLinkDisconnect(i);
			return;
		}
		// The other reports drive trackpad haptics.
		if (m.rid != 0x80 || m.len < 8)
			continue;
		uint8_t low = m.data[0] ? m.data[4] : 0;
		uint8_t high = m.data[0] ? m.data[7] : 0;

		if (low != p->rum_low || high != p->rum_high ||
		    ((low || high) && s_now - p->rum_at >= RUMBLE_REFRESH_MS))
			p->rum_dirty = true;
		p->rum_low = low;
		p->rum_high = high;
	}
	// These pads have crashed on densely repeated rumble writes: send only
	// changes, spaced out, always the newest.
	if (s_now - p->rum_at < RUMBLE_MIN_MS)
		return;
	if (p->identify) {
		xboxBuildIdentify(rep);
		if (xboxGattWriteOutput(&p->gatt, rep, sizeof rep)) {
			p->identify = false;
			p->rum_at = s_now;
		}
	} else if (p->rum_dirty) {
		xboxBuildRumble(rep, p->rum_low, p->rum_high);
		if (xboxGattWriteOutput(&p->gatt, rep, sizeof rep)) {
			p->rum_dirty = false;
			p->rum_at = s_now;
		}
	}
}

static void readyTask(uint8_t i)
{
	pad_t *p = &s_pad[i];
	uint8_t slot = p->bond.slot;
	bool fresh = false;

	if (!linked(i)) {
		linkFailed(i, XBT_ERR_NONE);
		return;
	}
	// The pad only reports changes, so liveness is the link's, not the
	// input's.
	g_connReplyMs[slot] = s_now ? s_now : 1;

	if (p->gatt.input_new) {
		p->gatt.input_new = false;
		if (p->gatt.input_len >= XBOX_IN_MIN) {
			xboxParseInput(p->gatt.input, &g_in[slot]);
			fresh = true;
		}
	}
	// Repeated when idle: a mode may have been unable to take the last one.
	if (fresh || s_now - p->pushed >= PUSH_MS)
		push(p);

	if (p->gatt.battery_new) {
		p->gatt.battery_new = false;
		g_battery[slot] = p->gatt.battery;
	}
	if (s_now - p->batt_at >= BATTERY_MS) {
		p->batt_at = s_now;
		xboxGattReadBattery(&p->gatt);
	}

	// The Xbox button wakes the host on a short press, as Steam does on the
	// Steam Controller.
	bool guide = (g_in[slot].buttons & TB_STEAM) != 0;
	if (guide && !p->guide)
		p->guide_at = s_now;
	if (!guide && p->guide && s_now - p->guide_at < 1000u)
		wakeHost();
	p->guide = guide;

	rumbleTask(i);
}

static void padTask(uint8_t i)
{
	pad_t *p = &s_pad[i];
	uint8_t link = LINK(i);

	if (p->state >= XBP_CONNECTING && p->state <= XBP_READY && linked(i))
		rxTask(p, link);

	switch (p->state) {
	case XBP_SEARCHING:
		if (linked(i)) {
			p->state = XBP_CONNECTING;
			setPhase(p, PH_ESTABLISH);
		} else if (!jc2_ll_connect_armed(link) &&
			   (int32_t)(s_now - p->retry_at) >= 0) {
			(void)arm(i, p->bond.addr, p->bond.addr_type, false);
		}
		break;
	case XBP_CONNECTING:
		setupTask(i);
		break;
	case XBP_READY:
		readyTask(i);
		break;
	case XBP_HOLD:
		if (s_now - p->heard >= HOLD_SILENT_MS)
			rest(i, XBP_SEARCHING);
		break;
	case XBP_CLOSING:
		if (linked(i) && s_now - p->since < CLOSE_MS)
			break;
		if (linked(i))
			jc2_ll_drop(link);
		rest(i, p->after_close);
		break;
	default:
		break;
	}

	if ((p->state == XBP_CONNECTING || p->state == XBP_READY) && linked(i))
		txTask(p, link);
}

// ---- public API -----------------------------------------------------------

static void fixSlots()
{
	bool moved = false;

	for (uint8_t i = 0; i < XBT_PADS; i++) {
		pad_t *p = &s_pad[i];

		if (!p->bond.used)
			continue;
		// An imported Steam Controller bond may have taken the slot.
		if (p->bond.slot >= NSLOT || g_slot[p->bond.slot].used) {
			int s = freeSlot();

			p->bond.slot = s < 0 ? 0xFF : (uint8_t)s;
			moved = true;
		}
		if (hasSlot(p)) {
			slotClaim(p);
			slotNeutral(p->bond.slot);
		}
	}
	if (moved)
		saveFile();
}

void xboxLinkInit()
{
	xbt_file_t f;

	memset(s_pad, 0, sizeof s_pad);
	s_up = false;
	s_blocked = false;
	s_pair = XBT_PAIR_IDLE;
	s_pairErr = XBT_ERR_NONE;
	s_pairPad = -1;
	if (fileRead(&f) && f.magic == BOND_MAGIC) {
		for (uint8_t i = 0; i < XBT_PADS; i++)
			if (f.pad[i].used == 1)
				s_pad[i].bond = f.pad[i];
		bool swapped = s_pad[0].bond.used && s_pad[1].bond.used &&
			       s_pad[0].bond.slot > s_pad[1].bond.slot;

		fixSlots();
		// Relocation must not turn the players around.
		if (hasSlot(&s_pad[0]) && hasSlot(&s_pad[1]) &&
		    swapped != (s_pad[0].bond.slot > s_pad[1].bond.slot))
			xboxLinkSwap();
	}
	for (uint8_t i = 0; i < XBT_PADS; i++)
		rest(i, XBP_SEARCHING);
}

static void poll(uint32_t now)
{
	bool blocked = usbMode() == MODE_SW_JC2;

	s_now = now;
	s_blocked = blocked;
	if (blocked)
		return;
	if (s_up)
		jc2_ll_poll();
	pairTask();
	for (uint8_t i = 0; i < XBT_PADS; i++)
		padTask(i);
	scanTask();
}

void xboxLinkTask()
{
#if !defined(OPK_HOST_TEST)
	uint32_t now = millis();

	if (now >= START_MS)
		poll(now);
#endif
}

void xboxLinkInfo(xbt_info_t *out)
{
	memset(out, 0, sizeof *out);
	out->autoconn = g_xbtAuto != 0;
	out->blocked = s_blocked;
	out->pair = s_pair;
	out->pair_err = s_pairErr;
	if (s_pair == XBT_PAIR_SCANNING) {
		uint32_t gone = s_now - s_pairAt;

		out->pair_secs =
			gone >= PAIR_SCAN_MS ?
				0 :
				(uint8_t)((PAIR_SCAN_MS - gone + 999) / 1000);
	}
	for (uint8_t i = 0; i < XBT_PADS; i++) {
		const pad_t *p = &s_pad[i];
		xbt_pad_info_t *o = &out->pad[i];

		// A new pad only becomes visible once it is paired.
		o->state = p->bond.used ? p->state : XBP_EMPTY;
		o->slot = 0xFF;
		if (!p->bond.used)
			continue;
		o->err = p->err;
		o->slot = p->bond.slot;
		o->pid = p->bond.pid;
		memcpy(o->addr, p->bond.addr, 6);
		if (p->state == XBP_READY) {
			o->battery = g_battery[p->bond.slot];
			o->interval_125 = PAD_INTERVAL_125;
		}
	}
}

void xboxLinkPair()
{
	if (s_blocked) {
		pairEnd(XBT_ERR_BLOCKED);
		return;
	}
	if (s_pair == XBT_PAIR_SCANNING || s_pair == XBT_PAIR_LINKING)
		return;
	if (freePad() >= 0 && freeSlot() < 0) {
		pairEnd(XBT_ERR_NO_SLOT);
		return;
	}
	s_pair = XBT_PAIR_SCANNING;
	s_pairErr = XBT_ERR_NONE;
	s_pairAt = s_now;
	s_pairPad = -1;
	s_nreject = 0;
}

void xboxLinkPairCancel()
{
	int8_t i = s_pairPad;

	s_pair = XBT_PAIR_IDLE;
	s_pairErr = XBT_ERR_NONE;
	s_pairPad = -1;
	if (i >= 0)
		closePad((uint8_t)i, XBP_SEARCHING, XBT_ERR_NONE);
}

void xboxLinkUnpair(uint8_t i)
{
	if (i >= XBT_PADS || !s_pad[i].bond.used)
		return;
	if (s_pairPad == (int8_t)i)
		xboxLinkPairCancel();
	closePad(i, XBP_EMPTY, XBT_ERR_NONE);
	slotRelease(s_pad[i].bond.slot);
	memset(&s_pad[i].bond, 0, sizeof s_pad[i].bond);
	saveFile();
}

void xboxLinkIdentify(uint8_t i)
{
	if (i < XBT_PADS && s_pad[i].state == XBP_READY)
		s_pad[i].identify = true;
}

void xboxLinkDisconnect(uint8_t i)
{
	if (i < XBT_PADS && s_pad[i].bond.used &&
	    (s_pad[i].state == XBP_READY || s_pad[i].state == XBP_CONNECTING) &&
	    s_pairPad != (int8_t)i)
		closePad(i, XBP_HOLD, XBT_ERR_NONE);
}

void xboxLinkConnect(uint8_t i)
{
	if (i >= XBT_PADS || !hasSlot(&s_pad[i]) ||
	    (s_pad[i].state != XBP_HOLD && s_pad[i].state != XBP_OFF &&
	     s_pad[i].state != XBP_SEARCHING))
		return;
	s_pad[i].retry_at = s_now;
	s_pad[i].state = XBP_SEARCHING;
}

void xboxLinkSwap()
{
	pad_t *a = &s_pad[0], *b = &s_pad[1];
	uint8_t t;

	if (!hasSlot(a) || !hasSlot(b))
		return;
	// The input each slot shows belongs to the other pad from here on.
	pushNeutral(a);
	pushNeutral(b);
	t = a->bond.slot;
	a->bond.slot = b->bond.slot;
	b->bond.slot = t;
	slotClaim(a);
	slotClaim(b);
	// Have each pad's next poll restate its input and stop its motors, and
	// refill the battery level.
	for (uint8_t i = 0; i < XBT_PADS; i++) {
		pad_t *p = &s_pad[i];

		g_connReplyMs[p->bond.slot] =
			p->state == XBP_READY ? (s_now ? s_now : 1) : 0;
		p->gatt.input_new = p->gatt.input_len != 0;
		p->gatt.battery_new = p->gatt.battery != 0;
		p->rum_low = p->rum_high = 0;
		p->rum_dirty = true;
	}
	saveFile();
}

void xboxLinkSetAuto(bool on)
{
	g_xbtAuto = on ? 1 : 0;
	saveCfg();
	for (uint8_t i = 0; i < XBT_PADS; i++) {
		pad_t *p = &s_pad[i];

		if (on && p->state == XBP_OFF) {
			rest(i, XBP_SEARCHING);
		} else if (!on && p->state == XBP_SEARCHING && !linked(i)) {
			if (s_up)
				jc2_ll_connect_disarm(LINK(i));
			p->state = XBP_OFF;
		}
	}
}

void xboxLinkAction(uint8_t action)
{
	uint8_t pad = action & 0x0Fu;

	switch (action & 0xF0u) {
	case 0:
		if (action == XBT_ACT_PAIR)
			xboxLinkPair();
		else if (action == XBT_ACT_CANCEL)
			xboxLinkPairCancel();
		else if (action == XBT_ACT_SWAP)
			xboxLinkSwap();
		break;
	case XBT_ACT_UNPAIR:
		xboxLinkUnpair(pad);
		break;
	case XBT_ACT_IDENTIFY:
		xboxLinkIdentify(pad);
		break;
	case XBT_ACT_DISCONNECT:
		xboxLinkDisconnect(pad);
		break;
	case XBT_ACT_CONNECT:
		xboxLinkConnect(pad);
		break;
	}
}

bool xboxLinkRadioBusy()
{
	if (!s_up)
		return false;
	if (jc2_ll_scan_active())
		return true;
	for (uint8_t i = 0; i < XBT_PADS; i++)
		if (jc2_ll_is_connected(LINK(i)))
			return true;
	return false;
}

#if defined(OPK_HOST_TEST)
void xboxLinkPoll(uint32_t now)
{
	poll(now);
}

void xboxLinkTestReset(bool wipe_file)
{
	if (wipe_file) {
		s_fileValid = false;
		memset(&s_file, 0, sizeof s_file);
	}
	memset(g_slot, 0, sizeof g_slot);
	memset(g_connReplyMs, 0, sizeof g_connReplyMs);
	s_now = 0;
}
#endif
