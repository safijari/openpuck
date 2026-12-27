// mode_xbox_series.cpp -- Xbox Series X|S controller (045E:0B12) MS-GIPUSB
// personality, enumerating as the genuine wired pad (gip_usb_desc.h)
#include "mode_xbox_series.h"
#include "gip_guard.h"
#include "gip_pad_tone.h"
#include "gip_proto.h"
#include "gip_usb_desc.h"
#include "triton.h"
#include "gamepad_util.h"
#include "config.h"
#include "haptics.h"
#include "bonds.h"
#include "identity.h"
#include "fault_diag.h"
#include "usb_tx.h"
#include "usb_app_drivers.h"
#include "usb_mount.h"
#include <Adafruit_TinyUSB.h>
#include <Arduino.h>
#include <string.h>

XboxSeriesController g_xboxSeriesCtl;

#define GIP_CONN_MS 1200u
#define GIP_RX_QLEN 8u
// haptics.cpp stops a rumble that is not refreshed within 2.5 s; a GIP rumble
// may run longer than that on one host packet
#define GIP_RUMBLE_REFRESH_MS 1000u

// This mode serves no BOS (and so no MS OS 2.0 set): a genuine pad has none.
// The core always defines the callback, for WebUSB.
extern "C" uint8_t const *__real_tud_descriptor_bos_cb(void);
extern "C" uint8_t const *__wrap_tud_descriptor_bos_cb(void)
{
	if (g_usbMode == MODE_XBOX_SERIES)
		return nullptr;
	return __real_tud_descriptor_bos_cb();
}

bool xboxSeriesVendorControlXfer(uint8_t rhport, uint8_t stage,
				 const tusb_control_request_t *request)
{
	if (!request || request->bmRequestType_bit.type != TUSB_REQ_TYPE_VENDOR)
		return false;
	const bool msos1 = request->bRequest == GIP_MSOS1_VENDOR &&
			   request->wIndex == 4;
	if (stage != CONTROL_STAGE_SETUP)
		return msos1;
	if (!msos1)
		return false;
	uint16_t len = request->wLength;
	if (len > sizeof(GIP_MS_OS_10_COMPAT))
		len = sizeof(GIP_MS_OS_10_COMPAT);
	return tud_control_xfer(rhport, request, (void *)GIP_MS_OS_10_COMPAT,
				len);
}

struct GipRxMsg {
	uint8_t len;
	uint8_t data[GIP_MAX_PACKET];
};

struct GipUsbState {
	volatile bool inUse;
	volatile int8_t bond;
	volatile bool outRearm;
	uint8_t rhport;
	// bAlternateSetting the host selected on IF0..IF2
	uint8_t alt[GIP_NUM_ITF];

	// Staged TX buffers (ctrl has priority over input reports)
	volatile bool ctrlTxPending;
	uint8_t ctrlTxLen;
	uint8_t ctrlTxBuf[GIP_MAX_PACKET];

	volatile bool inTxPending;
	uint8_t inTxLen;
	uint8_t inTxBuf[GIP_MAX_PACKET];

	CFG_TUD_MEM_ALIGN uint8_t dmaIn[GIP_MAX_PACKET];
	CFG_TUD_MEM_ALIGN uint8_t dmaOut[GIP_MAX_PACKET];
	// IF1 / IF2 OUT data is drained and dropped: the puck has no headset
	// jack, so it never announces the headset client that carries audio
	CFG_TUD_MEM_ALIGN uint8_t sinkAudio[GIP_AUDIO_OUT_SIZE];
	CFG_TUD_MEM_ALIGN uint8_t sinkBulk[64];

	GipRxMsg rxQ[GIP_RX_QLEN];
	volatile uint8_t rxHead;
	volatile uint8_t rxTail;
};

static GipUsbState g_gipUsb;
// Owned by the loop task alone (gipSyncSession)
static GipProto g_gipProto;
static GipGuard g_gipGuard;
static volatile uint32_t g_gipGeneration;
static volatile uint8_t g_gipStopBonds;

static void gipResetState(void)
{
	uint32_t pm = __get_PRIMASK();
	__disable_irq();
	if (g_gipUsb.inUse && g_gipUsb.bond >= 0)
		g_gipStopBonds |= (uint8_t)(1u << g_gipUsb.bond);
	g_gipGeneration++;
	memset(&g_gipUsb, 0, sizeof(g_gipUsb));
	g_gipUsb.bond = -1;
	__set_PRIMASK(pm);
}

static bool gip_deinit(void)
{
	gipResetState();
	return true;
}

static void gip_reset(uint8_t rhport)
{
	(void)rhport;
	gipResetState();
}

static uint16_t gip_open(uint8_t rhport, tusb_desc_interface_t const *itf,
			 uint16_t max_len)
{
	if (g_usbMode != MODE_XBOX_SERIES || !itf ||
	    max_len < sizeof(tusb_desc_interface_t))
		return 0;
	if (itf->bInterfaceClass != 0xFF || itf->bInterfaceSubClass != 0x47 ||
	    itf->bInterfaceProtocol != 0xD0 || itf->bAlternateSetting != 0 ||
	    itf->bInterfaceNumber >= GIP_NUM_ITF)
		return 0;

	// TinyUSB calls open() once per interface number, with every alternate
	// setting of it following: consume them all and open each endpoint
	// once (IF0's two alternates share 0x02 / 0x82).
	const uint8_t num = itf->bInterfaceNumber;
	const uint8_t *p = (const uint8_t *)itf;
	uint16_t pos = 0;
	const tusb_desc_endpoint_t *eps[4] = {};
	uint8_t neps = 0;
	while (pos + 2u <= max_len) {
		const uint8_t bl = p[pos], ty = p[pos + 1];
		if (bl < 2 || pos + bl > max_len)
			return 0;
		if (ty == TUSB_DESC_INTERFACE) {
			if (pos && p[pos + 2] != num)
				break;
		} else if (ty == TUSB_DESC_ENDPOINT) {
			const tusb_desc_endpoint_t *ep =
				(const tusb_desc_endpoint_t *)(p + pos);
			bool seen = false;
			for (uint8_t i = 0; i < neps; i++)
				seen |= eps[i]->bEndpointAddress ==
					ep->bEndpointAddress;
			if (!seen) {
				if (neps == 4)
					return 0;
				eps[neps++] = ep;
			}
		} else if (ty == TUSB_DESC_INTERFACE_ASSOCIATION) {
			break;
		}
		pos = (uint16_t)(pos + bl);
	}

	for (uint8_t i = 0; i < neps; i++) {
		if (!usbd_edpt_open(rhport, eps[i])) {
			while (i--)
				usbd_edpt_close(rhport,
						eps[i]->bEndpointAddress);
			return 0;
		}
	}
	g_gipUsb.rhport = rhport;
	g_gipUsb.alt[num] = 0;
	if (num == 0) {
		g_gipUsb.inUse = true;
		g_gipUsb.outRearm = !usbd_edpt_xfer(rhport, GIP_EP_DATA_OUT,
						    g_gipUsb.dmaOut,
						    sizeof(g_gipUsb.dmaOut));
	}
	return pos;
}

static void gipArmSinks(uint8_t rhport)
{
	if (g_gipUsb.alt[1] == 1 && !usbd_edpt_busy(rhport, GIP_EP_AUDIO_OUT))
		usbd_edpt_xfer(rhport, GIP_EP_AUDIO_OUT, g_gipUsb.sinkAudio,
			       sizeof(g_gipUsb.sinkAudio));
	if (g_gipUsb.alt[2] == 1 && !usbd_edpt_busy(rhport, GIP_EP_BULK_OUT))
		usbd_edpt_xfer(rhport, GIP_EP_BULK_OUT, g_gipUsb.sinkBulk,
			       sizeof(g_gipUsb.sinkBulk));
}

// SET_INTERFACE / GET_INTERFACE on IF0..IF2: alternates 0 and 1 are valid on
// every interface, as on the genuine pad
static bool gipAltRequest(uint8_t rhport, uint8_t stage,
			  const tusb_control_request_t *request)
{
	if (request->bmRequestType_bit.type != TUSB_REQ_TYPE_STANDARD ||
	    request->bmRequestType_bit.recipient != TUSB_REQ_RCPT_INTERFACE)
		return false;
	const uint8_t itf = tu_u16_low(request->wIndex);
	if (itf >= GIP_NUM_ITF)
		return false;
	if (request->bRequest == TUSB_REQ_GET_INTERFACE) {
		if (stage == CONTROL_STAGE_SETUP)
			return tud_control_xfer(rhport, request,
						&g_gipUsb.alt[itf], 1);
		return true;
	}
	if (request->bRequest != TUSB_REQ_SET_INTERFACE)
		return false;
	if (stage != CONTROL_STAGE_SETUP)
		return true;
	if (request->wValue > 1)
		return false;
	g_gipUsb.alt[itf] = (uint8_t)request->wValue;
	gipArmSinks(rhport);
	return tud_control_status(rhport, request);
}

static bool gip_xfer(uint8_t rhport, uint8_t ep, xfer_result_t result,
		     uint32_t length)
{
	if (!g_gipUsb.inUse || rhport != g_gipUsb.rhport)
		return false;
	if (ep == GIP_EP_AUDIO_OUT || ep == GIP_EP_BULK_OUT) {
		gipArmSinks(rhport);
		return true;
	}
	if (ep != GIP_EP_DATA_OUT)
		return true;
	if (result == XFER_RESULT_SUCCESS && length > 0) {
		uint8_t n = length > GIP_MAX_PACKET ? GIP_MAX_PACKET :
						      (uint8_t)length;
		uint8_t h = g_gipUsb.rxHead;
		uint8_t nx = (uint8_t)((h + 1u) % GIP_RX_QLEN);
		if (nx != g_gipUsb.rxTail) {
			g_gipUsb.rxQ[h].len = n;
			memcpy(g_gipUsb.rxQ[h].data, g_gipUsb.dmaOut, n);
			g_gipUsb.rxHead = nx;
		}
	}
	g_gipUsb.outRearm = !usbd_edpt_xfer(rhport, ep, g_gipUsb.dmaOut,
					    sizeof(g_gipUsb.dmaOut));
	return true;
}

static const usbd_class_driver_t g_gipDriver = {
#if CFG_TUSB_DEBUG >= 2
	.name = "XBOXGIP",
#endif
	.init = gipResetState,
	.deinit = gip_deinit,
	.reset = gip_reset,
	.open = gip_open,
	.control_xfer_cb = gipAltRequest,
	.xfer_cb = gip_xfer,
	.sof = NULL
};

const usbd_class_driver_t *xboxSeriesClassDriver(void)
{
	return &g_gipDriver;
}

namespace
{
class Adafruit_USBD_XboxSeries : public Adafruit_USBD_Interface {
    public:
	uint16_t getInterfaceDescriptor(uint8_t, uint8_t *buf,
					uint16_t bufsize) override
	{
		const uint16_t len = GIP_FUNC_DESC_LEN;
		if (!buf)
			return len;
		if (bufsize < len)
			return 0;
		// Fixed numbers, as on the genuine pad: setup() registers nothing
		// else in this mode, and xboxSeriesCheckBeforeAttach() refuses
		// any other layout before the host sees it.
		if (TinyUSBDevice.allocInterface(GIP_NUM_ITF) != 0)
			return 0;
		memcpy(buf, GIP_FUNC_DESC, len);
		return len;
	}
	bool begin()
	{
		return TinyUSBDevice.addInterface(*this);
	}
};
} // namespace

static Adafruit_USBD_XboxSeries g_xboxSeriesIf;

static void gipTxDrain(void)
{
	if (!tud_mounted() || !g_gipUsb.inUse)
		return;
	uint32_t gen = g_gipGeneration;
	uint8_t rhport = g_gipUsb.rhport;

	if (g_gipUsb.outRearm && !usbd_edpt_busy(rhport, GIP_EP_DATA_OUT) &&
	    usbd_edpt_claim(rhport, GIP_EP_DATA_OUT)) {
		g_gipUsb.outRearm = false;
		if (!usbd_edpt_xfer(rhport, GIP_EP_DATA_OUT, g_gipUsb.dmaOut,
				    sizeof(g_gipUsb.dmaOut))) {
			if (gen == g_gipGeneration)
				g_gipUsb.outRearm = true;
			usbd_edpt_release(rhport, GIP_EP_DATA_OUT);
		}
	}

	if (gen != g_gipGeneration || !g_gipUsb.inUse ||
	    (!g_gipUsb.ctrlTxPending && !g_gipUsb.inTxPending) ||
	    usbd_edpt_busy(rhport, GIP_EP_DATA_IN) ||
	    !usbd_edpt_claim(rhport, GIP_EP_DATA_IN))
		return;

	uint8_t len = 0;
	bool wasCtrl = false;
	uint32_t pm = __get_PRIMASK();
	__disable_irq();
	if (gen != g_gipGeneration) {
		__set_PRIMASK(pm);
		usbd_edpt_release(rhport, GIP_EP_DATA_IN);
		return;
	}
	if (g_gipUsb.ctrlTxPending) {
		len = g_gipUsb.ctrlTxLen;
		memcpy(g_gipUsb.dmaIn, g_gipUsb.ctrlTxBuf, len);
		g_gipUsb.ctrlTxPending = false;
		wasCtrl = true;
	} else if (g_gipUsb.inTxPending) {
		len = g_gipUsb.inTxLen;
		memcpy(g_gipUsb.dmaIn, g_gipUsb.inTxBuf, len);
		g_gipUsb.inTxPending = false;
	}
	__set_PRIMASK(pm);

	if (!len ||
	    !usbd_edpt_xfer(rhport, GIP_EP_DATA_IN, g_gipUsb.dmaIn, len)) {
		if (len) {
			pm = __get_PRIMASK();
			__disable_irq();
			if (gen == g_gipGeneration) {
				if (wasCtrl)
					g_gipUsb.ctrlTxPending = true;
				else
					g_gipUsb.inTxPending = true;
			}
			__set_PRIMASK(pm);
		}
		usbd_edpt_release(rhport, GIP_EP_DATA_IN);
	}
}

// Last 0x20 report staged for the host, so unchanged reports are not resent
// (MS-GIPUSB: input reports go out only when a field changes)
static uint8_t s_lastInput[GIP_MAX_PACKET];
static uint8_t s_lastInputLen;

// A bus reset arrives on the usbd task, possibly in the middle of a protocol
// step, so it only bumps the generation; the loop starts the protocol over
// here. Whatever the loop then stages is checked against the returned value.
static uint32_t gipSyncSession(void)
{
	static uint32_t s_gen;
	const uint32_t gen = g_gipGeneration;
	if (s_gen != gen) {
		uint8_t addr[6];
		gipDeriveId(g_unit, addr);
		gipProtoInit(&g_gipProto, addr, GIP_USB_VID, GIP_USB_PID);
		gipSerialDigits(g_gipProto.serial, g_unit);
		s_lastInputLen = 0;
		s_gen = gen;
	}
	return gen;
}

static bool gipRxPop(uint32_t gen, GipRxMsg *msg)
{
	uint32_t pm = __get_PRIMASK();
	__disable_irq();
	const uint8_t t = g_gipUsb.rxTail;
	const bool have = gen == g_gipGeneration && t != g_gipUsb.rxHead;
	if (have) {
		*msg = g_gipUsb.rxQ[t];
		g_gipUsb.rxTail = (uint8_t)((t + 1u) % GIP_RX_QLEN);
	}
	__set_PRIMASK(pm);
	return have;
}

static bool gipBondAlive(int slot, unsigned long now)
{
	return slot >= 0 && slot < NSLOT && g_slot[slot].used &&
	       g_connReplyMs[slot] && now - g_connReplyMs[slot] <= GIP_CONN_MS;
}

static void gipDisconnect(unsigned long now)
{
	uint32_t pm = __get_PRIMASK();
	__disable_irq();
	int slot = g_gipUsb.bond;
	const bool lost = slot >= 0 && !gipBondAlive(slot, now);
	if (lost) {
		g_gipStopBonds |= (uint8_t)(1u << slot);
		g_gipUsb.bond = -1;
		g_gipUsb.inTxPending = false;
	}
	__set_PRIMASK(pm);
	if (lost)
		gipProtoReleaseInput(&g_gipProto);
}

void XboxSeriesController::usbIdentity()
{
	USBDevice.setID(GIP_USB_VID, GIP_USB_PID);
	USBDevice.setVersion(GIP_USB_BCD);
	USBDevice.setDeviceVersion(GIP_USB_BCD_DEVICE);
	USBDevice.setManufacturerDescriptor("Microsoft");
	// the genuine iProduct; Windows names the device from its INF
	USBDevice.setProductDescriptor("Controller");
	// after setup()'s per-mode serial, which this replaces
	static char serial[29];
	gipBuildSerial(serial, g_unit);
	USBDevice.setSerialDescriptor(serial);
	USBDevice.setConfigurationAttribute(0xA0);
	USBDevice.setConfigurationMaxPower(GIP_USB_POWER_MA);
	// Adafruit exposes no class setter; its callback returns the mutable
	// descriptor. Identity is set only while detached.
	tusb_desc_device_t *dev =
		(tusb_desc_device_t *)tud_descriptor_device_cb();
	dev->bDeviceClass = GIP_DEV_CLASS;
	dev->bDeviceSubClass = GIP_DEV_SUBCLASS;
	dev->bDeviceProtocol = GIP_DEV_PROTOCOL;
}

void XboxSeriesController::begin()
{
	gipResetState();
	usbIdentity();
	g_xboxSeriesIf.begin();
	usbTxRegisterDrain(gipTxDrain);
}

void xboxSeriesBootGuard()
{
	uint8_t count = cfgExtRead(CFG_EXT_GIP_BOOTS);
	if (g_usbMode == MODE_XBOX_SERIES && g_persistMode) {
		if (gipGuardBoot(&count)) {
			g_usbMode = MODE_STEAM;
			applyActiveType();
		}
	} else if (count == 0 || count == 0xFF) {
		return;
	} else {
		count = 0;
	}
	cfgExtWrite(CFG_EXT_GIP_BOOTS, count);
	saveCfg();
}

void xboxSeriesCheckBeforeAttach()
{
	if (g_usbMode != MODE_XBOX_SERIES ||
	    gipUsbLayoutOk(tud_descriptor_device_cb(),
			   tud_descriptor_configuration_cb(0),
			   tud_descriptor_bos_cb(),
			   tud_descriptor_string_cb(0xEE, 0x0409)))
		return;
	g_usbMode = MODE_STEAM;
	saveCfg();
	faultDiagArmIntentionalReset();
	NVIC_SystemReset();
}

static void gipGuardTask(unsigned long now)
{
	const bool was = g_gipGuard.healthy;
	switch (gipGuardPoll(&g_gipGuard, tud_mounted() && !tud_suspended(),
			     g_gipProto.poweredOn, now)) {
	case GIP_GUARD_HEALTHY:
		if (!was && g_persistMode) {
			cfgExtWrite(CFG_EXT_GIP_BOOTS, 0);
			saveCfg();
		}
		break;
	case GIP_GUARD_FALLBACK:
		modeSwitchReboot(MODE_STEAM);
		break;
	default:
		break;
	}
}

// One GIP input state being put together
struct GipPad {
	uint8_t btn0, btn1;
	bool guide, share, lt, rt;
};

// Configurable button code (panel labels: types.ts, Xbox) -> GIP. Share is
// this controller's own button; 18 is Capture on the other types.
static void gipPress(GipPad *p, uint8_t code)
{
	static const uint8_t b0[4] = { GIP_BTN_A, GIP_BTN_B, GIP_BTN_X,
				       GIP_BTN_Y };
	static const uint8_t b1[4] = { GIP_BTN_LB, GIP_BTN_RB, GIP_BTN_L3,
				       GIP_BTN_R3 };
	if (code >= 1 && code <= 4)
		p->btn0 |= b0[code - 1];
	else if (code >= 5 && code <= 8)
		p->btn1 |= b1[code - 5];
	else if (code == 9)
		p->btn0 |= GIP_BTN_VIEW;
	else if (code == 10)
		p->btn0 |= GIP_BTN_MENU;
	else if (code == 11)
		p->guide = true;
	else if (code >= 12 && code <= 15)
		p->btn1 |= (uint8_t)(GIP_BTN_DUP << (code - 12));
	else if (code == 18)
		p->share = true;
	else if (code == 19)
		p->lt = true;
	else if (code == 20)
		p->rt = true;
}

static void gipBuildAndStageInput(uint8_t slot, uint32_t gen, const uint8_t *r)
{
	// a neutral report still to go out would undo this one
	if (!g_gipProto.poweredOn || g_gipProto.neutralInputPending)
		return;
	// Steam Controller button -> code; TB_VIEW is the physical Menu / Start
	// side, TB_MENU the View / Back side (triton.h)
	const struct {
		uint32_t tb;
		uint8_t code;
	} map[] = {
		{ TB_A, (uint8_t)(g_abSwap ? 2 : 1) },
		{ TB_B, (uint8_t)(g_abSwap ? 1 : 2) },
		{ TB_X, (uint8_t)(g_abSwap ? 4 : 3) },
		{ TB_Y, (uint8_t)(g_abSwap ? 3 : 4) },
		{ TB_LB, 5 },
		{ TB_RB, 6 },
		{ TB_L3, 7 },
		{ TB_R3, 8 },
		{ TB_MENU, 9 },
		{ TB_VIEW, 10 },
		{ TB_STEAM, 11 },
		{ TB_DUP, 12 },
		{ TB_DDN, 13 },
		{ TB_DLF, 14 },
		{ TB_DRT, 15 },
		{ TB_L2, 19 },
		{ TB_R2, 20 },
		{ TB_L4, g_back[0] },
		{ TB_R4, g_back[1] },
		{ TB_L5, g_back[2] },
		{ TB_R5, g_back[3] },
		{ TB_QAM, g_qamMap },
	};
	const uint32_t b = btnsOf(r);
	GipPad p = {};
	for (const auto &m : map)
		if (b & m.tb)
			gipPress(&p, m.code);

	// Guide button uses dedicated GIP 0x07 system packet on edge
	if (p.guide != g_gipProto.guideState) {
		g_gipProto.guideState = p.guide;
		g_gipProto.guidePending = true;
	}

	const uint16_t lt10 =
		p.lt ? 1023u : (uint16_t)(trigU8(u16off(r, 4)) * 1023u / 255u);
	const uint16_t rt10 =
		p.rt ? 1023u : (uint16_t)(trigU8(u16off(r, 6)) * 1023u / 255u);
	int16_t lx = (int16_t)s16off(r, 8), ly = (int16_t)s16off(r, 10),
		rx = (int16_t)s16off(r, 12), ry = (int16_t)s16off(r, 14);
	padStickBlend(b, (int16_t)s16off(r, 16), (int16_t)s16off(r, 18),
		      (int16_t)s16off(r, 22), (int16_t)s16off(r, 24), &lx, &ly,
		      &rx, &ry);

	uint8_t pkt[GIP_MAX_PACKET];
	g_gipProto.nowUs = micros();
	const uint8_t len = gipBuildInputReport(&g_gipProto, pkt, p.btn0,
						p.btn1, lt10, rt10, lx, ly, rx,
						ry, p.share);
	// Byte 2 is the sequence number, which always differs; the clock
	// stamps change every report and are not state
	if (!g_gipProto.inputResend && len == s_lastInputLen &&
	    memcmp(pkt + 3, s_lastInput + 3, 1u + GIP_SERIES_STAMP_AT) == 0)
		return;
	g_gipProto.inputResend = false;
	g_gipProto.inputChangeUs = g_gipProto.nowUs;
	gipStampInput(&g_gipProto, pkt);
	memcpy(s_lastInput, pkt, len);
	s_lastInputLen = len;

	uint32_t pm = __get_PRIMASK();
	__disable_irq();
	if (g_gipGeneration == gen && g_gipUsb.bond == slot) {
		memcpy(g_gipUsb.inTxBuf, pkt, len);
		g_gipUsb.inTxLen = len;
		g_gipUsb.inTxPending = true;
	}
	__set_PRIMASK(pm);
}

void XboxSeriesController::onReport45(int slot, const uint8_t *rep, bool fresh,
				      uint8_t bodyTlen)
{
	if (slot < 0 || slot >= NSLOT || !rep || bodyTlen < 26 ||
	    (rep[0] != 0x45 && rep[0] != 0x42))
		return;
	unsigned long now = millis();
	const uint32_t gen = gipSyncSession();
	gipDisconnect(now);
	uint32_t pm = __get_PRIMASK();
	__disable_irq();
	// rf_link injects a synthetic neutral after 300 ms of silence: it may
	// release input, but must not select a controller that is gone
	if (g_gipUsb.inUse && g_gipUsb.bond < 0 && fresh &&
	    gipBondAlive(slot, now) && now - g_connReplyMs[slot] < 300u) {
		g_gipUsb.bond = (int8_t)slot;
	}
	bool selected = g_gipUsb.bond == slot;
	__set_PRIMASK(pm);
	if (selected)
		gipBuildAndStageInput((uint8_t)slot, gen, rep);
}

// The impulse triggers, on the trackpads of controller `slot` (-1: none)
static void gipPadTones(int slot, uint8_t lt, uint8_t rt, unsigned long now)
{
	static GipPadTone s_tone[2];
	static int s_slot = -1;
	if (slot != s_slot) {
		// what the previous controller still plays ends by itself
		memset(s_tone, 0, sizeof(s_tone));
		s_slot = slot;
	}
	if (slot < 0)
		return;
	const bool ok = g_rumble && g_hapticRelay && !haptic82Blocked(slot) &&
			!USBDevice.suspended();
	const uint8_t amp[2] = { lt, rt };
	for (uint8_t side = 0; side < 2; side++) {
		uint8_t p[GIP_TONE_LEN];
		if (gipPadToneTick(&s_tone[side], side, ok ? amp[side] : 0,
				   g_rumbleScale, now, p))
			relayEnqueue(0x83, p, sizeof(p), true, (uint8_t)slot);
	}
}

void XboxSeriesController::task()
{
	unsigned long now = millis();
	const uint32_t gen = gipSyncSession();
	gipDisconnect(now);
	gipGuardTask(now);

	// Stop rumble on any bond that dropped out
	uint32_t pm = __get_PRIMASK();
	__disable_irq();
	uint8_t stops = g_gipStopBonds;
	g_gipStopBonds = 0;
	int slot = g_gipUsb.bond;
	__set_PRIMASK(pm);
	for (uint8_t s = 0; s < NSLOT; s++) {
		if (stops & (1u << s))
			hapticSteamRumble(0, 0, s);
	}

	if (!tud_mounted() || !g_gipUsb.inUse)
		return;

	// Drain host->device GIP packets one-by-one while no pending reply/ACK
	// would be overwritten (back-to-back host commands each get their ACK).
	GipRxMsg msg;
	while (!gipProtoReplyPending(&g_gipProto) && gipRxPop(gen, &msg)) {
		g_gipProto.nowUs = micros();
		gipProtoOnRx(&g_gipProto, msg.data, msg.len, now);
	}

	// Stage next pending control packet (ACK / Identify chunk / Guide / Arrival)
	if (!g_gipUsb.ctrlTxPending) {
		uint8_t pkt[GIP_MAX_PACKET];
		g_gipProto.nowUs = micros();
		uint8_t len = gipProtoNextCtrlTx(&g_gipProto, pkt, now);
		if (len) {
			pm = __get_PRIMASK();
			__disable_irq();
			if (g_gipGeneration == gen) {
				memcpy(g_gipUsb.ctrlTxBuf, pkt, len);
				g_gipUsb.ctrlTxLen = len;
				g_gipUsb.ctrlTxPending = true;
			}
			__set_PRIMASK(pm);
		}
	}

	// Advance the four rumble envelopes (LM, RM, LT, RT): the main motors
	// play on the grips, the trigger motors on the trackpads
	static unsigned long s_sentMs;
	static bool s_gripsOn;
	uint8_t m[4];
	const bool grips = gipRumbleTick(&g_gipProto.rumble, now, m) &&
			   (m[0] || m[1] || s_gripsOn);
	const bool send = grips || ((m[0] || m[1]) &&
				    now - s_sentMs >= GIP_RUMBLE_REFRESH_MS);
	const bool alive = slot >= 0 && gipBondAlive(slot, now);
	if (send && alive) {
		s_sentMs = now;
		s_gripsOn = m[0] || m[1];
		hapticSteamRumble((uint16_t)(m[0] * 65535u / 100u),
				  (uint16_t)(m[1] * 65535u / 100u),
				  (uint8_t)slot);
	}
	gipPadTones(alive ? slot : -1, m[2], m[3], now);
}
