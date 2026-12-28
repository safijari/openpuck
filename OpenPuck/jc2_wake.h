// jc2_wake.h -- BLE console wake for the USB Switch modes (MODE_SW_PRO).
//
// A sleeping Switch 2 ignores the USB link a Pro Controller presentation rides
// on; it only answers a BLE advert from a controller it already REGISTERED
// (pair-raught's wake macro: advert with the wake byte 0x81 + the console's MAC
// in the reconnect field -> console connects at 5 ms -> encrypts from the stored
// bond -> the puck presses HOME + B to clear the lock screen -> hangs up).
// This module borrows NRF_RADIO from the ESB link for such an excursion using
// the vendored libjoycon2 stack in Joy-Con 2 (R) guise: the same bond file
// (/jc2_bonds.bin) and the same one-time Change Grip/Order registration as
// Joy-Con 2 mode, so either mode's registration arms the other.
//
// Ownership: while an excursion runs, jc2WakeRadioOwned() is true and the mode's
// pollRadioCoex() keeps loop() off rfDiagTask()/rfLinkTask() -- the Steam
// Controller goes silent for the few seconds the radio is with BLE, then
// re-acquires on its own (same trade pair-raught makes).
#pragma once
#include <stdbool.h>
#include <stdint.h>

// QAM (3-dot) hold that fires a wake. Short presses stay the mapped QAM
// function (Capture by default); only this deliberate hold wakes.
#define JC2_WAKE_HOLD_MS 500u
// Come home when the console never answered (flat battery / out of range):
// RF is dead while BLE owns the radio, so an open-ended wait strands the
// controller. pair-raught's default.
#define JC2_WAKE_GIVEUP_MS 15000u
// Same, for a registration excursion: a human has to work the console UI.
#define JC2_WAKE_REG_GIVEUP_MS 120000u

// Unlock sequence, in ms since the console opened the report stream --
// pair-raught's v7 timings (tuned on hardware) re-expressed from 30 ms report
// counts: HOME briefly, wait out the lock screen (~3 s -- pressing before it is
// up registers nothing), then B x4 at human speed, settle, hang up. One button
// each, pressed repeatedly: the lock screen wants the same button, not a mash.
#define JC2_WAKE_HOME_MS 240u
#define JC2_WAKE_DELAY_MS 3030u
#define JC2_WAKE_DOWN_MS 120u
#define JC2_WAKE_UP_MS 150u
#define JC2_WAKE_PRESSES 4u
#define JC2_WAKE_SETTLE_MS 450u
#define JC2_WAKE_UNLOCK_DONE_MS                                   \
	(JC2_WAKE_DELAY_MS +                                      \
	 JC2_WAKE_PRESSES * (JC2_WAKE_DOWN_MS + JC2_WAKE_UP_MS) + \
	 JC2_WAKE_SETTLE_MS)

// Excursion state (blob p[198] / serial status; the panel labels these).
typedef enum {
	JC2_WAKE_IDLE = 0, // BLE off; rf_link owns the radio
	JC2_WAKE_ADVERTISING = 1, // wake advert on air, waiting for the console
	JC2_WAKE_UNLOCK = 2, // console connected + streaming; HOME/B sequence
	JC2_WAKE_REGISTER = 3, // pairing advert for Change Grip/Order
	JC2_WAKE_TEARDOWN =
		4, // link dropped; bond flush; radio about to return
	// Not an excursion state: Joy-Con 2 mode has no excursion -- its BLE link
	// is already primary -- so a QAM-hold there just arms the wake byte in
	// its own reconnect advert. The blob reports this while armed.
	JC2_WAKE_ARMED = 5,
} Jc2WakeState;

// Tick the FSM. Call from the mode's pollRadioCoex() every loop(); owns the
// radio (via the libjoycon2 LL) only while an excursion is active.
void jc2WakePoll(uint32_t now_ms);
// True while an excursion owns NRF_RADIO: loop() must skip the ESB tasks.
bool jc2WakeRadioOwned();
Jc2WakeState jc2WakeState();
// True once a console is registered (bond: console address + right-side LTK).
// Plain RAM read -- safe from the WebUSB status blob's task context.
bool jc2WakeRegistered();

// Start a wake excursion (QAM hold / panel / serial). No-ops when disabled,
// already running, not in a wake-capable mode, or no console is registered.
void jc2WakeRequest(uint32_t now_ms);
// Start a registration excursion: fresh (bond-clearing) pairing advert + the
// library's automatic SL+SR grip pulse for the console's Change Grip/Order.
// Wipes any stored bond, so the console must actually complete registration.
void jc2WakeRegisterStart(uint32_t now_ms);

// Serial console: JC2WAKE_STATUS / JC2WAKE_REG / JC2WAKE_NOW / JC2WAKE_EN <0|1>.
bool jc2WakeHandleConsoleCmd(const char *line);

// Console-side button mask for elapsed ms since the stream opened (pure; host-
// tested). JC2_BTN_HOME held, then JC2_BTN_B pulsed JC2_WAKE_PRESSES times.
uint32_t jc2WakeUnlockButtons(uint32_t t_ms);

#ifdef OPK_HOST_TEST
#include "src/libjoycon2/jc2_types.h"
// Host-test hooks: seed the in-memory bond store the module falls back to when
// OPK_HOST_TEST is defined (on target it is /jc2_bonds.bin via LittleFS), and
// reset all module state (store, LL loopback, FSM) between tests.
void jc2WakeTestSeedBond(const jc2_bond_t *bond);
void jc2WakeTestReset(void);
#endif