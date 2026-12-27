// mode_xbox_series.h -- wired Xbox Series X|S controller (045E:0B12) over GIP
// (MS-GIPUSB), for PCs. One selected RF bond supplies input. See
// docs/XBOX_SERIES.md.
#pragma once
#include "controllers.h"

class XboxSeriesController : public IController {
    public:
	void begin() override;
	void usbIdentity() override;
	void onReport45(int slot, const uint8_t *rep, bool fresh,
			uint8_t bodyTlen) override;
	void task() override;
};

extern XboxSeriesController g_xboxSeriesCtl;

// Boot guard (gip_guard.h): call right after loadCfg(). May move this boot to
// MODE_STEAM.
void xboxSeriesBootGuard();

// Last check before USBDevice.attach(): any descriptor set but the genuine
// one is never shown to a host. Saves MODE_STEAM and reboots on a mismatch.
void xboxSeriesCheckBeforeAttach();
