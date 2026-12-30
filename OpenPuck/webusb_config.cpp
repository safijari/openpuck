#include "webusb_config.h"
#include "board_config.h"
#include "config.h"
#include "bonds.h"
#include "rf_link.h"
#include "radio.h"
#include "haptics.h"
#include "puck_hid.h"
#include "triton.h" // g_in raw IMU (diagnostic readout)
#include "lizard_map.h"
#include "build_info.h"
#include "fault_diag.h"
#include "fw_update.h"
#include "mode_joycon2_ble.h"
#include "jc2_wake.h"
#include "ble_console.h"
#include "usb_tx.h"
#include "usb_mount.h" // modeSwitchReboot()
#include "xinput_auth.h"
#if SERIOUSPUCK
#include "seriouspuck_link.h"
#include "mode_xbone.h"
#include "xs_config.h"
#include "xs_log.h"
#endif
#include <Arduino.h>
#include <string.h>

Adafruit_USBD_WebUSB usb_web;

// Vendor-type control requests and the vendor interface's class requests both land on one global TinyUSB
// callback, which the Adafruit core defines for WebUSB. Linker wrapping (-Wl,--wrap, set in the Makefile)
// gives MODE_XBOX_OG first refusal on the XID requests without copying that router; whatever it declines, and
// every other mode, must still reach __real_ -- that answers WebUSB's 0x22, whose connected flag gates
// the panel sends.
bool xboxOgVendorControlXfer(uint8_t rhport, uint8_t stage,
			     const tusb_control_request_t *request);
#if SERIOUSPUCK
bool xboneVendorControlXfer(uint8_t rhport, uint8_t stage,
			    const tusb_control_request_t *request);
#endif
extern "C" bool
__real_tud_vendor_control_xfer_cb(uint8_t rhport, uint8_t stage,
				  const tusb_control_request_t *request);
extern "C" bool
__wrap_tud_vendor_control_xfer_cb(uint8_t rhport, uint8_t stage,
				  const tusb_control_request_t *request)
{
	if (g_usbMode == MODE_XBOX)
		return xinputAuthControl(rhport, stage, request);
	if (g_usbMode == MODE_XBOX_OG &&
	    xboxOgVendorControlXfer(rhport, stage, request))
		return true;
#if SERIOUSPUCK
	if (g_usbMode == MODE_XBONE)
		return xboneVendorControlXfer(rhport, stage, request);
#endif
	return __real_tud_vendor_control_xfer_cb(rhport, stage, request);
}

// Panel-blob send is deferred to the usbd task: webusbPoll() (loop) just sets this, and webusbSofDrain()
// (registered with usb_tx, runs from tud_sof_cb on the usbd task) does the actual write+flush. usb_web.flush()
// goes through the same blocking osd_queue_send path as HID sends, so doing it from loop() could stall the
// loop and trip the watchdog under load -- with the panel open during heavy use that was a live risk.
static volatile bool g_blobRequest = false;
// Bond export ("clone" backup): a 0x09 panel command asks for a one-shot dump of all four bond slots so the
// browser can save them to a file and restore them onto a second puck. Like the status blob, the actual send
// is deferred to the usbd task (webusbSofDrain) so usb_web.write()/flush() never block loop().
static volatile bool g_bondExportRequest = false;
// Firmware-update ack ([0xAB][5][status][nextOff u32 LE]). Like the blob it is written from the usbd task
// (webusbSofDrain), but unlike the blob it is NEVER dropped -- the panel's transfer flow-control is strict
// ping-pong on these acks, so an unsent ack just stays pending until the FIFO has room (the panel is
// actively draining the IN pipe during an update, so that is at most a few SOFs).
static volatile bool g_fwupAckPend = false;
static volatile uint8_t g_fwupAckStatus = 0;
static volatile uint32_t g_fwupAckOff = 0;
static void fwupAckPost(uint8_t status)
{
	g_fwupAckStatus = status;
	g_fwupAckOff = fwupNextOff();
	g_fwupAckPend = true;
}

static bool boardCommand(uint8_t op)
{
#if !OPK_HAS_ADAFRUIT_DFU
	// The factory Open DFU bootloader uses a different settings page.
	// 0x25 (full board wipe) is rejected for the same reason AND because its recovery story doesn't exist
	// here: it erases the app expecting the resident UF2 bootloader to come up as a drag-and-drop drive,
	// and its bootloader-settings page (0xFF000) lands inside this board's factory bootloader region.
	if (op == 0x0B || op == 0x0C || op == 0x25) {
		g_blobRequest = true;
		return true;
	}
	if (op >= 0x20 && op <= 0x24) {
		fwupAckPost(FWUP_ERR_STATE);
		return true;
	}
#endif
	return false;
}

// blob payload = [ver=10][mode][mDiv][mFric][qamMap(active)][abSwap(active)][back0..3(active)][connSlot(0xFF=none)][linkUp]
//                [f1ps_lo][f1ps_hi][pollU100][newps_lo][newps_hi][e7b][relayOp][relaySub][fwdNewOnly]
//                [qos][persistMode][chordBtn B][chordBtn X][chordBtn Y][pollsps_lo][pollsps_hi]
//                [loopPeriod_lo][loopPeriod_hi][loopWorstIdx][loopWorstUs_lo][loopWorstUs_hi]
//                [pollPeriod_lo][pollPeriod_hi][logEnabled][battery%][rssi|dBm|]
//                [gitDirty][buildId 12B ASCII, NUL-padded][rsvd x3: ex rumbleScale/swProRate/swGyroScale10][raw accel ax ay az 3x s16 LE]
//                [bondedCount][slot0_up][slot0_batt][slot0_rssi]...[slot3_up][slot3_batt][slot3_rssi]
//                [v10/v17: per-type cfg, 4x9B: ET_XBOX/SWITCH/DS4/DS5 each {back0..3, qam, abSwap, padHaptics, ledBright, rumble}]
//                [v11: resetReason(RR_* code)][resetReas raw u32 LE][rxWin/10 us][hapticBlockOn][hapticBlock s]
// p[6]/p[7]/p[8..11] mirror the ACTIVE type (legacy display). v11 extends to 113 bytes (115 total incl header);
// browser reads with transferIn(128) to span the two USB-FS packets.
//                [diag: crc/s][noRx/s][rfStallRecover count]
//                [v12: relayps(lo,hi)][clkLfSrc][clkHfSrc][usPerMs(lo,hi)][hangStage][curStage][stallMs/40][ringFault(lo,hi)][hangPC u32][hangLR u32][usbdStackFree(lo,hi)][loopStackFree(lo,hi)]
//                [v13: per-slot link stats, 4x9B from p[145]: {pollsps u16, f1ps u16, newps u16, crc/s u8,
//                 noRx/s u8, relay/s u8} -- each controller's own rates (the v4 aggregates are their sums)]
//                [v14/v17: p[181] legacy relay field, now Steam Machine emulation toggle (0xEE=on)]
//                [v18: p[182..185] chordDpad left/up/right/down (back4+D-pad mode assignments)]
//                [v19: p[186] swGyroLegacy (Switch Pro gyro mapping: 0 = corrected, 1 = legacy/pre-#189)]
//                [v20: p[187..194] per-type trackpad->stick map, 4x2B {left pad, right pad} (PS_OFF/LEFT/RIGHT)]
//                [v21: p[53] rumble strength as PERCENT/2 (field 22, revived); p[195] rumble style
//                 (field 39, RUMBLE_STYLE_* in haptics.h)]
//                [v22: p[196] RF recovery status/journal transport capability marker (0x52)]
//                [v24: p[197] Switch BLE console-wake registered flag (jc2_wake); p[198] wake excursion
//                 state (Jc2WakeState: 0 idle, 1 advertising, 2 unlocking, 3 registering, 4 teardown);
//                 p[199] wake enable (g_swWakeEn)]
//                [v25: p[200] BLE config console flags (BLECON_ST_*); p[201] its connection interval, ms]
//                [XS build: p[202] SeriousPuck XS capability marker (0x58): opcodes 0x26..0x29, 0xAE, 0xAF]
#if SERIOUSPUCK
#define WB_PAYLEN 201
#else
#define WB_PAYLEN 200
#endif
// The blob send is drop-on-full (never blocks loop), so the vendor TX FIFO MUST be able to hold a whole blob
// -- otherwise tud_vendor_write_available() never reaches the frame size and EVERY frame is dropped (blank
// panel / stale mappings). The Makefile sets -DCFG_TUD_VENDOR_TX_BUFSIZE=256; guard it here so a build without
// that flag (or a future blob that outgrows the FIFO) fails loudly instead of shipping a dead panel.
static_assert(CFG_TUD_VENDOR_TX_BUFSIZE >= 2 + WB_PAYLEN,
	      "CFG_TUD_VENDOR_TX_BUFSIZE too small to hold a WebUSB blob in one "
	      "write -- build via `make build` (sets 256), or raise the flag.");
static void webusbBuildBlob(uint8_t *p)
{
	// "connected" = the most recent poll cycle's slot had a fresh F-reply (matches what the firmware
	// presents to Steam on 0x79). The blob is sent on the panel's poll, so the slot + up flag change
	// every ~250ms in normal use.
	int cs = (g_curSlot >= 0 && g_curSlot < NSLOT) ? g_curSlot : 0;
	bool up = (g_curSlot >= 0 && (millis() - g_connReplyMs[cs]) < 300);
	p[0] = 0xA5;
	p[1] = WB_PAYLEN;

	// clang-format off
	// protocol version
	// (21 = +rumble style (field 39, blob p[195]) and the REVIVED rumble-strength field 22 at blob p[53], 
	// now carrying percent/2; 
	// 22 = +RF recovery capability marker at blob p[196];
	// 23 = +Switch 2 Joy-Con 2 (mode 14, non-persistent field-102 pair trigger); no new payload bytes --
	// the version byte IS the advertisement, and the panel hides its Joy-Con 2 UI below 23;
	// 25 = +BLE config console (ble_console: blob p[200] flags, p[201]
	// interval; field 105 enable); the panel hides its BLE UI below 25;
	// 24 = +Switch BLE console wake (jc2_wake: blob p[197] registered,
	// p[198] state, p[199] enable; fields 103 wake control + 104 enable); the
	// panel hides its wake UI below 24;
	// 20 = +per-type trackpad->stick mapping (fields 80..87, blob p[187..194]); 
	// 19 = +Switch Pro legacy-gyro select (field 38, blob p[186]); the Switch report-rate and
	// gyro-scale settings (fields 23/24, blob p[54..55]) are GONE -- those bytes read 0; 
	// 18 = +configurable back4+D-pad chords (fields 34..37, blob p[182..185]);
	// 17 = per-type rumble field (TypeCfg k=8), per-type stride 8->9; 
	// 16 = +configurable lizard-map ops 0x11..0x15 / 0xAA frame, payload unchanged -- the panel MUST see >=16 before it dares
	// send 0x11, or a blocking readLizard() would hang forever against a firmware that silently drops the
	// unknown op; 
	// 15 = +staged firmware-update ops 0x20..0x24; 
	// 14 = +landAll87 toggle; 
	// 13 = +per-slot link stats; 
	// 12 = +relay rate + clock fingerprint; 
	// 11 = +reset cause; 
	// 10 = +ledBright per type; 
	// 9 = +per-type cfg; 
	// 8 = +per-slot link status; 
	// 7 = +raw accel; 
	// 6 = +swPro120/gyroScale)
	// clang-format on
	p[2] = 25;
	p[3] = g_usbMode;
	p[4] = (uint8_t)g_mDiv;
	p[5] = (uint8_t)g_mFric;
	p[6] = g_qamMap;
	p[7] = g_abSwap;
	p[8] = g_back[0];
	p[9] = g_back[1];
	p[10] = g_back[2];
	p[11] = g_back[3];
	p[12] = (g_curSlot >= 0) ? (uint8_t)g_curSlot : 0xFF;
	p[13] = up ? 1 : 0;
	p[14] = (uint8_t)g_f1ps;
	p[15] = (uint8_t)(g_f1ps >> 8);
	p[16] = (uint8_t)(g_pollUs / 100);
	p[17] = (uint8_t)g_newps;
	p[18] = (uint8_t)(g_newps >> 8);
	p[19] = g_e7b;
	p[20] = g_relayOp;
	p[21] = g_relaySub;
	p[22] = g_fwdNewOnly;
	p[23] = g_qos;
	p[24] = g_persistMode ? 1 : 0;
	p[25] = g_chordBtn[0];
	p[26] = g_chordBtn[1];
	p[27] = g_chordBtn[2];
	p[28] = (uint8_t)g_pollsps;

	// poll TX rate (vs delivered/new -> starvation vs reply-loss)
	p[29] = (uint8_t)(g_pollsps >> 8);
	p[30] = (uint8_t)g_loopPeriodUs;
	p[31] = (uint8_t)(g_loopPeriodUs >> 8); // avg loop iteration time
	p[32] = g_loopWorst;
	p[33] = (uint8_t)g_loopWorstUs;
	p[34] = (uint8_t)(g_loopWorstUs >> 8);
	p[35] = (uint8_t)g_pollPeriodUs;
	p[36] = (uint8_t)(g_pollPeriodUs >>
			  8); // measured poll period (intended 4000)
	p[37] = OPK_LOG; // logging build? panel shows/hides its log UI
	p[38] = g_battery
		[g_curSlot >= 0 && g_curSlot < NSLOT ?
			 g_curSlot :
			 0]; // controller battery % (report 0x43); 0=unknown
	p[39] = g_linkRssi[g_curSlot >= 0 && g_curSlot < NSLOT ?
				   g_curSlot :
				   0]; // RAW signal strength |dBm| (0=no sample)
	// Release builds are tagged and easier to trace by semver; local/dev builds
	// still expose git hash when no version tag is available.
	p[40] = OPK_GIT_DIRTY ? 1 : 0;
	memset(&p[41], 0, 12); // 12B ASCII build ID, NUL-padded
	{
		const char *buildId = OPK_BUILD_VERSION;
		if (buildId[0] == '\0')
			buildId = OPK_GIT_HASH;
		for (uint8_t i = 0; i < 12 && buildId[i]; i++)
			p[41 + i] = (uint8_t)buildId[i];
	}
	// p[53]: rumble strength as PERCENT/2 (v5 field, removed in v19, revived in v21 -- halved so the full
	// RUMBLE_SCALE_MAX range fits a byte). p[54]/p[55] were the Switch Pro report rate + gyro scale (v6),
	// still removed, so they read 0 and the panel ignores them.
	p[53] = (uint8_t)(g_rumbleScale / 2);
	p[54] = 0;
	p[55] = 0;
	{
		// Read the ACTIVE slot's accel, not a hardcoded g_in[0]: a controller bonded to a non-zero
		// slot leaves g_in[0] zeroed, which made this readout (and lizard) look dead.
		int16_t a[3] = { g_in[cs].ax, g_in[cs].ay, g_in[cs].az };
		memcpy(&p[56], a, 6);
	} // raw accelerometer for scale diagnostics (protocol v7)

	// per-slot link status for all bond slots (protocol v8)
	p[62] = (uint8_t)bondedSlotCount();
	{
		unsigned long nowMs = millis();
		for (int s = 0; s < NSLOT; s++) {
			bool sup = g_slot[s].used && g_connReplyMs[s] != 0 &&
				   (nowMs - g_connReplyMs[s]) < 300u;
			p[63 + s * 3] = sup ? 1 : 0;
			p[64 + s * 3] = g_battery[s];
			p[65 + s * 3] = g_linkRssi[s];
		}
	}
	// per-emulated-type button config (v10/v17): 4 types x 9 bytes from p[75]
	for (int et = 0; et < ET_COUNT; et++) {
		uint8_t *q = &p[75 + et * 9];
		q[0] = g_type[et].back[0];
		q[1] = g_type[et].back[1];
		q[2] = g_type[et].back[2];
		q[3] = g_type[et].back[3];
		q[4] = g_type[et].qamMap;
		q[5] = g_type[et].abSwap;
		q[6] = g_type[et].padHaptics;
		q[7] = g_type[et].ledBright;
		q[8] = g_type[et].rumble;
	}
	// last-boot reset cause (protocol v11): why we (re)booted -- watchdog hang vs HardFault vs intentional
	// reboot vs power-on (issue #72). p[111] = RR_* code; p[112..115] = raw RESETREAS for the curious.
	p[111] = faultDiagReason();
	uint32_t rr = faultDiagResetReas();
	p[112] = (uint8_t)rr;
	p[113] = (uint8_t)(rr >> 8);
	p[114] = (uint8_t)(rr >> 16);
	p[115] = (uint8_t)(rr >> 24);
	// Connection tunables (protocol v11): poll RX window in 10us units, post-connect haptic block enable,
	// and block duration in seconds.
	p[116] = (uint8_t)(g_rxWin / 10);
	p[117] = g_hapticBlockOn;
	p[118] = (uint8_t)(g_hapticBlockMs / 1000);
	// RF wedge diagnostics (always populated, even when the link reads down): CRC-fail/s and no-reply/s,
	// capped at 255. With Polls/s this distinguishes poll-loop-stopped vs RX-dead vs corrupt-replies.
	p[119] = (uint8_t)(g_crcps > 255 ? 255 : g_crcps);
	p[120] = (uint8_t)(g_norxps > 255 ? 255 : g_norxps);
	p[121] = (uint8_t)(g_rfStallRecover > 255 ? 255 : g_rfStallRecover);
	// v12: relay-frame TX rate (separated from true poll cycles -- Polls/s now reads ~250, Relay/s exposes the
	// host output-report flood that steals reply windows), and the clock fingerprint for clone-board triage.
	p[122] = (uint8_t)g_relayps;
	p[123] = (uint8_t)(g_relayps >> 8);
	p[124] = clockLfSrc();
	p[125] = clockHfSrc();
	uint16_t upm = clockUsPerMs();
	p[126] = (uint8_t)upm;
	p[127] = (uint8_t)(upm >> 8);
	// last hang's loop stage (0xFF = last boot wasn't a watchdog/lockup hang, or GPREGRET2 didn't survive)
	p[128] = faultDiagHangStage();
	// LIVE hang localization: current loop stage + how long loop() has been stuck (40ms units, capped). When
	// loop() wedges these keep updating because the blob is sent from the SOF interrupt, not loop().
	p[129] = faultDiagCurStage();
	uint32_t sms = faultDiagStallMs();
	p[130] = (uint8_t)(sms / 40 > 255 ? 255 : sms / 40);
	// relay-ring fault count: non-zero = we caught+recovered a desynced/corrupt ring that would otherwise be an
	// invisible IRQ-off watchdog hang. A climbing count points at the haptic relay path / memory corruption.
	p[131] = (uint8_t)g_ringFault;
	p[132] = (uint8_t)(g_ringFault >> 8);
	// PC/LR of the stuck code captured by the WDT pre-reset ISR on the last watchdog hang (0 = none captured =
	// the hang hard-masked interrupts). Map with addr2line on the .elf to name the function.
	uint32_t hpc = faultDiagHangPC(), hlr = faultDiagHangLR();
	p[133] = (uint8_t)hpc;
	p[134] = (uint8_t)(hpc >> 8);
	p[135] = (uint8_t)(hpc >> 16);
	p[136] = (uint8_t)(hpc >> 24);
	p[137] = (uint8_t)hlr;
	p[138] = (uint8_t)(hlr >> 8);
	p[139] = (uint8_t)(hlr >> 16);
	p[140] = (uint8_t)(hlr >> 24);
	// least-ever free stack (words) on the usbd task (800B total) and loop task -- usbd trending to 0 confirms
	// the overflow. words, not bytes.
	uint16_t usbdFree = faultDiagUsbdStackFree(),
		 loopFree = faultDiagLoopStackFree();
	p[141] = (uint8_t)usbdFree;
	p[142] = (uint8_t)(usbdFree >> 8);
	p[143] = (uint8_t)loopFree;
	p[144] = (uint8_t)(loopFree >> 8);
	// v13: per-slot link stats -- each controller's own poll/reply/error rates, so the panel's per-slot tabs
	// no longer conflate every controller into the aggregate numbers above.
	for (int s = 0; s < NSLOT; s++) {
		uint8_t *q = &p[145 + s * 9];
		q[0] = (uint8_t)g_slotPollsps[s];
		q[1] = (uint8_t)(g_slotPollsps[s] >> 8);
		q[2] = (uint8_t)g_slotF1ps[s];
		q[3] = (uint8_t)(g_slotF1ps[s] >> 8);
		q[4] = (uint8_t)g_slotNewps[s];
		q[5] = (uint8_t)(g_slotNewps[s] >> 8);
		q[6] = g_slotCrcps[s];
		q[7] = g_slotNoRxps[s];
		q[8] = g_slotRelayps[s];
	}
	// v14/v17: verbatim-0x87-relay field, later repurposed for the Steam Machine toggle.
	// Keep the current upstream meaning here; RF capability is append-only at p[196].
	p[181] = (uint8_t)(g_isMachineInternal ? 0xEE : 0);
	// v18: back4+D-pad mode assignments (panel renders these as selects next to the B/X/Y ones)
	p[182] = g_chordDpad[CHD_LEFT];
	p[183] = g_chordDpad[CHD_UP];
	p[184] = g_chordDpad[CHD_RIGHT];
	p[185] = g_chordDpad[CHD_DOWN];
	// v19: Switch Pro gyro mapping (0 = corrected/default, 1 = legacy pre-#189 raw axes)
	p[186] = g_swGyroLegacy;
	// v20: per-type trackpad->stick mapping, {left pad, right pad} per emulated type
	for (int et = 0; et < ET_COUNT; et++) {
		p[187 + et * 2] = g_padStickCfg[et][0];
		p[188 + et * 2] = g_padStickCfg[et][1];
	}
	// v21: host-rumble style (RUMBLE_STYLE_* -- see haptics.h)
	p[195] = g_rumbleStyle;
	// v22: append-only RF recovery transport capability. p[181] remains the
	// upstream Steam Machine toggle; older RF builds used that byte for 0x52.
	p[196] = 0x52;
	// v24: Switch BLE console wake. All are plain RAM reads (the registered
	// flag is a cache jc2WakePoll refreshes in loop context; mode 14's armed
	// flag is its own device field) -- this runs on the usbd task, whose
	// stack is the hang suspect above.
	p[197] = jc2WakeRegistered() ? 1 : 0;
	p[198] = (uint8_t)(g_usbMode == MODE_SW_JC2 && jc2ModeWakeArmed() ?
				   JC2_WAKE_ARMED :
				   jc2WakeState());
	p[199] = g_swWakeEn ? 1 : 0;
	// v25: BLE config console (ble_console.h): BLECON_ST_* flags, then the
	// link's connection interval in ms (0 = no browser connected).
	p[200] = bleConsoleStatus();
	p[201] = bleConsoleIntervalMs();
#if SERIOUSPUCK
	p[202] = 0x58;
#endif
}

static void webusbSendBlob()
{
	if (!usb_web.connected())
		return;
	// STATIC, not stack: this runs on the usbd task, whose 800B stack (hardcoded USBD_STACK_SZ in the
	// Adafruit core, not growable from the sketch) is the prime overflow suspect behind the issue-72
	// watchdog hangs (hang boots report usbd stack free = 0). A 178B frame on that stack was the single
	// biggest consumer. Single-writer (SOF drain only), so a static buffer is race-free.
	static uint8_t p[2 + WB_PAYLEN];
	webusbBuildBlob(p);
	// CRITICAL: usb_web.write() SPINS (`while (remain && _connected) yield();`) until the IN FIFO drains or the
	// panel disconnects. If the panel holds the WebUSB interface open but stops reading its IN endpoint -- a
	// backgrounded tab, or the host briefly not servicing transferIn under load -- the FIFO never empties and
	// that spin hangs loop() until the ~8s watchdog resets us (RESETREAS=watchdog/hang). This is the ONE
	// cross-task tud_ call the marshalling refactor left able to block loop() (HID goes through the drop-oldest
	// ring; this didn't). So DROP the blob whenever the FIFO can't take it whole -- a status panel missing an
	// occasional frame is invisible, and loop() can never stall here again. (Matches the closing-the-panel
	// "fix": that just flips _connected=false to break the same spin.)
	if (tud_vendor_write_available() >= sizeof p) {
		usb_web.write(p, sizeof p);
		usb_web.flush();
	}
}

// Bond export frame (panel "Export config to file"). One self-describing frame carrying all four bond slots so
// the browser can clone a puck onto another without re-pairing:
//   [0xA7][len][ver=1][usedMask][slot0 rec 24]...[slot3 rec 24]   (len = 2 + NSLOT*24 = 98)
// usedMask bit s = slot s bonded. The session RF address is NOT exported: each puck re-derives it from the bond
// UUID + its own FICR DEVICEID at boot, and the bonded controller relearns it from the E1 host beacon on every
// reconnect (rf_link.cpp) -- so the 24-byte record is the whole portable identity. 98+2 < transferIn(128) and
// < CFG_TUD_VENDOR_TX_BUFSIZE (256), so it sends whole in one drop-on-full write like the status blob.
#define WB_BOND_PAYLEN (2 + NSLOT * 24)
static void webusbBuildBondExport(uint8_t *p)
{
	p[0] = 0xA7;
	p[1] = WB_BOND_PAYLEN;
	p[2] = 1; // format version
	uint8_t mask = 0;
	for (int s = 0; s < NSLOT; s++) {
		if (g_slot[s].used)
			mask |= (uint8_t)(1u << s);
		memcpy(&p[4 + s * 24], g_slot[s].rec, 24);
	}
	p[3] = mask;
}

static void webusbSendBondExport()
{
	if (!usb_web.connected())
		return;
	// static for the same reason as the status blob: keep the 100B frame off the 800B usbd-task stack.
	static uint8_t p[2 + WB_BOND_PAYLEN];
	webusbBuildBondExport(p);
	// Same anti-hang rule as the status blob: drop the frame if the FIFO can't take it whole, never spin.
	if (tud_vendor_write_available() >= sizeof p) {
		usb_web.write(p, sizeof p);
		usb_web.flush();
	}
}

// Stream the saved (pre-reset) flight-recorder trail to the panel as 0xA8 frames. Always compiled -- the
// recorder is not OPK_LOG-gated (field hangs happen on release builds too). Frame layout mirrors the 0xA6
// capture drain so the same drop-on-full discipline applies (a write only issues when the FIFO can take the
// whole frame -> usb_web.write() never spins -> loop() never stalls here):
//   header: [0xA8][29][T=2][count u16][total u16][loopPerSec u16][stallMs][curStage][usbdStk u16][loopStk u16]
//                        [heapUsed u32][pollsps u16][relayps u16][crc u8][norx u8][heal u16][ringF u16]
//   entry:  [0xA8][9][T=1][dtMs u32][evt][stage][arg u16]     (dtMs = ms before the last recorded crumb)
//   end:    [0xA8][1][T=0]
// The panel sends 0x10 with buf[1]=1 to (re)start (emits the header + rewinds the cursor), then 0x10 buf[1]=0
// repeatedly; each call streams a budgeted chunk and the final call appends the end frame.
#define WB_FLIGHT_HDR 29

// ---- carriers ---------------------------------------------------------------
// The panel reaches this protocol over WebUSB or over the BLE console
// (ble_console.h), possibly both at once. Commands are parsed per carrier and
// every reply returns on the carrier that asked. s_car names the carrier whose
// command is executing; it is loop-context state, so the usbd-task senders
// (status blob, bond export, RF status, fwup ack, wedge reporter) never read it
// and stay USB-only -- BLE has its own loop-context drain for those frames.
enum { CAR_USB, CAR_BLE };
static uint8_t s_car = CAR_USB;

static bool panelUp()
{
	return s_car == CAR_BLE ? bleConsoleUp() : usb_web.connected();
}

static uint32_t panelRoom()
{
	return s_car == CAR_BLE ? bleConsoleRoom() :
				  tud_vendor_write_available();
}

static void panelWrite(const uint8_t *f, uint16_t len)
{
	if (s_car == CAR_BLE) {
		(void)bleConsoleWrite(f, len);
		return;
	}
	usb_web.write(f, len);
	usb_web.flush();
}
// RAII boost: these drains run from loop() and push many usb_web.write()s per call -- each enters TinyUSB's
// dcd DMA claim window (the issue-72 livelock; see usb_tx.cpp), so the whole burst runs boosted.
struct TxBoostScope {
	TxBoostScope()
	{
		usbTxBoost();
	}
	~TxBoostScope()
	{
		usbTxUnboost();
	}
};
static void webusbDrainFlight(bool restart)
{
	if (!panelUp())
		return;
	TxBoostScope boost;
	if (restart) {
		faultDiagFlightDrainReset();
		if (panelRoom() >= 2 + WB_FLIGHT_HDR) {
			struct FaultFlightVitals v;
			bool have = faultDiagFlightVitals(&v);
			if (!have)
				memset(&v, 0, sizeof v);
			uint16_t cnt = faultDiagFlightCount();
			uint16_t tot = faultDiagFlightTotal();
			uint8_t f[2 + WB_FLIGHT_HDR];
			f[0] = 0xA8;
			f[1] = WB_FLIGHT_HDR;
			f[2] = 2; // header type
			f[3] = (uint8_t)cnt;
			f[4] = (uint8_t)(cnt >> 8);
			f[5] = (uint8_t)tot;
			f[6] = (uint8_t)(tot >> 8);
			f[7] = (uint8_t)v.loopPerSec;
			f[8] = (uint8_t)(v.loopPerSec >> 8);
			f[9] = v.stallMs;
			f[10] = v.curStage;
			f[11] = (uint8_t)v.usbdStkFree;
			f[12] = (uint8_t)(v.usbdStkFree >> 8);
			f[13] = (uint8_t)v.loopStkFree;
			f[14] = (uint8_t)(v.loopStkFree >> 8);
			f[15] = (uint8_t)v.heapUsed;
			f[16] = (uint8_t)(v.heapUsed >> 8);
			f[17] = (uint8_t)(v.heapUsed >> 16);
			f[18] = (uint8_t)(v.heapUsed >> 24);
			f[19] = (uint8_t)v.pollsps;
			f[20] = (uint8_t)(v.pollsps >> 8);
			f[21] = (uint8_t)v.relayps;
			f[22] = (uint8_t)(v.relayps >> 8);
			f[23] = (uint8_t)(v.crcps > 255 ? 255 : v.crcps);
			f[24] = (uint8_t)(v.norxps > 255 ? 255 : v.norxps);
			f[25] = (uint8_t)v.rfHeal;
			f[26] = (uint8_t)(v.rfHeal >> 8);
			f[27] = (uint8_t)v.ringFault;
			f[28] = (uint8_t)(v.ringFault >> 8);
			f[29] = (uint8_t)0; // reserved / pad to header len
			f[30] = (uint8_t)0;
			panelWrite(f, sizeof f);
		}
	}
	uint32_t dt = 0;
	uint8_t evt = 0, stage = 0;
	uint16_t arg = 0;
	uint16_t budget = 64;
	bool done = false;
	while (budget--) {
		if (panelRoom() < 2 + 9)
			break; // FIFO full -> resume on the panel's next 0x10 poll
		if (!faultDiagFlightPull(&dt, &evt, &stage, &arg)) {
			done = true;
			break;
		}
		uint8_t f[2 + 9];
		f[0] = 0xA8;
		f[1] = 9;
		f[2] = 1; // entry type
		f[3] = (uint8_t)dt;
		f[4] = (uint8_t)(dt >> 8);
		f[5] = (uint8_t)(dt >> 16);
		f[6] = (uint8_t)(dt >> 24);
		f[7] = evt;
		f[8] = stage;
		f[9] = (uint8_t)arg;
		f[10] = (uint8_t)(arg >> 8);
		panelWrite(f, sizeof f);
	}
	if (done && panelRoom() >= 3) {
		uint8_t e[3] = { 0xA8, 1, 0 };
		panelWrite(e, 3);
	}
}

// Runs on the usbd task (registered via usbTxRegisterDrain -> tud_sof_cb). Sends the blob if loop() asked for
// one. Keeps every usb_web write/flush off the loop task so it can't block on the device event queue.
static volatile bool g_rfStatusRequest = false;

// Append-only trailers after the counted channel rows preserve the v1
// header/row offsets: 4 bytes legacy handoff telemetry + 7 bytes journal-
// builder status + 1 byte ambient-survey progress + 5 bytes automatic-
// handoff admission/retry diagnostics + 3 bytes ambient-survey retry/failure
// diagnostics + 8 bytes full-width handoff elapsed time.
#define WB_RFSTAT_LEN \
	(2 + 13 + RF_RECOVERY_STATUS_CHANNELS * 9 + 4 + 7 + 1 + 5 + 3 + 8)
static void webusbBuildRfStatus(const RfRecoveryStatus &status, uint8_t *f)
{
	uint8_t *q = f + 2;
	f[0] = 0xAD;
	f[1] = (uint8_t)(WB_RFSTAT_LEN - 2u);
	*q++ = status.version;
	*q++ = status.flags;
	*q++ = status.currentChannel;
	*q++ = status.targetChannel;
	*q++ = status.startupChannel;
	*q++ = status.channelCount;
	*q++ = status.journalWrites;
	*q++ = (uint8_t)status.ambientGeneration;
	*q++ = (uint8_t)(status.ambientGeneration >> 8);
	*q++ = (uint8_t)status.journalSequence;
	*q++ = (uint8_t)(status.journalSequence >> 8);
	*q++ = (uint8_t)(status.journalSequence >> 16);
	*q++ = (uint8_t)(status.journalSequence >> 24);
	for (uint8_t i = 0; i < status.channelCount; i++) {
		const RfChannelStatusEntry &entry = status.channel[i];
		*q++ = entry.channel;
		*q++ = entry.ambientRssi;
		*q++ = entry.designation;
		*q++ = entry.worstPct;
		*q++ = entry.meanPct;
		*q++ = entry.confidence;
		*q++ = entry.trials;
		*q++ = entry.penalty;
		*q++ = entry.recentOrder;
	}
	*q++ = status.handoffPhase;
	const uint16_t legacyHandoffElapsedMs =
		status.handoffElapsedMs > 0xFFFFu ?
			0xFFFFu :
			(uint16_t)status.handoffElapsedMs;
	*q++ = (uint8_t)legacyHandoffElapsedMs;
	*q++ = (uint8_t)(legacyHandoffElapsedMs >> 8);
	*q++ = status.handoffOldChannel;
	*q++ = status.journalBuilderPhase;
	*q++ = status.journalBuilderIndex;
	*q++ = status.journalBuilderChannel;
	*q++ = status.journalBuilderProgress;
	*q++ = status.journalBuilderParticipantMask;
	*q++ = status.journalBuilderBestChannel;
	*q++ = status.journalBuilderFailure;
	*q++ = status.ambientSurveyChannel;
	*q++ = status.handoffWaitReason;
	*q++ = (uint8_t)status.handoffNeutralMs;
	*q++ = (uint8_t)(status.handoffNeutralMs >> 8);
	*q++ = status.recoveryCooldownSeconds;
	*q++ = status.recoveryFailedTarget;
	*q++ = status.ambientSurveyRetry;
	*q++ = status.ambientSurveyFailure;
	*q++ = status.ambientSurveyFailureChannel;
	for (uint8_t shift = 0; shift < 64u; shift += 8u)
		*q++ = (uint8_t)(status.handoffElapsedMs >> shift);
}

static bool webusbSendRfStatus()
{
	if (!usb_web.connected())
		return false;
	static RfRecoveryStatus status;
	static uint8_t f[WB_RFSTAT_LEN];
	rfRecoveryStatusSnapshot(&status);
	webusbBuildRfStatus(status, f);
	if (tud_vendor_write_available() < sizeof f)
		return false;
	usb_web.write(f, sizeof f);
	usb_web.flush();
	return true;
}

#if SERIOUSPUCK
// SeriousPuck XS settings + bridge diagnostics, asked for with 0x26 / 0x27:
//   [0xAE][len][version][fieldCount][values...][bridgeAlive][hostFlags][padVid u16][padPid u16]
//   [badFrames u32][rxBytes u32][uartErrors u32][errorSrc][decoderBad u32][lost u32][ringOverruns u32]
//   [pinProbe] (SP_PROBE_*)[bridge link revision][nRF link revision][app base >> 12]
//   [gx gy gz s16][imu timestamp u32][gyro gate flags], the raw gyro of the active
//   controller so the panel's gyro tester can replay mode 15's mapper.
//   [usb flags][auth state][console packets u16] (XboneUsbStatus, XB_AUTH_*)
//   [profile in use][profile count]
//   [nRF build id u32][nRF build time u32][bridge build id u32][bridge build time u32]
//   The app base tells the panel which UF2 images this board can take (0x27000 on an S140 7.x
//   bootloader). 0x28 with command 0x80 re-runs the probe on the nRF instead of
//   reaching the bridge.
// The bridge state is only as fresh as its last HostStatus; the panel sends 0x28 Hello first.
static volatile bool g_xsRequest = false;

#define WB_XS_LEN \
	(2 + 2 + seriouspuck::XsFieldCount + 10 + 25 + 11 + 4 + 2 + 16)

static void webusbBuildXs(uint8_t *f)
{
	const seriouspuck::HostStatus &hs = spLinkHostStatus();
	const uint32_t bad = spLinkBadFrames();
	const SpLinkStats st = spLinkStats();
	uint8_t *q = f;
	*q++ = 0xAE;
	*q++ = (uint8_t)(WB_XS_LEN - 2u);
	*q++ = seriouspuck::kXsSettingsVersion;
	*q++ = seriouspuck::XsFieldCount;
	memcpy(q, xsConfig().v, seriouspuck::XsFieldCount);
	q += seriouspuck::XsFieldCount;
	*q++ = spLinkBridgeAlive();
	*q++ = hs.flags;
	*q++ = (uint8_t)hs.pad_vid;
	*q++ = (uint8_t)(hs.pad_vid >> 8);
	*q++ = (uint8_t)hs.pad_pid;
	*q++ = (uint8_t)(hs.pad_pid >> 8);
	const uint32_t words[] = { bad, st.rxBytes, st.uartErrors };
	for (uint32_t w : words)
		for (uint8_t shift = 0; shift < 32u; shift += 8u)
			*q++ = (uint8_t)(w >> shift);
	*q++ = st.errorSrc;
	const uint32_t tail[] = { st.badFrames, st.lostFrames,
				  st.ringOverruns };
	for (uint32_t w : tail)
		for (uint8_t shift = 0; shift < 32u; shift += 8u)
			*q++ = (uint8_t)(w >> shift);
	*q++ = spLinkProbeResult();
	*q++ = hs.link_revision;
	*q++ = seriouspuck::kLinkRevision;
#ifdef FWUP_APP_BASE
	*q++ = (uint8_t)(FWUP_APP_BASE >> 12);
#else
	*q++ = 0x26;
#endif
	const int cs = (g_curSlot >= 0 && g_curSlot < NSLOT) ? g_curSlot : 0;
	const PuckInput &in = g_in[cs];
	const int16_t g[3] = { in.gx, in.gy, in.gz };
	memcpy(q, g, 6);
	q += 6;
	for (uint8_t shift = 0; shift < 32u; shift += 8u)
		*q++ = (uint8_t)(in.imuTimestampUs >> shift);

	// Bit 0: right pad touched, bit 1: LT held (pulled or pressed by a remapped button),
	// bit 2: left grip, bit 3: right grip, bit 4: gyro button.
	*q++ = ((in.buttons & (TB_RPADT | TB_RPADC)) ? 1u : 0u) |
	       (xboneAimHeld(in) ? 2u : 0u) |
	       ((in.buttons & TB_LGRIPT) ? 4u : 0u) |
	       ((in.buttons & TB_RGRIPT) ? 8u : 0u) |
	       (xboneGyroButtonHeld(in) ? 16u : 0u);

	const XboneUsbStatus us = xboneUsbStatus();
	*q++ = us.flags;
	*q++ = xboneAuthState();
	*q++ = (uint8_t)us.consolePackets;
	*q++ = (uint8_t)(us.consolePackets >> 8);
	*q++ = xsConfigProfile();
	*q++ = seriouspuck::kXsProfiles;
	const seriouspuck::BuildStamp own = seriouspuck::build_stamp();
	const seriouspuck::BuildStamp &bridge = spLinkBridgeBuild();
	const uint32_t builds[] = { own.id, own.time, bridge.id, bridge.time };
	for (uint32_t w : builds)
		for (uint8_t shift = 0; shift < 32u; shift += 8u)
			*q++ = (uint8_t)(w >> shift);
}

static bool webusbSendXs()
{
	static uint8_t f[WB_XS_LEN];

	if (!usb_web.connected())
		return true;
	webusbBuildXs(f);
	if (tud_vendor_write_available() < sizeof f)
		return false;
	usb_web.write(f, sizeof f);
	usb_web.flush();
	return true;
}
#endif

static void webusbSofDrain(void)
{
	// If loop() has stopped beating, it's wedged -- keep pushing the blob (which carries the live stuck stage)
	// so the panel shows WHERE it hung during the ~8s before the watchdog fires. This runs on the SOF IRQ, so
	// it works even though loop() is dead. drop-on-full in webusbSendBlob keeps it from ever blocking.
	if (faultDiagStallMs() > 300)
		g_blobRequest = true;
	// firmware-update ack first: the panel is blocked on it (ping-pong), and it must never be dropped --
	// retry every SOF until the FIFO has room.
	if (g_fwupAckPend && tud_vendor_write_available() >= 7) {
		uint8_t f[7] = { 0xAB,
				 5,
				 g_fwupAckStatus,
				 (uint8_t)(g_fwupAckOff),
				 (uint8_t)(g_fwupAckOff >> 8),
				 (uint8_t)(g_fwupAckOff >> 16),
				 (uint8_t)(g_fwupAckOff >> 24) };
		usb_web.write(f, sizeof f);
		usb_web.flush();
		g_fwupAckPend = false;
	}
	if (g_blobRequest) {
		g_blobRequest = false;
		webusbSendBlob();
	}
	if (g_bondExportRequest) {
		g_bondExportRequest = false;
		webusbSendBondExport();
	}
	if (g_rfStatusRequest && webusbSendRfStatus())
		g_rfStatusRequest = false;
#if SERIOUSPUCK
	if (g_xsRequest && webusbSendXs())
		g_xsRequest = false;
#endif
}
// ---- live wedge reporter (0xA9) --------------------------------------------------------------------------
// THE one channel that survives a loop() wedge on boards that wipe .noinit/GPREGRET across the watchdog reset
// (Teyleten): tud_sof_cb runs on the usbd task, which is HIGHER priority than the loop() task, so the USB
// stack keeps dispatching it even while loop() is wedged (spinning or blocked) -- as long as interrupts aren't
// hard-masked (PRIMASK). When loop() has been stuck a while, emit a tiny frame carrying the stuck loop stage so
// the panel can log WHERE it hung, live, during the ~8s before the watchdog fires. Zero traffic when healthy
// (returns immediately unless stalled); rate-limited; drop-on-full so it never spins the usbd task.
//   frame: [0xA9][3][stuck stage][stallMs lo][stallMs hi]
extern "C" void tud_sof_cb(uint32_t frame_count)
{
	(void)frame_count;
	uint32_t stall = faultDiagStallMs();
	if (stall <
	    1000) // loop() healthy -> nothing to report (the common case: near-zero overhead)
		return;
	static uint32_t lastMs = 0;
	uint32_t now = millis();
	if ((uint32_t)(now - lastMs) < 200) // ~5 Hz cap
		return;
	lastMs = now;
	if (!usb_web.connected())
		return;
	uint8_t f[2 + 3];
	f[0] = 0xA9;
	f[1] = 3;
	f[2] = faultDiagCurStage();
	uint16_t s = (stall > 0xFFFFu) ? 0xFFFFu : (uint16_t)stall;
	f[3] = (uint8_t)s;
	f[4] = (uint8_t)(s >> 8);
	if (tud_vendor_write_available() >= sizeof f) {
		usb_web.write(f, sizeof f);
		usb_web.flush();
	}
}

// Register the SOF drain. Call once from setup() (harmless even if WebUSB isn't enumerated -- webusbSendBlob
// no-ops while disconnected, and g_blobRequest is only ever set by panel traffic, which needs a connection).
void webusbInit(void)
{
	usbTxRegisterDrain(webusbSofDrain);
	// Enable SOF-callback dispatch so tud_sof_cb() above fires -- our only live view into a loop() wedge on
	// boards whose bootloader wipes retained RAM. Cheap: the callback no-ops unless loop() is already stalled.
	tud_sof_cb_enable(true);
}

// Send the whole lizard binding table as one 0xAA frame so the panel can edit it:
//   [0xAA][count][ per binding (16B): outType, outData[0..6], trigMask LE(4), holdMask LE(4) ]
// Total = 2 + count*16 (max 2 + 32*16 = 514). The panel reads byte[1]=count and accumulates
// transferIn packets until it has the full frame.
static uint64_t webusbLizardMaskFromLegacy(uint32_t m)
{
	uint64_t out = (uint64_t)(m & 0x0FFFFFFFu);
	if (m & 0x10000000u)
		out |= LZ_BTN_LSTICK_RT;
	if (m & 0x20000000u)
		out |= LZ_BTN_LSTICK_LF;
	if (m & 0x40000000u)
		out |= LZ_BTN_LSTICK_DN;
	if (m & 0x80000000u)
		out |= LZ_BTN_LSTICK_UP;
	return out;
}

static uint32_t webusbLizardMaskToLegacy(uint64_t m)
{
	uint32_t out = (uint32_t)(m & 0x0FFFFFFFu);
	if (m & LZ_BTN_LSTICK_RT)
		out |= 0x10000000u;
	if (m & LZ_BTN_LSTICK_LF)
		out |= 0x20000000u;
	if (m & LZ_BTN_LSTICK_DN)
		out |= 0x40000000u;
	if (m & LZ_BTN_LSTICK_UP)
		out |= 0x80000000u;
	return out;
}

static void webusbSendLizard()
{
	if (!panelUp())
		return;
	uint8_t count = g_lizardMap.count;
	if (count > LZ_MAX_BINDINGS)
		count = LZ_MAX_BINDINGS;
	// static (not stack): 514 B is large for the USB task stack, and webusbPoll is single-threaded.
	static uint8_t f[2 + LZ_MAX_BINDINGS * 16];
	// 0xAA, NOT 0xA7/0xA8: main claimed 0xA7 (bond export) and 0xA8 (flight recorder), plus 0xA9 (wedge
	// reporter) and 0xAB (fwup ack) -- 0xAA is the free device->host marker for the lizard map.
	f[0] = 0xAA;
	f[1] = count;
	for (uint8_t i = 0; i < count; i++) {
		const LizardBinding &b = g_lizardMap.bindings[i];
		uint8_t *q = &f[2 + i * 16];
		q[0] = b.outType;
		for (int k = 0; k < 7; k++)
			q[1 + k] = b.outData[k];
		uint32_t trig = webusbLizardMaskToLegacy(b.trigMask);
		uint32_t hold = webusbLizardMaskToLegacy(b.holdMask);
		q[8] = (uint8_t)trig;
		q[9] = (uint8_t)(trig >> 8);
		q[10] = (uint8_t)(trig >> 16);
		q[11] = (uint8_t)(trig >> 24);
		q[12] = (uint8_t)hold;
		q[13] = (uint8_t)(hold >> 8);
		q[14] = (uint8_t)(hold >> 16);
		q[15] = (uint8_t)(hold >> 24);
	}
	panelWrite(f, (uint16_t)(2 + count * 16));
}

static void webusbSendLizardV2()
{
	if (!panelUp())
		return;
	uint8_t count = g_lizardMap.count;
	if (count > LZ_MAX_BINDINGS)
		count = LZ_MAX_BINDINGS;
	static uint8_t f[2 + LZ_MAX_BINDINGS * 24];
	f[0] = 0xAA;
	f[1] = count;
	for (uint8_t i = 0; i < count; i++) {
		const LizardBinding &b = g_lizardMap.bindings[i];
		uint8_t *q = &f[2 + i * 24];
		q[0] = b.outType;
		for (int k = 0; k < 7; k++)
			q[1 + k] = b.outData[k];
		for (int k = 0; k < 8; k++) {
			q[8 + k] = (uint8_t)(b.trigMask >> (k * 8));
			q[16 + k] = (uint8_t)(b.holdMask >> (k * 8));
		}
	}
	panelWrite(f, (uint16_t)(2 + count * 24));
}
#if OPK_LOG
// Stream the capture ring (haptics / relayed host commands) to the panel as 0xA6 frames. Frame formats:
//   entry: [0xA6][L][T=1][age u32 LE][slot][rid][n][bytes n]   (L = 8 + n)
//   end:   [0xA6][1][T=0]
static void webusbCapFrame(uint32_t ms, uint8_t slot, uint8_t rid, uint8_t nb,
			   const uint8_t *b)
{
	if (nb > 16)
		nb = 16;
	uint8_t f[2 + 9 + 16];
	uint8_t L = (uint8_t)(8 + nb);
	f[0] = 0xA6;
	f[1] = L;
	f[2] = 1;
	f[3] = (uint8_t)ms;
	f[4] = (uint8_t)(ms >> 8);
	f[5] = (uint8_t)(ms >> 16);
	f[6] = (uint8_t)(ms >> 24); // absolute log time
	f[7] = slot;
	f[8] = rid;
	f[9] = nb;
	memcpy(f + 10, b, nb);
	panelWrite(f, (uint16_t)(2 + L));
}
static void webusbCapEnd()
{
	uint8_t e[3] = { 0xA6, 1, 0 };
	panelWrite(e, 3);
}
// 0x06: drain entries since the last drain (or since the 0x05 start/rewind). The panel polls this on a
// timer and accumulates, so a dump-from-boot of the whole ring streams over many polls without blocking the
// loop. A per-call budget bounds how long one poll spends here.
static void webusbDrainCapture()
{
	if (!panelUp())
		return;
	TxBoostScope
		boost; // capture streams at flood rate through the same dcd DMA window
	uint32_t ms = 0;
	uint8_t slot = 0, rid = 0, nb = 0, b[16];
	uint16_t budget = 128;
	// Same anti-hang rule as the blob: webusbCapFrame's usb_web.write() spins until the FIFO drains, so stop
	// pulling the moment the FIFO can't hold a max-size frame (2+9+16=27 B) -- the panel resumes the drain on
	// its next 0x06 poll. Never let a backed-up panel hang loop() here.
	while (budget-- && panelRoom() >= 27 &&
	       hapLogPull(&ms, &slot, &rid, &nb, b))
		webusbCapFrame(ms, slot, rid, nb, b);
	if (panelRoom() >= 3)
		webusbCapEnd();
}
#endif // OPK_LOG
#define PANEL_REQ_BLOB 0x01u
#define PANEL_REQ_BOND 0x02u
#define PANEL_REQ_RFSTAT 0x04u
#define PANEL_REQ_XS 0x08u
#define PANEL_REQ_XSLOG 0x10u
static uint8_t s_bleReq;
#if SERIOUSPUCK
static uint16_t s_xsLogSince;
#endif

// Schedule a deferred reply frame on the carrier that asked for it.
static void panelRequest(uint8_t what)
{
	if (s_car == CAR_BLE) {
		s_bleReq |= what;
		return;
	}
	if (what & PANEL_REQ_BLOB)
		g_blobRequest = true;
	if (what & PANEL_REQ_BOND)
		g_bondExportRequest = true;
	if (what & PANEL_REQ_RFSTAT)
		g_rfStatusRequest = true;
#if SERIOUSPUCK
	if (what & PANEL_REQ_XS)
		g_xsRequest = true;
#endif
}

// Commands refused over BLE: each ends with the puck needing a cable (erased
// settings turn the BLE console itself off; DFU and a full wipe leave no
// firmware to talk to), and a firmware image is ~300 KB over a link that
// carries a few KB/s.
static bool panelBleRefuses(uint8_t op)
{
	return op == 0x0A || op == 0x0B || op == 0x0C ||
	       (op >= 0x20 && op <= 0x25)
#if SERIOUSPUCK
	       // the BLE link is unauthenticated, and a bridge command can drop
	       // the RP2040 into its bootloader or cut off the auth pad
	       || op == 0x28
#endif
		;
}

// BLE counterpart of webusbSofDrain. Unlike USB's drop-on-full, a frame that
// does not fit stays pending: the BLE panel is strict request/response, and a
// dropped reply would cost it a full read timeout.
static void panelBleDrain()
{
	if (!bleConsoleUp()) {
		s_bleReq = 0;
		return;
	}
	if (s_bleReq & PANEL_REQ_BLOB) {
		static uint8_t p[2 + WB_PAYLEN];

		webusbBuildBlob(p);
		if (bleConsoleWrite(p, sizeof p))
			s_bleReq &= (uint8_t)~PANEL_REQ_BLOB;
	}
	if (s_bleReq & PANEL_REQ_BOND) {
		static uint8_t p[2 + WB_BOND_PAYLEN];

		webusbBuildBondExport(p);
		if (bleConsoleWrite(p, sizeof p))
			s_bleReq &= (uint8_t)~PANEL_REQ_BOND;
	}
	if (s_bleReq & PANEL_REQ_RFSTAT) {
		static RfRecoveryStatus status;
		static uint8_t f[WB_RFSTAT_LEN];

		rfRecoveryStatusSnapshot(&status);
		webusbBuildRfStatus(status, f);
		if (bleConsoleWrite(f, sizeof f))
			s_bleReq &= (uint8_t)~PANEL_REQ_RFSTAT;
	}
#if SERIOUSPUCK
	if (s_bleReq & PANEL_REQ_XSLOG) {
		static uint8_t f[XL_FRAME_MAX];

		if (bleConsoleWrite(f, xsLogFrame(s_xsLogSince, f)))
			s_bleReq &= (uint8_t)~PANEL_REQ_XSLOG;
	}
	if (s_bleReq & PANEL_REQ_XS) {
		static uint8_t f[WB_XS_LEN];

		webusbBuildXs(f);
		if (bleConsoleWrite(f, sizeof f))
			s_bleReq &= (uint8_t)~PANEL_REQ_XS;
	}
#endif
}

// 160 B holds the largest command: a firmware-update data chunk 0x21 = [op][off u32][len][<=128 data]
// = 134 B (spans USB-FS packets; the byte-wise accumulation below reassembles it). Next-largest are the
// 0x0D bond-slot write (27 B) and the 0x12 lizard set-binding (18 B); everything else is <= 9 B.
struct PanelRx {
	uint8_t buf[160];
	uint8_t n;
};

static int panelNextUsb()
{
	return usb_web.available() ? usb_web.read() : -1;
}

// One parser state per carrier, so a command half-received on one is never
// spliced with bytes arriving on the other.
static void panelPump(PanelRx &rx, int (*next)())
{
	uint8_t *const buf = rx.buf;
	uint8_t &n = rx.n;
	int c;

	while ((c = next()) >= 0) {
		if (n < sizeof rx.buf)
			buf[n++] = (uint8_t)c;
		// process complete commands from the front of buf
		for (;;) {
			if (n == 0)
				break;
			uint8_t op = buf[0];
			// 0x16 = test rumble (v21); extend this range whenever a new opcode is added, or the
			// parser drops it as garbage and the handler below never runs.
#if SERIOUSPUCK
			const uint8_t opMax = 0x29;
#else
			const uint8_t opMax = 0x25;
#endif
			// unknown opcode: resync by dropping one byte
			if ((op < 0x01 || op > 0x1A) &&
			    (op < 0x20 || op > opMax)) {
				memmove(buf, buf + 1, --n);
				continue;
			}
			// 0x21 (fwup data) carries its own length at [5]; sanity-gate it BEFORE trusting it as a
			// command length so a corrupt byte can only cost a one-byte resync, never a stuck parser.
			if (op == 0x21 && n >= 6) {
				uint8_t dl = buf[5];
				if (dl == 0 || dl > 128 || (dl & 3)) {
					memmove(buf, buf + 1, --n);
					continue;
				}
			}
			// Command length (fixed per opcode). 0x0D = write-one-bond-slot (27 B); 0x12 = set-one-lizard-
			// binding (18 B); 0x05/0x0E/0x0F/0x10/0x13 carry one value byte; 0x02 a field+value; 0x0A a
			// 3-byte magic. Firmware update: 0x20 begin [size u32][crc32 u32], 0x21 data (6 B header +
			// payload), 0x22/0x23/0x24 bare. (0x11/0x14/0x15 are bare lizard opcodes -> default 1.)
			uint8_t need =
				(op == 0x0D) ? 27 :
				(op == 0x12) ? 18 :
				(op == 0x18) ? 26 :
				(op == 0x02) ? 3 :
				(op == 0x03 || op == 0x05 || op == 0x0E ||
				 op == 0x0F || op == 0x10 || op == 0x13) ?
					       2 :
				(op == 0x0A) ? 4 :
				(op == 0x25) ? 5 :
				(op == 0x20) ? 9 :
				(op == 0x21) ? (uint8_t)(6 + (n >= 6 ? buf[5] :
								       0)) :
					       1;
#if SERIOUSPUCK
			if (op == 0x26 || op == 0x29)
				need = 3;
			else if (op == 0x28)
				need = 2;
#endif
			if (n < need)
				break; // wait for more bytes
			if (s_car == CAR_BLE && panelBleRefuses(op)) {
				memmove(buf, buf + need, n - need);
				n -= need;
				continue;
			}
			if (boardCommand(op)) {
				memmove(buf, buf + need, n - need);
				n -= need;
				continue;
			}
			if (op == 0x01) {
				panelRequest(
					PANEL_REQ_BLOB); // sent from the usbd task (webusbSofDrain)
			}
			// 0x09: export all bond slots (clone backup). One 0xA7 frame, sent from the usbd task.
			else if (op == 0x09) {
				panelRequest(PANEL_REQ_BOND);
			}
			// 0x0F: stability test on/off. Puck->controller haptics do NOT reset the controller's own
			// user-input idle auto-off (we already poll it every 4ms without keeping it awake), so instead
			// signal host-awake: enable the E7 announce (0xE7 00 00 = host-awake vs 00 01 = suspended, per
			// the RE) so the controller is told the host is active and (hopefully) doesn't power-save. The
			// 10s buzz stays -- it also exercises the haptic-relay path that correlates with the hang.
			else if (op == 0x0F) {
				g_stabTest = (buf[1] != 0);
				g_e7b = 0; // byte2=0 => host-awake
				g_e7announce = g_stabTest;
			}
			// 0x10: stream the saved flight-recorder trail (0xA8 frames). buf[1]=1 restarts (header + rewind),
			// buf[1]=0 continues the drain. Drained straight from loop context like the 0x06 capture drain --
			// webusbDrainFlight is drop-on-full so it never blocks. Always available (recorder isn't OPK_LOG).
			else if (op == 0x10) {
				webusbDrainFlight(buf[1] != 0);
			}
#if OPK_LOG

			// rewind drain: buf[1]=1 from boot (whole ring), 0 from now
			else if (op == 0x05) {
				hapLogResetDrain(buf[1] != 0);
			} else if (op == 0x06) {
				webusbDrainCapture();
			} // drain entries since the rewind (panel polls this)
#endif

			// clear a stuck/latched haptic buzz on the controller
			else if (op == 0x07) {
				hapticReinit();
			}

			// rumble test buzz: exercises the current style/strength (protocol v21)
			else if (op == 0x16) {
				hapticTestRumble();
			}

			// trigger controller power-off (same path Steam 0x9F / host-suspend use)
			else if (op == 0x08) {
				hapticSendShutdown();
			}

			// factory wipe: erase cfg.bin + bonds.bin, reboot to clean defaults.
			// Guarded by a 3-byte magic ("ERS") so a stray/corrupt byte can never trigger it.
			// Irreversible -- the controller must be re-paired afterwards.
			else if (op == 0x0A) {
				if (buf[1] == 0x45 && buf[2] == 0x52 &&
				    buf[3] == 0x53) {
					usb_web.flush();
					factoryErase();
					delay(40);
					faultDiagArmIntentionalReset();
					NVIC_SystemReset();
				}

				// reboot into serial DFU (adafruit-nrfutil)
			} else if (op == 0x0B) {
				usb_web.flush();
				delay(40);
				faultDiagArmIntentionalReset();
				enterSerialDfu();

				// reboot into UF2 bootloader (USB mass storage)
			} else if (op == 0x0C) {
				usb_web.flush();
				delay(40);
				faultDiagArmIntentionalReset();
				enterUf2Dfu();

				// 0x25: FULL BOARD WIPE (debug panel only). Erase the app + config/bond + bootloader-settings
				// flash and reboot app-less, so the board mounts as the UF2 drive on EVERY boot until it is
				// flashed again -- no trace of the firmware left. Distinct from 0x0A (factory reset, which
				// reformats settings but keeps the firmware). Guarded by the 4-byte magic "WIPE" so no stray
				// byte can ever trigger it. Irreversible without re-flashing.
			} else if (op == 0x25) {
				if (buf[1] == 0x57 && buf[2] == 0x49 &&
				    buf[3] == 0x50 && buf[4] == 0x45) {
					usb_web.flush();
					fwupArmFullWipe();
					delay(40);
					faultDiagArmIntentionalReset();
					NVIC_SystemReset();
				}

				// 0x0D: write ONE bond slot into RAM -- the "clone onto this puck" side of Export/Import.
				// [0x0D][slot][used][24 rec]. used=0 (or an empty record) clears the slot. The panel sends
				// one of these per slot, then a 0x0E to persist + reboot. Kept to a single small command
				// (<=27 B) so it never spans a USB packet, and acked with a status blob so the panel's
				// read-after-write keeps the OUT pipe flowing (same shape as the proven 0x02 setters).
			} else if (op == 0x0D) {
				uint8_t slot = buf[1], used = buf[2];
				if (slot < NSLOT) {
					if (used && !recEmpty(buf + 3)) {
						bool wasUsed =
							g_slot[slot].used;
						memcpy(g_slot[slot].rec,
						       buf + 3, 24);
						g_slot[slot].used = true;
						// see puck_hid 0xA2: never hand a stale queue to a new bond
						if (!wasUsed)
							relayClearSlot(slot);
					} else {
						memset(g_slot[slot].rec, 0, 24);
						g_slot[slot].used = false;
					}
				}
				panelRequest(PANEL_REQ_BLOB); // ack

				// 0x0E: commit an import -- persist the bond slots written by 0x0D, optionally apply a USB
				// mode ([0x0E][mode]; 0xFF = leave unchanged), then reboot so the RF session addresses
				// regenerate from the new bond UUIDs.
			} else if (op == 0x0E) {
				uint8_t mode = buf[1];
				saveBonds();
				usb_web.flush();
				// clean detach + reboot into `mode` (0xFF = keep current); regenerates RF
				// session addrs from the imported bonds and releases any held input.
				modeSwitchReboot(mode);

				// ---- lizard (desktop) binding map editor ----
				// Renumbered to 0x11..0x15 on the merge with main: main already owns 0x0D (bond-slot
				// write), 0x0E (import commit), 0x0F (stability test) and 0x10 (flight-recorder drain),
				// which the pre-merge branch had collided with. The panel JS uses the same 0x11..0x15.
				// 0x11: dump the current map as a 0xAA frame.
			} else if (op == 0x11) {
				// Compatibility dump for panels using the compact map encoding.
				webusbSendLizard();
				// 0x13 [count]: BEGIN a map edit -- set the binding count (clamped). The
				// panel then sends one 0x12 per binding (0..count-1) and a 0x14 to persist.
			} else if (op == 0x13) {
				g_lizardMap.count =
					(buf[1] <= LZ_MAX_BINDINGS) ?
						buf[1] :
						LZ_MAX_BINDINGS;
				// 0x12 [idx][outType][od0..6][trig LE4][hold LE4]: set one binding.
			} else if (op == 0x12) {
				// Compatibility 16-byte binding. Translate virtual L-stick bits.
				uint8_t idx = buf[1];
				if (idx < LZ_MAX_BINDINGS) {
					LizardBinding &b =
						g_lizardMap.bindings[idx];
					b.outType = buf[2];
					for (int k = 0; k < 7; k++)
						b.outData[k] = buf[3 + k];
					uint32_t trig =
						(uint32_t)buf[10] |
						((uint32_t)buf[11] << 8) |
						((uint32_t)buf[12] << 16) |
						((uint32_t)buf[13] << 24);
					uint32_t hold =
						(uint32_t)buf[14] |
						((uint32_t)buf[15] << 8) |
						((uint32_t)buf[16] << 16) |
						((uint32_t)buf[17] << 24);
					b.trigMask = webusbLizardMaskFromLegacy(
						trig);
					b.holdMask = webusbLizardMaskFromLegacy(
						hold);
				}
				// 0x14: COMMIT the edited map to flash and echo it back.
			} else if (op == 0x14) {
				saveLizardMap();
				webusbSendLizard();
				// 0x15: reset the map to the built-in defaults, persist, echo back.
			} else if (op == 0x15) {
				defaultLizardMap();
				saveLizardMap();
				webusbSendLizard();
			} else if (op == 0x17) {
				// Native lizard-map dump: 24-byte records with uint64 masks.
				webusbSendLizardV2();
			} else if (op == 0x18) {
				// [idx][outType][od0..6][trig LE8][hold LE8]
				uint8_t idx = buf[1];
				if (idx < LZ_MAX_BINDINGS) {
					LizardBinding &b =
						g_lizardMap.bindings[idx];
					b.outType = buf[2];
					for (int k = 0; k < 7; k++)
						b.outData[k] = buf[3 + k];
					b.trigMask = 0;
					b.holdMask = 0;
					for (int k = 0; k < 8; k++) {
						b.trigMask |=
							(uint64_t)buf[10 + k]
							<< (k * 8);
						b.holdMask |=
							(uint64_t)buf[18 + k]
							<< (k * 8);
					}
				}
			} else if (op == 0x19) {
				saveLizardMap();
				webusbSendLizardV2();
			} else if (op == 0x1A) {
				defaultLizardMap();
				saveLizardMap();
				webusbSendLizardV2();

				// 0x20..0x24: staged firmware update (see fw_update.h). Each op is acked with an 0xAB
				// frame from the usbd task; the panel ping-pongs on those acks, so at most one command
				// is ever in flight (also what bounds the flash-stall per loop() pass to one page erase).
			} else if (op == 0x20) {
				uint32_t sz = (uint32_t)buf[1] |
					      ((uint32_t)buf[2] << 8) |
					      ((uint32_t)buf[3] << 16) |
					      ((uint32_t)buf[4] << 24);
				uint32_t crc = (uint32_t)buf[5] |
					       ((uint32_t)buf[6] << 8) |
					       ((uint32_t)buf[7] << 16) |
					       ((uint32_t)buf[8] << 24);
				fwupAckPost(fwupBegin(sz, crc));
			} else if (op == 0x21) {
				uint32_t off = (uint32_t)buf[1] |
					       ((uint32_t)buf[2] << 8) |
					       ((uint32_t)buf[3] << 16) |
					       ((uint32_t)buf[4] << 24);
				fwupAckPost(fwupChunk(off, buf + 6, buf[5]));
			} else if (op == 0x22) {
				fwupAckPost(fwupEnd());

				// 0x23: plain clean reboot. After a committed 0x22 the boot path applies the staged
				// image; unarmed it is just a normal restart.
			} else if (op == 0x23) {
				usb_web.flush();
				delay(40);
				faultDiagArmIntentionalReset();
				NVIC_SystemReset();

			} else if (op == 0x24) {
				fwupAbort();
				fwupAckPost(FWUP_OK);
#if SERIOUSPUCK
				// 0x26 [field][value]: XS setting (saved by xsConfigTask), 0x27: read back, 0x28
				// [cmd]: BridgeCommand for the RP2040. All three answer with 0xAE.
			} else if (op == 0x26 || op == 0x27 || op == 0x28) {
				if (op == 0x26)
					xsConfigSet(buf[1], buf[2]);
				if (op == 0x28 && buf[1] == 0x80)
					spLinkProbe();
				else if (op == 0x28)
					spLinkSendCommand(
						(seriouspuck::BridgeCommand)
							buf[1]);
				panelRequest(PANEL_REQ_XS);
				// 0x29 [since u16]: event log, only over BLE
			} else if (op == 0x29) {
				s_xsLogSince =
					(uint16_t)(buf[1] | (buf[2] << 8));
				panelRequest(PANEL_REQ_XSLOG);
#endif

			} else if (op == 0x02) {
				uint8_t f = buf[1], v = buf[2];

				// every settable field persists (poll rate is no longer settable)
				bool persist = true;
				// RF controls (97..101) use the dedicated 0xAD reply only. Scheduling
				// the generic 0xA5 blob as well lets the SOF drain expose either frame
				// first and phase-shifts the browser's shared bulk-IN stream.
				const bool rfStatusOnly = f >= 97u && f <= 101u;
				// per-type cfg writes (protocol v10/v17): field = 40 + et*9 + k, k: 0..3 back, 4 qam, 5 abSwap,
				// 6 padHaptics, 7 ledBright, 8 rumble. Edits g_type[et]; refresh the live mirrors if it's the active type.
				if (f >= 40 && f < 40 + ET_COUNT * 9) {
					uint8_t et = (uint8_t)((f - 40) / 9),
						k = (uint8_t)((f - 40) % 9);
					if (et < ET_COUNT) {
						if (k < 4)
							g_type[et].back[k] = v;
						else if (k == 4)
							g_type[et].qamMap = v;
						else if (k == 5)
							g_type[et].abSwap =
								v ? 1 : 0;
						else if (k == 6)
							g_type[et].padHaptics =
								v ? 1 : 0;
						else if (k == 7)
							g_type[et].ledBright =
								v > 100 ? 100 :
									  v;
						else if (k == 8)
							g_type[et].rumble =
								v ? 1 : 0;
						if (et == g_etype)
							applyActiveType();
					}
					saveCfg();
					panelRequest(PANEL_REQ_BLOB);
					memmove(buf, buf + need, n - need);
					n -= need;
					continue;
				}
				switch (f) {
				case 1:
					g_mDiv = v < 4 ? 4 : v;
					break;
				case 2:
					g_mFric = v > 99 ? 99 : v;
					break;
				// case 3 (padSmooth) removed -- Steam-mode pad coords are forwarded raw; Steam does its own smoothing.
				// Legacy single-value fields (4 abSwap, 5-8 back, 21 qam) edit the ACTIVE emulated type.
				case 4:
					if (g_etype < ET_COUNT) {
						g_type[g_etype].abSwap = v ? 1 :
									     0;
						applyActiveType();
					}
					break;
				case 5:
				case 6:
				case 7:
				case 8:
					if (g_etype < ET_COUNT) {
						g_type[g_etype].back[f - 5] = v;
						applyActiveType();
					}
					break;
				// case 9 (pollU100) removed -- poll rate is fixed at POLL_US_DEFAULT and no longer configurable.

				// E7 protocol-version B-byte (experimental v1 fast)
				case 10:
					g_e7b = v ? 1 : 0;
					break;

				// haptic-relay opcode
				case 11:
					g_relayOp = v;
					break;

				// haptic-relay sub-type
				case 12:
					g_relaySub = v;
					break;
				case 13:
					g_testHaptic = v ? v : 40;
					break; // inject v test haptics (0->40)

				// Steam: forward only fresh reports (dedupe)
				case 14:
					g_fwdNewOnly = v ? 1 : 0;
					break;
				case 15:
					g_qos = v ? 1 : 0;
					g_hopIdx = 0;
					g_qosBad = 0;
					g_qosCheckMs = millis();
					break; // QoS adaptive channel hopping

				// persist last mode across reboots (else always boot Steam)
				case 16:
					g_persistMode = v ? true : false;
					break;

				// back4+B/X/Y mode assignments
				case 17:
				case 18:
				case 19:
					if (modeValid(v))
						g_chordBtn[f - 17] = v;
					break;

				// back4+D-pad mode assignments (left/up/right/down), protocol v18
				case 34:
				case 35:
				case 36:
				case 37:
					if (modeValid(v))
						g_chordDpad[f - 34] = v;
					break;

				// reboot once WITH the CDC serial console (puck mode), then auto-revert
				case 20:
					armDebugCdcNextBoot();
					bleConsoleGoodbye();
					usb_web.flush();
					delay(40);
					faultDiagArmIntentionalReset();
					NVIC_SystemReset();
					break;

				// QAM physical button remap code (0=default/unmapped) -- active emulated type
				case 21:
					if (g_etype < ET_COUNT) {
						g_type[g_etype].qamMap = v;
						applyActiveType();
					}
					break;

				// 80..87: per-type trackpad->stick mapping, field = 80 + et*2 + pad
				// (pad 0 = left, 1 = right; value PS_OFF/PS_LEFT/PS_RIGHT).
				// Must stay clear of the per-type cfg range 40..40+ET_COUNT*9-1
				// (40..75), which is claimed before this switch runs.
				case 80:
				case 81:
				case 82:
				case 83:
				case 84:
				case 85:
				case 86:
				case 87: {
					uint8_t et = (uint8_t)((f - 80) / 2),
						pad = (uint8_t)((f - 80) % 2);
					if (et < ET_COUNT && v <= PS_MAX) {
						g_padStickCfg[et][pad] = v;
						if (et == g_etype)
							applyActiveType();
					}
					break;
				}

				// Host-rumble strength, as PERCENT/2 so the full range fits the
				// one value byte. Revived in protocol v21; clamped to
				// RUMBLE_SCALE_MIN..RUMBLE_SCALE_MAX.
				case 22: {
					uint16_t pct = (uint16_t)v * 2;
					if (pct < RUMBLE_SCALE_MIN)
						pct = RUMBLE_SCALE_MIN;
					else if (pct > RUMBLE_SCALE_MAX)
						pct = RUMBLE_SCALE_MAX;
					g_rumbleScale = pct;
					break;
				}

				// Host-rumble style (RUMBLE_STYLE_*). Protocol v21.
				case 39:
					g_rumbleStyle =
						v > RUMBLE_STYLE_MAX ?
							RUMBLE_STYLE_MAX :
							v;
					break;

				// Switch Pro gyro mapping: 0 = corrected (default), 1 = legacy
				// (pre-#189 raw axes, no sensitivity trim). Protocol v19.
				case 38:
					g_swGyroLegacy = v ? 1 : 0;
					swProSaveCfg();
					persist = false;
					break;

					// (fields 23/24, Switch Pro report rate + gyro scale, removed -- rate is
					//  fixed at full and the gyro mapping is now field 38)
					// (field 25, poll RX window, removed -- g_rxWin is now FIXED/not configurable)
					// (fields 27/28, post-connect haptic block, removed -- permanently disabled)

				// RF recovery controls reuse the field setter without its generic
				// persistence path. Field 100 persists only the selected startup channel.
				case 97:
					panelRequest(PANEL_REQ_RFSTAT);
					persist = false;
					break;
				case 98:
					(void)rfRecoveryRequestAmbientSurvey();
					panelRequest(PANEL_REQ_RFSTAT);
					persist = false;
					break;
				case 99:
					(void)rfRecoveryRequestHop(v);
					panelRequest(PANEL_REQ_RFSTAT);
					persist = false;
					break;
				case 101:
					if (v)
						(void)rfRecoveryRequestJournalBuilder();
					else
						rfRecoveryCancelJournalBuilder();
					panelRequest(PANEL_REQ_RFSTAT);
					persist = false;
					break;
				case 100: {
					static RfRecoveryStatus status;
					rfRecoveryStatusSnapshot(&status);
					for (uint8_t i = 0;
					     i < status.channelCount; i++) {
						if (status.channel[i].channel !=
						    v)
							continue;
						(void)saveRfStartupLastGoodChannel(
							v);
						break;
					}
					panelRequest(PANEL_REQ_RFSTAT);
					persist = false;
					break;
				}

				// Used to be g_landAll87, now g_isMachineInternal. Persisted to blob p[181].
				case 29:
					g_isMachineInternal = v ? 0xEE : 0;
					break;

				// Joy-Con 2 BLE pairing & L+R grip-binding triggers.
				case 102:
					if (v == 1u) {
						jc2TriggerPairing(true);
						jc2PulseGripLR(3000u);
					} else if (v == 2u) {
						jc2PulseGripLR(2500u);
					}
					persist = false;
					break;

				// Switch BLE console wake (jc2_wake): 1 = registration
				// excursion (Change Grip/Order), 2 = wake now. Mode-gated
				// inside -- the excursion borrows NRF_RADIO, which only
				// Switch Pro's pollRadioCoex hands over.
				case 103:
					if (v == 1u)
						jc2WakeRegisterStart(millis());
					else if (v == 2u)
						jc2WakeRequest(millis());
					persist = false;
					break;

				// Console-wake enable toggle; persisted in the Cfg tail.
				case 104:
					g_swWakeEn = v ? 1 : 0;
					break;

				// BLE config console enable (ble_console.h); it
				// persists itself. Turning it off over BLE drops
				// the link this command arrived on.
				case 105:
					bleConsoleSetEnable(v != 0);
					persist = false;
					break;
				}
				if (persist)
					saveCfg();
				if (!rfStatusOnly)
					panelRequest(PANEL_REQ_BLOB);
			} else if (op == 0x03) {
				uint8_t m = buf[1];
				if (modeValid(m) && !USBDevice.suspended()) {
					// best-effort status to the panel before the reboot; the SOF drain
					// sends it during the flush below (no blocking flush on loop()).
					panelRequest(PANEL_REQ_BLOB);
					usb_web.flush();
					// clean detach + reboot (releases held input on the outgoing device)
					modeSwitchReboot(m);
				}
			}
			memmove(buf, buf + need, n - need);
			n -= need;
		}
	}
}

void webusbPoll()
{
	static PanelRx rxUsb, rxBle;
	static uint8_t bleEpoch;

	s_car = CAR_USB;
	panelPump(rxUsb, panelNextUsb);

	// A new BLE link is a new browser: whatever the last one left half-sent
	// or still owed is not for this one.
	if (bleEpoch != bleConsoleEpoch()) {
		bleEpoch = bleConsoleEpoch();
		rxBle.n = 0;
		s_bleReq = 0;
	}
	s_car = CAR_BLE;
	panelPump(rxBle, bleConsoleRead);
	panelBleDrain();
	s_car = CAR_USB;
}
