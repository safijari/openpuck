// seriouspuck_link.cpp -- UART link to the SeriousPuck USB host bridge (see seriouspuck_link.h).
//
// UARTE1 is driven directly (no Arduino Uart/Serial2): the pins are fixed nRF GPIOs of the XIAO
// nRF52840 that are not in the Feather variant's pin map this build uses.
//
// Receive: EasyDMA writes into a 256-byte ring as two 128-byte halves (SHORTS ENDRX_STARTRX; the
// RXSTARTED interrupt points the next transfer at the other half, so it has 1.28 ms to run). TIMER1
// counts received bytes (RXDRDY -> PPI -> COUNT), so the loop knows how far the ring is filled
// without stopping the receiver and there is no interrupt per byte next to the RF timing.
// Transmit: a small queue of encoded frames sent one after another by EasyDMA, polled from loop().
// Only in the SeriousPuck XS build (make xs-nrf): needs the XIAO stack.
#if SERIOUSPUCK
#include "seriouspuck_link.h"

#include <Arduino.h>
#include <nrf.h>
#include <nrf_gpio.h>
#include <string.h>

// XIAO pads, pin to pin with the RP2040: D7 = P1.12 (TX) to GP1 (UART0 RX), D6 = P1.11 (RX) from
// GP0 (UART0 TX). SP_UART_D2D3 (make xs XS_UART=d2d3) uses D3 = P0.29 / D2 = P0.28 to GP29 / GP28.
#if SP_UART_D2D3
#define SP_UART_TX_PIN NRF_GPIO_PIN_MAP(0, 29)
#define SP_UART_RX_PIN NRF_GPIO_PIN_MAP(0, 28)
#else
#define SP_UART_TX_PIN NRF_GPIO_PIN_MAP(1, 12)
#define SP_UART_RX_PIN NRF_GPIO_PIN_MAP(1, 11)
#endif
// Free resources on this build: TIMER3/TIMER4 and PPI 13..16 belong to OpenPuck's RF code.
#ifndef SP_PPI_CHANNEL
#define SP_PPI_CHANNEL 5
#endif
#define SP_TIMER NRF_TIMER1

namespace sp = seriouspuck;

static constexpr uint32_t kRxRing = 256, kRxHalf = kRxRing / 2;
static constexpr int kTxSlots = 12;
static constexpr unsigned long kBridgeTimeoutMs = 3000;

static uint8_t s_rx[kRxRing] __attribute__((aligned(4)));
static volatile uint8_t s_rxNextHalf = 1;
static uint32_t s_rxRead = 0; // bytes consumed (free-running)
// count captured on the previous task, already in RAM
static uint32_t s_rxVisible = 0;

struct TxSlot {
	uint8_t len;
	uint8_t data[sp::kMaxEncodedFrame];
};
static TxSlot s_tx[kTxSlots];
static uint8_t s_txHead = 0, s_txCount = 0;
static bool s_txBusy = false;
static uint16_t s_txSeq = 0;

static sp::Decoder s_decoder;
static SpLinkHandler s_handler = nullptr;
static sp::HostStatus s_host{};
static sp::BuildStamp s_bridgeBuild{};
static unsigned long s_lastHeardMs = 0;
static bool s_heard = false;
static uint32_t s_overruns = 0;
static volatile uint32_t s_uartErrors = 0;
static volatile uint8_t s_errorSrc = 0;
static uint32_t s_rxBytes = 0;
static volatile bool s_rxRestart = false;
static unsigned long s_lastRestartMs = 0;
// A line held low (bridge unpowered, wire on GND) raises an error per character time, tens of
// thousands of interrupts a second next to the RF timing: the error interrupt stays off until the
// next restart, and restarts are spaced out.
static constexpr unsigned long kRestartGapMs = 50;

extern "C" void UARTE1_IRQHandler(void)
{
	if (NRF_UARTE1->EVENTS_RXSTARTED) {
		NRF_UARTE1->EVENTS_RXSTARTED = 0;
		// The transfer that just started latched RXD.PTR; aim the following one at the other half.
		NRF_UARTE1->RXD.PTR = (uint32_t)(s_rx + s_rxNextHalf * kRxHalf);
		s_rxNextHalf ^= 1;
	}
	if (NRF_UARTE1->EVENTS_ERROR) {
		NRF_UARTE1->EVENTS_ERROR = 0;
		const uint32_t src = NRF_UARTE1->ERRORSRC;
		NRF_UARTE1->ERRORSRC = src; // write-1-to-clear
		s_errorSrc |= (uint8_t)src;
		s_uartErrors++;
		NRF_UARTE1->INTENCLR = UARTE_INTENCLR_ERROR_Msk;
		// A framing error (the RP2040 booting, a loose wire) may end a DMA transfer early, which
		// would shift the ring against the byte counter: restart reception from a clean state.
		s_rxRestart = true;
	}
}

static uint32_t rxCount()
{
	SP_TIMER->TASKS_CAPTURE[0] = 1;
	return SP_TIMER->CC[0];
}

static void rxStart()
{
	NRF_UARTE1->EVENTS_RXSTARTED = 0;
	NRF_UARTE1->EVENTS_ENDRX = 0;
	NRF_UARTE1->EVENTS_RXTO = 0;
	NRF_UARTE1->SHORTS = UARTE_SHORTS_ENDRX_STARTRX_Msk;
	NRF_UARTE1->RXD.PTR = (uint32_t)s_rx;
	NRF_UARTE1->RXD.MAXCNT = kRxHalf;
	s_rxNextHalf = 1;
	SP_TIMER->TASKS_CLEAR = 1;
	s_rxRead = s_rxVisible = 0;
	s_decoder.reset();
	NRF_UARTE1->TASKS_STARTRX = 1;
}

static void rxRestart()
{
	NRF_UARTE1->SHORTS = 0;
	NRF_UARTE1->EVENTS_RXTO = 0;
	NRF_UARTE1->TASKS_STOPRX = 1;
	const uint32_t t0 = micros();
	while (!NRF_UARTE1->EVENTS_RXTO && micros() - t0 < 200) {
	}
	s_rxRestart = false;
	rxStart();
}

static void uartBegin()
{
	NRF_UARTE1->ENABLE = UARTE_ENABLE_ENABLE_Disabled;
	nrf_gpio_pin_set(SP_UART_TX_PIN);
	nrf_gpio_cfg_output(SP_UART_TX_PIN);
	nrf_gpio_cfg_input(SP_UART_RX_PIN, NRF_GPIO_PIN_PULLUP);
	NRF_UARTE1->PSEL.TXD = SP_UART_TX_PIN;
	NRF_UARTE1->PSEL.RXD = SP_UART_RX_PIN;
	NRF_UARTE1->PSEL.RTS = 0xFFFFFFFFu;
	NRF_UARTE1->PSEL.CTS = 0xFFFFFFFFu;
	NRF_UARTE1->BAUDRATE = UARTE_BAUDRATE_BAUDRATE_Baud1M;
	NRF_UARTE1->CONFIG = 0; // 8N1, no flow control

	// byte counter
	SP_TIMER->TASKS_STOP = 1;
	SP_TIMER->MODE = TIMER_MODE_MODE_LowPowerCounter << TIMER_MODE_MODE_Pos;
	SP_TIMER->BITMODE = TIMER_BITMODE_BITMODE_32Bit
			    << TIMER_BITMODE_BITMODE_Pos;
	SP_TIMER->TASKS_CLEAR = 1;
	SP_TIMER->TASKS_START = 1;
	NRF_PPI->CH[SP_PPI_CHANNEL].EEP = (uint32_t)&NRF_UARTE1->EVENTS_RXDRDY;
	NRF_PPI->CH[SP_PPI_CHANNEL].TEP = (uint32_t)&SP_TIMER->TASKS_COUNT;
	NRF_PPI->CHENSET = 1u << SP_PPI_CHANNEL;

	NRF_UARTE1->INTENCLR = 0xFFFFFFFFu;
	NRF_UARTE1->EVENTS_ENDTX = 0;
	NRF_UARTE1->EVENTS_ERROR = 0;
	NRF_UARTE1->INTENSET = UARTE_INTENSET_RXSTARTED_Msk |
			       UARTE_INTENSET_ERROR_Msk;
	NVIC_SetPriority(UARTE1_IRQn, 6); // below the RF and USB interrupts
	NVIC_ClearPendingIRQ(UARTE1_IRQn);
	NVIC_EnableIRQ(UARTE1_IRQn);
	NRF_UARTE1->ENABLE = UARTE_ENABLE_ENABLE_Enabled;
	rxStart();
}

static void txPump()
{
	if (s_txBusy) {
		if (!NRF_UARTE1->EVENTS_ENDTX)
			return;
		NRF_UARTE1->EVENTS_ENDTX = 0;
		s_txBusy = false;
		s_txHead = (s_txHead + 1) % kTxSlots;
		s_txCount--;
	}
	if (s_txCount == 0)
		return;
	const TxSlot &slot = s_tx[s_txHead];
	NRF_UARTE1->TXD.PTR = (uint32_t)slot.data;
	NRF_UARTE1->TXD.MAXCNT = slot.len;
	NRF_UARTE1->EVENTS_ENDTX = 0;
	NRF_UARTE1->TASKS_STARTTX = 1;
	s_txBusy = true;
}

static void handle(const sp::Packet &p)
{
	s_lastHeardMs = millis();
	s_heard = true;
	if (p.type == sp::MessageType::HostStatus)
		s_host = p.host;
	else if (p.type == sp::MessageType::BridgeBuild)
		s_bridgeBuild = p.build;
	if (s_handler)
		s_handler(p);
}

static void rxPump()
{
	if (s_rxRestart) {
		if (millis() - s_lastRestartMs >= kRestartGapMs) {
			s_lastRestartMs = millis();
			rxRestart();
			NRF_UARTE1->EVENTS_ERROR = 0;
			NRF_UARTE1->INTENSET = UARTE_INTENSET_ERROR_Msk;
		}
		return;
	}
	// Bytes counted on the previous call are certainly in RAM by now (RXDRDY can come just before
	// the DMA write); this costs one loop iteration of latency.
	const uint32_t visible = s_rxVisible;
	s_rxVisible = rxCount();
	if (visible - s_rxRead > kRxRing) {
		// The loop stalled for a whole ring: drop what was overwritten and start a fresh frame.
		s_overruns++;
		s_rxRead = visible;
		s_decoder.reset();
	}
	sp::Packet p;
	while (s_rxRead != visible) {
		const uint8_t byte = s_rx[s_rxRead % kRxRing];
		s_rxRead++;
		s_rxBytes++;
		if (s_decoder.push(byte, p))
			handle(p);
	}
	if (s_heard && millis() - s_lastHeardMs > kBridgeTimeoutMs) {
		s_heard = false;
		s_host = sp::HostStatus{};
		s_bridgeBuild = sp::BuildStamp{};
	}
}

static uint8_t s_probe = 0;

static bool rxLevel(nrf_gpio_pin_pull_t pull)
{
	nrf_gpio_cfg_input(SP_UART_RX_PIN, pull);
	delayMicroseconds(300);
	return nrf_gpio_pin_read(SP_UART_RX_PIN);
}

// Reads the RX wire with the UART off: once against a pull-down, once against a pull-up, once
// with TX driven low. Tells a wire held low (short to GND, bridge unpowered) from an open one and
// from a TX-RX short, without a meter.
static void probePins()
{
	nrf_gpio_pin_set(SP_UART_TX_PIN);
	nrf_gpio_cfg_output(SP_UART_TX_PIN);
	uint8_t r = SP_PROBE_DONE;
	if (rxLevel(NRF_GPIO_PIN_PULLDOWN))
		r |= SP_PROBE_HIGH_PULLDOWN;
	if (rxLevel(NRF_GPIO_PIN_PULLUP))
		r |= SP_PROBE_HIGH_PULLUP;
	nrf_gpio_pin_clear(SP_UART_TX_PIN);
	if (rxLevel(NRF_GPIO_PIN_PULLUP))
		r |= SP_PROBE_HIGH_TX_LOW;
	nrf_gpio_pin_set(SP_UART_TX_PIN);
	s_probe = r;
}

void spLinkProbe()
{
	const uint32_t t0 = micros();
	while (s_txBusy && !NRF_UARTE1->EVENTS_ENDTX && micros() - t0 < 2000) {
	}
	NRF_UARTE1->SHORTS = 0;
	NRF_UARTE1->EVENTS_RXTO = 0;
	NRF_UARTE1->TASKS_STOPRX = 1;
	const uint32_t t1 = micros();
	while (!NRF_UARTE1->EVENTS_RXTO && micros() - t1 < 200) {
	}
	NRF_UARTE1->ENABLE = UARTE_ENABLE_ENABLE_Disabled;
	probePins();
	if (s_txBusy) {
		s_txBusy = false;
		s_txHead = (s_txHead + 1) % kTxSlots;
		s_txCount--;
	}
	s_rxRestart = false;
	uartBegin();
}

uint8_t spLinkProbeResult()
{
	return s_probe;
}

void spLinkBegin()
{
	probePins();
	uartBegin();
	spLinkSendCommand(sp::BridgeCommand::Hello);
}

void spLinkTask()
{
	rxPump();
	txPump();
}

void spLinkSetHandler(SpLinkHandler handler)
{
	s_handler = handler;
}

bool spLinkSend(sp::Packet &p)
{
	txPump();
	if (s_txCount == kTxSlots)
		return false;
	TxSlot &slot = s_tx[(s_txHead + s_txCount) % kTxSlots];
	p.sequence = s_txSeq;
	const size_t n = sp::encode(p, slot.data, sizeof(slot.data));
	if (n == 0)
		return false;
	slot.len = (uint8_t)n;
	s_txSeq++;
	s_txCount++;
	txPump();
	return true;
}

bool spLinkSendCommand(sp::BridgeCommand command)
{
	sp::Packet p;
	p.type = sp::MessageType::Command;
	p.command = command;
	return spLinkSend(p);
}

const sp::HostStatus &spLinkHostStatus()
{
	return s_host;
}

const sp::BuildStamp &spLinkBridgeBuild()
{
	return s_bridgeBuild;
}

bool spLinkBridgeAlive()
{
	return s_heard;
}

uint32_t spLinkBadFrames()
{
	return s_decoder.bad_frames() + s_decoder.lost_frames() + s_overruns;
}

SpLinkStats spLinkStats()
{
	SpLinkStats s;
	s.rxBytes = s_rxBytes;
	s.uartErrors = s_uartErrors;
	s.errorSrc = s_errorSrc;
	s.badFrames = s_decoder.bad_frames();
	s.lostFrames = s_decoder.lost_frames();
	s.ringOverruns = s_overruns;
	return s;
}

#endif // SERIOUSPUCK
