// mode_xbone.h -- SeriousPuck: wired Xbox One / Series controller (GIP) for the Xbox console.
// SeriousPuck XS build only (make xs-nrf); see SeriousPuck/README.md.
//
// The console's authentication is answered by a real Xbox controller on the RP2040 USB host
// bridge (seriouspuck_link). Input = Steam Controller (with gyro aim) + the real controller,
// combined.
#pragma once
#include <stdint.h>

#include "controllers.h"

extern "C" {
#include "device/usbd_pvt.h"
}

class XboneController : public IController {
    public:
	void begin() override;
	void onReport45(int slot, const uint8_t *rep, bool fresh,
			uint8_t bodyTlen) override;
	void task() override;
	void usbIdentity() override;
};
extern XboneController g_xboneCtl;

enum {
	XB_AUTH_NO_BRIDGE = 0,
	XB_AUTH_NO_PAD, // bridge up, no started Xbox controller on it
	XB_AUTH_PAD_READY, // controller ready, console has not finished auth
	XB_AUTH_DONE,
};
// Also shown on the XIAO RGB LED: red blink, red, blue, green.
uint8_t xboneAuthState();

// What the console makes of the USB side, for the panel.
struct XboneUsbStatus {
	// bit 0 configured, 1 suspended, 2 controller interface open,
	// 3 reconnected after standby, 4 reconnected after stalled auth,
	// 5 reconnected because a woken console did not answer
	uint8_t flags;
	uint16_t consolePackets;
};
XboneUsbStatus xboneUsbStatus();

// Whether mode 15's "while LT held" gyro gate is open for this input, for the panel's gyro tester.
struct PuckInput;
bool xboneAimHeld(const PuckInput &in);
// Same for the button reserved for the gyro.
bool xboneGyroButtonHeld(const PuckInput &in);

const usbd_class_driver_t *xboneClassDriver(void);
// Microsoft OS 1.0 descriptors (Windows loads its GIP driver from them; the console ignores them).
bool xboneVendorControlXfer(uint8_t rhport, uint8_t stage,
			    const tusb_control_request_t *request);
const uint16_t *xboneStringDescriptor(uint8_t index);
