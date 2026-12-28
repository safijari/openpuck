// ble_sniffer.ino -- passive BLE advertising-channel sniffer.
//
// Debug tool for the Xbox-over-BLE bring-up. It listens on the three
// advertising channels (37/38/39) with the advertising access address
// (0x8E89BED6 / CRCInit 0x555555) and streams every decodable PDU over USB
// CDC, timestamped. It never transmits, so it cannot disturb a pairing.
//
// It answers the three questions host-side logs cannot:
//
//  1. Does the Puck's CONNECT_IND actually reach the air, and with which
//     bytes? (A mis-set radio length or AA would put a malformed PDU on air
//     that the pad silently drops -- invisible to the Puck's own logs.)
//  2. What does a known-good central (a phone) put in its CONNECT_IND? Pair
//     the pad with the phone while this runs and compare byte for byte.
//  3. What connection AA / CRCInit does the Puck's CONNECT_IND nominate? The
//     CIND decode prints them, so a follow-up listen on that AA (v2) -- or a
//     manual check -- can tell whether the pad answers at all. Live reply
//     capture is deferred: the pad's reply rides the connection AA within
//     ~1.25 ms, which needs ISR-level retuning to catch reliably.
//
// The radio config and the [hdr][len][payload] buffer parsing are copied from
// the Puck's hardware-validated scanner RX path
// (OpenPuck/src/libjoycon2/jc2_ll_nrf52.c: program_radio + start_scan_visit +
// handle_radio_scan_rx_end), so decoding matches that path byte for byte.
//
// Build / flash (second nRF52840, nice!nano / Feather):
//   arduino-cli compile -b adafruit:nrf52:feather52840 \
//     --build-property "build.extra_flags=-DNRF52840_XXAA {build.flags.usb}" \
//     --output-dir build/ble_sniffer ble_sniffer
//   ./gen_uf2.sh build/ble_sniffer/ble_sniffer.ino.hex \
//     build/ble_sniffer/ble_sniffer.ino.uf2
// then drag the .uf2 onto the board's bootloader volume. Open the CDC port at
// any baud (USB CDC ignores it). 'h' prints help, 'r' resets the counters.

#include <Arduino.h>
// Pulls in the TinyUSB stack so the USB-CDC `Serial` object and its methods
// link. Without this the core declares `Serial` but nothing defines it.
#include <Adafruit_TinyUSB.h>

// ---- sniff parameters -----------------------------------------------------
#define ADV_AA 0x8E89BED6u
#define ADV_CRCINIT 0x555555u
#define CH_FIRST 37u
#define CH_COUNT 3u
#define DWELL_US 12000u // listen this long per channel visit
#define CAMP_US 6000u // extra stay after an ADV_IND, to catch the CIND
#define RING_DEPTH 64u // power of two
#define PKT_MAX 40u // hdr + len + payload headroom (CIND needs 36)

typedef struct {
	uint32_t ts;
	int8_t rssi;
	uint8_t ch;
	uint8_t hdr;
	uint8_t len;
	uint8_t crc_ok;
	uint8_t payload[PKT_MAX - 2];
} sniff_pkt_t;

static sniff_pkt_t s_ring[RING_DEPTH];
static volatile uint32_t s_head;
static volatile uint32_t s_tail;
static volatile uint32_t s_crcerr;
static volatile uint32_t s_seen;
static volatile uint32_t s_cind_seen;

static uint8_t __attribute__((aligned(4))) s_rxbuf[260];

static uint8_t s_ch_idx; // 0..2 -> advertising channel 37/38/39
static uint32_t s_visit_end_us; // absolute us to leave this channel
static uint8_t s_camped; // this visit already extended once for an ADV

static uint32_t s_last_status_us;

// ---- forward declarations -------------------------------------------------
static void arm_rx(void);
static void begin_visit(void);
static void program_radio(uint32_t aa, uint32_t crc_init, uint8_t ch);
static inline uint32_t now_us(void);
static void hexbyte(uint8_t b);
static void print_pkt(const sniff_pkt_t *p);
static void decode_cind(const sniff_pkt_t *p);

// ---- time base ------------------------------------------------------------
// TIMER0 free-runs at 1 MHz (16 MHz / 2^4); CC[3] is captured on demand.
static inline uint32_t now_us(void)
{
	NRF_TIMER0->TASKS_CAPTURE[3] = 1;
	return NRF_TIMER0->CC[3];
}

static uint8_t ble_ch_freq(uint8_t ch)
{
	if (ch == 37u)
		return 2u;
	if (ch == 38u)
		return 26u;
	if (ch == 39u)
		return 80u;
	if (ch <= 10u)
		return (uint8_t)(4u + ch * 2u);
	return (uint8_t)(6u + ch * 2u);
}

// ---- radio ----------------------------------------------------------------
// Verbatim copy of the Puck's program_radio() 1 Mbit branch. S0LEN=1 /
// LFLEN=8 / BALEN=3 / MAXLEN=255 / WHITEEN / CRC-24 SKIPADDR; the received
// buffer lands as [hdr][len][payload...] exactly as the Puck's RX path reads
// it (s_rx_dma_buf[0], [1], &...[2]).
static void program_radio(uint32_t aa, uint32_t crc_init, uint8_t ch)
{
	NRF_RADIO->MODE = (RADIO_MODE_MODE_Ble_1Mbit << RADIO_MODE_MODE_Pos);
	NRF_RADIO->TXPOWER =
		(RADIO_TXPOWER_TXPOWER_Pos8dBm << RADIO_TXPOWER_TXPOWER_Pos);
	NRF_RADIO->MODECNF0 =
		(RADIO_MODECNF0_DTX_Center << RADIO_MODECNF0_DTX_Pos);
	NRF_RADIO->TIFS = 150u;
	NRF_RADIO->PCNF0 = (1UL << RADIO_PCNF0_S0LEN_Pos) |
			   (8UL << RADIO_PCNF0_LFLEN_Pos);
	NRF_RADIO->PCNF1 = (1UL << RADIO_PCNF1_WHITEEN_Pos) |
			   (3UL << RADIO_PCNF1_BALEN_Pos) |
			   (255UL << RADIO_PCNF1_MAXLEN_Pos);
	NRF_RADIO->BASE0 = aa << 8;
	NRF_RADIO->PREFIX0 = (aa >> 24) & 0xFFu;
	NRF_RADIO->TXADDRESS = 0u;
	NRF_RADIO->RXADDRESSES = 1u;
	NRF_RADIO->CRCCNF =
		(RADIO_CRCCNF_SKIPADDR_Skip << RADIO_CRCCNF_SKIPADDR_Pos) |
		(3UL << RADIO_CRCCNF_LEN_Pos);
	NRF_RADIO->CRCPOLY = 0x00065Bu;
	NRF_RADIO->CRCINIT = crc_init & 0xFFFFFFu;
	NRF_RADIO->FREQUENCY = ble_ch_freq(ch);
	NRF_RADIO->DATAWHITEIV = ch & 0x3Fu;
}

// Program + enable RX on the current channel, listening until s_visit_end_us.
// The caller must leave the radio disabled (END_DISABLE or an explicit
// disable); a defensive disable here covers the CRC-error / stray paths.
static void arm_rx(void)
{
	NRF_RADIO->EVENTS_DISABLED = 0;
	NRF_RADIO->TASKS_DISABLE = 1;
	{
		uint32_t g = 3000u;
		while (!NRF_RADIO->EVENTS_DISABLED && --g != 0u) {
		}
	}

	program_radio(ADV_AA, ADV_CRCINIT, (uint8_t)(CH_FIRST + s_ch_idx));
	NRF_RADIO->PACKETPTR = (uint32_t)s_rxbuf;
	s_rxbuf[0] = 0u;
	s_rxbuf[1] = 0u;
	NRF_RADIO->EVENTS_ADDRESS = 0;
	NRF_RADIO->EVENTS_END = 0;
	NRF_RADIO->EVENTS_READY = 0;
	NRF_RADIO->EVENTS_CRCERROR = 0;
	NRF_RADIO->SHORTS = RADIO_SHORTS_READY_START_Msk |
			    RADIO_SHORTS_END_DISABLE_Msk;
	NRF_RADIO->INTENCLR = 0xFFFFFFFFu;
	NRF_RADIO->INTENSET = RADIO_INTENSET_END_Msk |
			      RADIO_INTENSET_CRCERROR_Msk;

	NRF_TIMER0->EVENTS_COMPARE[1] = 0;
	NRF_TIMER0->CC[1] = s_visit_end_us;
	NRF_TIMER0->INTENSET = TIMER_INTENSET_COMPARE1_Msk;

	NRF_RADIO->TASKS_RXEN = 1;
}

static void begin_visit(void)
{
	s_visit_end_us = now_us() + DWELL_US;
	s_camped = 0;
	arm_rx();
}

// ---- ISRs ----------------------------------------------------------------
void RADIO_IRQHandler(void)
{
	if (NRF_RADIO->EVENTS_CRCERROR) {
		NRF_RADIO->EVENTS_CRCERROR = 0;
		s_crcerr++;
		// no END_DISABLE on a CRC miss: the radio stays in RX
	}
	if (!NRF_RADIO->EVENTS_END)
		return;
	NRF_RADIO->EVENTS_END = 0;

	uint32_t ts = now_us();
	int8_t rssi = (int8_t)NRF_RADIO->RSSISAMPLE;
	uint8_t ch = (uint8_t)(CH_FIRST + s_ch_idx);
	uint8_t hdr = s_rxbuf[0];
	uint8_t plen = s_rxbuf[1];
	uint8_t crc_ok = (uint8_t)((NRF_RADIO->CRCSTATUS & 1u) != 0u);

	s_seen++;

	if (crc_ok && plen <= (uint8_t)(PKT_MAX - 2u)) {
		uint32_t head = s_head;
		sniff_pkt_t *it = &s_ring[head & (RING_DEPTH - 1u)];

		it->ts = ts;
		it->rssi = rssi;
		it->ch = ch;
		it->hdr = hdr;
		it->len = plen;
		it->crc_ok = crc_ok;
		for (uint8_t i = 0; i < plen; i++)
			it->payload[i] = s_rxbuf[2u + i];
		__DMB();
		s_head = head + 1u;

		uint8_t ptype = (uint8_t)(hdr & 0x0Fu);

		// Count CONNECT_INDs; loop() decodes them (including the connection
		// AA they nominate) when it drains the ring.
		if (ptype == 0x05u && plen == 34u)
			s_cind_seen++;

		// An ADV_IND is what provokes a central's CONNECT_IND within
		// ~1 ms; extend this visit once so the CIND is not missed.
		if (ptype == 0x00u && !s_camped) {
			uint32_t nd = ts + CAMP_US;
			s_camped = 1;
			if ((int32_t)(nd - s_visit_end_us) > 0)
				s_visit_end_us = nd;
		}
	}

	// END_DISABLE turned the radio off; re-arm to keep listening on this
	// channel until the (possibly extended) visit deadline.
	arm_rx();
}

void TIMER0_IRQHandler(void)
{
	if (!NRF_TIMER0->EVENTS_COMPARE[1])
		return;
	NRF_TIMER0->EVENTS_COMPARE[1] = 0;

	// A packet handler may have pushed the deadline out; re-check so a
	// stale compare never drops us off a channel we are still camped on.
	if ((int32_t)(now_us() - s_visit_end_us) < 0)
		return;

	NRF_TIMER0->INTENCLR = TIMER_INTENCLR_COMPARE1_Msk;
	NRF_RADIO->TASKS_DISABLE = 1;
	{
		uint32_t g = 3000u;
		while (!NRF_RADIO->EVENTS_DISABLED && --g != 0u) {
		}
	}
	NRF_RADIO->EVENTS_DISABLED = 0;

	s_ch_idx = (uint8_t)((s_ch_idx + 1u) % CH_COUNT);
	begin_visit();
}

// ---- output helpers ------------------------------------------------------
static void hexbyte(uint8_t b)
{
	Serial.print((b >> 4) & 0xFu, HEX);
	Serial.print(b & 0xFu, HEX);
}

static void print_pkt(const sniff_pkt_t *p)
{
	Serial.print(F("S ts="));
	Serial.print(p->ts);
	Serial.print(F(" ch="));
	Serial.print(p->ch);
	Serial.print(F(" rssi="));
	Serial.print(p->rssi);
	Serial.print(F(" crc="));
	Serial.print(p->crc_ok);
	Serial.print(F(" ptype="));
	Serial.print(p->hdr & 0x0Fu);
	Serial.print(F(" len="));
	Serial.print(p->len);
	Serial.print(F(" txadd="));
	Serial.print((p->hdr >> 7) & 1u);
	Serial.print(F(" "));
	for (uint8_t i = 0; i < p->len; i++) {
		hexbyte(p->payload[i]);
		if (i + 1u < p->len)
			Serial.print(F(" "));
	}
	Serial.println();
}

// Dump a CONNECT_IND's fields, especially the connection AA/CRCInit the peer
// answers on, so a Puck CIND and a phone CIND can be compared byte for byte.
static void decode_cind(const sniff_pkt_t *p)
{
	const uint8_t *q = p->payload;
	uint32_t aa = (uint32_t)q[12] | ((uint32_t)q[13] << 8) |
		      ((uint32_t)q[14] << 16) | ((uint32_t)q[15] << 24);
	uint32_t crcinit = (uint32_t)q[16] | ((uint32_t)q[17] << 8) |
			   ((uint32_t)q[18] << 16);
	uint16_t interval = (uint16_t)(q[22] | ((uint16_t)q[23] << 8));
	uint16_t latency = (uint16_t)(q[24] | ((uint16_t)q[25] << 8));
	uint16_t timeout = (uint16_t)(q[26] | ((uint16_t)q[27] << 8));

	Serial.print(F("CIND ch="));
	Serial.print(p->ch);
	Serial.print(F(" ts="));
	Serial.print(p->ts);
	Serial.print(F(" rssi="));
	Serial.print(p->rssi);
	Serial.print(F(" aa="));
	for (int i = 3; i >= 0; i--)
		hexbyte((uint8_t)(aa >> (i * 8)));
	Serial.print(F(" crcinit="));
	hexbyte((uint8_t)(crcinit >> 16));
	hexbyte((uint8_t)(crcinit >> 8));
	hexbyte((uint8_t)crcinit);
	Serial.print(F(" inita="));
	for (uint8_t i = 0; i < 6; i++) {
		hexbyte(q[i]);
		if (i < 5u)
			Serial.print(F(":"));
	}
	Serial.print(F(" adva="));
	for (uint8_t i = 6; i < 12; i++) {
		hexbyte(q[i]);
		if (i < 11u)
			Serial.print(F(":"));
	}
	Serial.print(F(" winsize="));
	Serial.print(q[19]);
	Serial.print(F(" winoff="));
	Serial.print(q[20] | ((uint16_t)q[21] << 8));
	Serial.print(F(" interval="));
	Serial.print(interval);
	Serial.print(F("x1.25ms latency="));
	Serial.print(latency);
	Serial.print(F(" timeout="));
	Serial.print(timeout);
	Serial.print(F("x10ms hop="));
	Serial.print(q[33] & 0x1Fu);
	Serial.print(F(" chm="));
	for (uint8_t i = 28; i < 33; i++)
		hexbyte(q[i]);
	Serial.println();
}

// ---- commands ------------------------------------------------------------
static void handle_serial(void)
{
	while (Serial.available()) {
		char c = (char)Serial.read();
		if (c == 'h' || c == '?') {
			Serial.println(F(
				"--- ble_sniffer ---\n"
				"S    = packet: ts ch rssi crc ptype len txadd hex\n"
				"CIND = decoded CONNECT_IND (aa/crcinit/inita/adva/...)\n"
				"#    = periodic stats\n"
				"h    = this help\n"
				"r    = reset counters"));
		} else if (c == 'r') {
			s_head = s_tail;
			s_crcerr = 0;
			s_seen = 0;
			s_cind_seen = 0;
			Serial.println(F("# reset"));
		}
		// any other byte is ignored
	}
}

// ---- setup / loop --------------------------------------------------------
void setup()
{
	// Time base first so the CDC wait below is bounded by real time.
	NRF_TIMER0->TASKS_STOP = 1;
	NRF_TIMER0->TASKS_CLEAR = 1;
	NRF_TIMER0->MODE = TIMER_MODE_MODE_Timer << TIMER_MODE_MODE_Pos;
	NRF_TIMER0->BITMODE = TIMER_BITMODE_BITMODE_32Bit
			      << TIMER_BITMODE_BITMODE_Pos;
	NRF_TIMER0->PRESCALER = 4u;
	NRF_TIMER0->SHORTS = 0;
	NRF_TIMER0->INTENCLR = 0xFFFFFFFFu;
	NRF_TIMER0->EVENTS_COMPARE[1] = 0;
	NRF_TIMER0->TASKS_START = 1;

	// Radio + capture first: the sniffer should be listening from the moment
	// it boots, whether or not a terminal has attached yet (the ring simply
	// drops if no host is reading).
	NRF_RADIO->POWER = 1;
	NRF_RADIO->INTENCLR = 0xFFFFFFFFu;
	NRF_RADIO->SHORTS = 0;
	NRF_RADIO->TASKS_DISABLE = 1;
	{
		uint32_t g = 10000u;
		while (NRF_RADIO->STATE != 0u && --g != 0u) {
		}
	}

	NVIC_SetPriority(RADIO_IRQn, 0);
	NVIC_SetPriority(TIMER0_IRQn, 0);
	NVIC_ClearPendingIRQ(RADIO_IRQn);
	NVIC_ClearPendingIRQ(TIMER0_IRQn);
	NVIC_EnableIRQ(RADIO_IRQn);
	NVIC_EnableIRQ(TIMER0_IRQn);

	s_ch_idx = 0;
	s_head = 0;
	s_tail = 0;
	s_crcerr = 0;
	s_seen = 0;
	s_cind_seen = 0;
	s_last_status_us = now_us();
	begin_visit();

	Serial.begin(115200);
	{
		uint32_t t0 = now_us();
		while (!Serial && (uint32_t)(now_us() - t0) < 2000000u) {
		}
	}

	Serial.println();
	Serial.println(F("=== OpenPuck BLE adv-channel sniffer ==="));
	Serial.println(
		F("passive RX ch37/38/39 @ advertising AA; never transmits"));
	Serial.println(F("S=packet  CIND=decoded CONNECT_IND  #=stats"));
	Serial.println(F("'h' help, 'r' reset stats"));
}

void loop()
{
	handle_serial();

	// Drain the capture ring to CDC. If no host is attached, drop instead of
	// blocking on a full USB FIFO.
	if (!Serial) {
		s_tail = s_head;
	} else {
		while (s_tail != s_head) {
			sniff_pkt_t *p = &s_ring[s_tail & (RING_DEPTH - 1u)];
			print_pkt(p);
			if ((p->hdr & 0x0Fu) == 0x05u && p->len == 34u)
				decode_cind(p);
			s_tail++;
		}
	}

	uint32_t now = now_us();
	if ((uint32_t)(now - s_last_status_us) >= 1000000u) {
		s_last_status_us = now;
		Serial.print(F("# pkts="));
		Serial.print(s_seen);
		Serial.print(F(" cind="));
		Serial.print(s_cind_seen);
		Serial.print(F(" crcerr="));
		Serial.print(s_crcerr);
		Serial.print(F(" ch="));
		Serial.print((uint32_t)(CH_FIRST + s_ch_idx));
		Serial.println();
	}
}