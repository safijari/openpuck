// puck_hid.h -- the Steam Controller puck personality (MODE_STEAM + MODE_LIZARD).
//
// This is the controller that wears Valve's Proteus puck identity (28DE:1304) and exposes the four puck HID slot interfaces
// (interface N owns bond slot N). It implements:
//   - the puck feature COMMAND CHANNEL (handleSet/handleGet): reports 0x83/0xAE/0xB4/0xAD/0xA2/0xA3 the host
//     uses to read attributes/serials and read/write/clear bond slots, plus the host->controller haptic relay
//     ride-along on OUTPUT reports 0x80-0x86 and feature passthrough (report 0x01).
//   - the seamless LIZARD decision: when Steam is driving the gamepad (recent OUTPUT/heartbeat) we forward the
//     gamepad report 0x45; when Steam is closed we present keyboard+mouse on the SAME interface. MODE_LIZARD
//     forces lizard always. lizardActive() is the single source of truth, shared with the haptic gate so we
//     never relay haptics while presenting lizard (Steam isn't reading 0x45 back -> would buzz-loop).
//   - the USB connection-state presentation (reports 0x79 / 0x7B) Steam reads to mark the controller connected.
#pragma once
#include "controllers.h"
#include <stdint.h>

// Forward report 0x45 only when the seq advanced (dedupe like the real puck); sending stale
// repeats makes Steam's trackpad smoothing stair-step. (WebUSB field 14)
extern uint8_t g_fwdNewOnly;
// Content dedup: forward a 0x45/0x42 report only when its body EXCLUDING the free-running counter byte
// changed, so the delivered rate tracks the controller's real distinct-report rate (not the poll rate).
// On by default; console "CD" toggles for A/B. (see puck_hid.cpp for the why)
extern uint8_t g_fwdContentDedup;

// True while we are presenting the desktop keyboard/mouse instead of forwarding the gamepad to Steam
// (MODE_LIZARD always, or MODE_STEAM once Steam's heartbeat has stopped). Exposed so the haptic layer can
// tell "lizard is active" without duplicating the heartbeat logic -- the lizard-suppression keepalive must
// NOT run while lizard is active, or it disables the controller's autonomous touchpad haptic ticks.
bool puckLizardActive();

// Feature-command capture (diagnostic): when g_cmdCapture is on, Steam's USB feature SET/GET commands are
// logged to serial (# FC lines) from loop context and the high-rate I45 input stream is suppressed, so the
// connect handshake is readable. puckCmdLogDrain() must be called once per loop(). Console "FC" toggles it.
extern bool g_cmdCapture;
void puckCmdLogDrain(void);

// Note that a controller power-off (0x9F "off!") was just relayed to `slot` (or ALL used slots for the 0xFF
// broadcast). The puck then presents that slot as cleanly DISCONNECTED to Steam and HOLDS it there through the
// controller's messy shutdown -- a real controller keeps streaming F1 for up to ~1s after the off command, and
// without this the puck faithfully reports "still connected" -> conn bounces -> Steam sees a phantom reconnect
// (the "reappears for a split second") and re-runs its connect config, or never sees a clean disconnect and
// leaves the controller in its list. Called from hapticSendShutdown() so every power-off path is covered.
void puckNotePowerOff(uint8_t slot);

// How long a controller Steam already sees as connected may go silent before
// the puck reports it disconnected (0x79). Persisted as ms/100; WebUSB field 79.
// The minimum is the 300 ms link-up window, i.e. no hold at all.
#define DISC_HOLD_MIN_MS 300u
#define DISC_HOLD_MAX_MS 3000u
#define DISC_HOLD_DEFAULT_MS 1500u
extern uint16_t g_discHoldMs;

class SteamPuckController : public IController {
    public:
	void begin() override;
	void onReport45(int slot, const uint8_t *rep, bool fresh,
			uint8_t bodyTlen) override;
	void onAuxReport(int slot, uint8_t rid, const uint8_t *data, uint8_t n)
		override; // forward controller 0x43/0x44 status to Steam
	void task() override;

	void wakeEvent() override;
	bool isPuck() const override
	{
		return true;
	}
};
extern SteamPuckController g_steamPuck;
