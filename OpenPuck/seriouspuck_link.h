// seriouspuck_link.h -- UART link between OpenPuck (XIAO nRF52840) and the SeriousPuck USB host
// bridge (XIAO RP2040). See SeriousPuck/README.md.
//
// 1 Mbaud, frames of seriouspuck/protocol.hpp. The RP2040 sends what is plugged into its USB host
// port (Xbox controller GIP packets, HostStatus); the nRF sends GIP packets for
// the controller (console authentication) and BridgeCommands.
#pragma once
#include "src/seriouspuck/protocol.hpp"

// Called from loop() for every valid frame received from the bridge.
typedef void (*SpLinkHandler)(const seriouspuck::Packet &packet);

void spLinkBegin();
// Every loop(): receives frames (calls the handler) and keeps the transmit queue going.
void spLinkTask();
void spLinkSetHandler(SpLinkHandler handler);

// Queues a frame for the bridge (the sequence number is filled in). False when the queue is full.
bool spLinkSend(seriouspuck::Packet &packet);
bool spLinkSendCommand(seriouspuck::BridgeCommand command);

// Last HostStatus from the bridge, and whether the bridge was heard from in the last 3 s.
const seriouspuck::HostStatus &spLinkHostStatus();
bool spLinkBridgeAlive();
// The image the bridge runs; id 0 from one that does not say.
const seriouspuck::BuildStamp &spLinkBridgeBuild();
// Frames lost or rejected on the receive side (diagnostics).
uint32_t spLinkBadFrames();

struct SpLinkStats {
	uint32_t rxBytes;
	// ERROR events; errorSrc ORs their ERRORSRC bits: 1 overrun, 2 parity, 4 framing, 8 break.
	// A steady stream of break errors means RX is held low: the RP2040 is unpowered or TX/RX
	// are not crossed.
	uint32_t uartErrors;
	uint8_t errorSrc;
	uint32_t badFrames, lostFrames, ringOverruns;
};
SpLinkStats spLinkStats();

// Electrical check of the RX wire (UART stopped for about a millisecond); also run at start-up.
enum {
	SP_PROBE_HIGH_PULLDOWN =
		1, // something drives the wire high: the bridge's TX
	SP_PROBE_HIGH_PULLUP = 2,
	SP_PROBE_HIGH_TX_LOW =
		4, // still high with our TX low: not shorted to our TX
	SP_PROBE_DONE = 8,
};
void spLinkProbe();
uint8_t spLinkProbeResult();
