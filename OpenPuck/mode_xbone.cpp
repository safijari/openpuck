// mode_xbone.cpp -- SeriousPuck: wired Xbox One / Series controller (see mode_xbone.h).
//
// USB: one vendor interface (class 0xFF, subclass 0x47, protocol 0xD0) with an interrupt IN and OUT
// endpoint of 64 bytes, as a third-party wired Xbox One pad (PDP 0E6F:02A4, the identity GP2040-CE
// uses). The GIP protocol (announce, descriptor, auth relay, input reports) is
// seriouspuck::GipDevice.
//
// Contexts: the OUT transfer callback runs on the usbd task and only copies packets into a ring.
// Everything else (GipDevice, the UART link, the IN endpoint) runs in loop(): the IN side from the
// usb_tx drain, the rest from task().
// Only in the SeriousPuck XS build (make xs-nrf): needs the XIAO stack.
#if SERIOUSPUCK
#include "mode_xbone.h"

#include <Adafruit_TinyUSB.h>
#include <Arduino.h>
#include <nrf_gpio.h>
#include <string.h>

#include "bonds.h"
#include "config.h"
#include "haptics.h"
#include "src/seriouspuck/gip.hpp"
#include "src/seriouspuck/kbm.hpp"
#include "src/seriouspuck/mapper.hpp"
#include "seriouspuck_link.h"
#include "triton.h"
#include "usb_tx.h"
#include "xs_config.h"

namespace sp = seriouspuck;

XboneController g_xboneCtl;

static constexpr unsigned long kLinkTimeoutMs = 300; // same as anySlotLinkUp()
static constexpr unsigned long kReconnectGapMs = 250;
static constexpr unsigned long kHelloPeriodMs = 1000;

// XIAO nRF52840 RGB LED, active low. OpenPuck's own status LED is on the Feather pins, so these
// are free; on other boards they are unconnected pads.
static const uint32_t kLedRed = NRF_GPIO_PIN_MAP(0, 26);
static const uint32_t kLedGreen = NRF_GPIO_PIN_MAP(0, 30);
static const uint32_t kLedBlue = NRF_GPIO_PIN_MAP(0, 6);

static sp::GipDevice s_gip;
static sp::Mapper s_mapper;
static sp::KeyboardMouse s_kbm;
static sp::XboxState s_state{}; // combined output, read by the IN drain
static sp::XboxState s_pad{}; // the real controller behind the bridge
static bool s_padGuide = false;
static uint8_t s_hostFlags = 0;
static int s_slot = -1; // bond slot feeding the mapper
static bool s_detached = false;
static unsigned long s_detachMs = 0;
static unsigned long s_helloMs = 0;
static uint32_t s_cfgGen = 0xFFFFFFFF;
static uint8_t s_authState = XB_AUTH_NO_BRIDGE;

// ---- USB class driver ---------------------------------------------------------------------------

struct OutPacket {
	uint8_t len;
	uint8_t data[64];
};
static constexpr uint8_t kOutRing = 8;

struct XbState {
	volatile bool open;
	volatile bool resetPending;
	volatile bool outRearm;
	uint8_t rhport, epIn, epOut;
	CFG_TUD_MEM_ALIGN uint8_t inBuf[64];
	CFG_TUD_MEM_ALIGN uint8_t outBuf[64];
	OutPacket ring[kOutRing];
	volatile uint8_t head, tail; // head: usbd task writes, tail: loop reads
};
static XbState g_xb;
// From the config descriptor we built.
static uint8_t s_cfgEpIn = 0x81, s_cfgEpOut = 0x01;

static void xbClear()
{
	uint32_t pm = __get_PRIMASK();
	__disable_irq();
	g_xb.open = false;
	g_xb.outRearm = false;
	g_xb.head = g_xb.tail = 0;
	__set_PRIMASK(pm);
}

static void xb_init(void)
{
	xbClear();
}
static bool xb_deinit(void)
{
	xbClear();
	return true;
}
static void xb_reset(uint8_t rhport)
{
	(void)rhport;
	xbClear();
}

static uint16_t xb_open(uint8_t rhport, tusb_desc_interface_t const *itf,
			uint16_t max_len)
{
	if (g_usbMode != MODE_XBONE || !itf ||
	    itf->bInterfaceClass != TUSB_CLASS_VENDOR_SPECIFIC ||
	    itf->bInterfaceSubClass != 0x47 || itf->bInterfaceProtocol != 0xD0)
		return 0;
	const uint16_t len = sizeof(tusb_desc_interface_t) +
			     itf->bNumEndpoints * sizeof(tusb_desc_endpoint_t);
	if (max_len < len)
		return 0;
	const uint8_t *p = tu_desc_next(itf);
	uint8_t epIn = 0, epOut = 0;
	for (int i = 0; i < itf->bNumEndpoints; i++, p = tu_desc_next(p)) {
		const tusb_desc_endpoint_t *ep =
			(const tusb_desc_endpoint_t *)p;
		if (tu_desc_type(p) != TUSB_DESC_ENDPOINT ||
		    !usbd_edpt_open(rhport, ep))
			return 0;
		if (tu_edpt_dir(ep->bEndpointAddress) == TUSB_DIR_IN)
			epIn = ep->bEndpointAddress;
		else
			epOut = ep->bEndpointAddress;
	}
	if (!epIn || !epOut)
		return 0;
	g_xb.rhport = rhport;
	g_xb.epIn = epIn;
	g_xb.epOut = epOut;
	g_xb.head = g_xb.tail = 0;
	g_xb.open = true;
	g_xb.resetPending = true; // the console starts over: announce again
	g_xb.outRearm =
		!usbd_edpt_xfer(rhport, epOut, g_xb.outBuf, sizeof g_xb.outBuf);
	return len;
}

static bool xb_ctrl(uint8_t rhport, uint8_t stage,
		    tusb_control_request_t const *request)
{
	(void)rhport;
	(void)stage;
	(void)request;
	return false; // no class requests on this interface
}

static bool xb_xfer(uint8_t rhport, uint8_t ep, xfer_result_t result,
		    uint32_t length)
{
	if (!g_xb.open || rhport != g_xb.rhport)
		return false;
	if (ep == g_xb.epIn)
		return true;
	if (ep != g_xb.epOut)
		return false;
	if (result == XFER_RESULT_SUCCESS && length > 0) {
		const uint8_t next = (g_xb.head + 1) % kOutRing;
		if (next != g_xb.tail) {
			OutPacket &o = g_xb.ring[g_xb.head];
			o.len = length > sizeof o.data ? sizeof o.data :
							 (uint8_t)length;
			memcpy(o.data, g_xb.outBuf, o.len);
			g_xb.head = next;
		}
	}
	g_xb.outRearm =
		!usbd_edpt_xfer(rhport, ep, g_xb.outBuf, sizeof g_xb.outBuf);
	return true;
}

static const usbd_class_driver_t g_xbDriver = {
#if CFG_TUSB_DEBUG >= 2
	.name = "XBONE",
#endif
	.init = xb_init,
	.deinit = xb_deinit,
	.reset = xb_reset,
	.open = xb_open,
	.control_xfer_cb = xb_ctrl,
	.xfer_cb = xb_xfer,
	.sof = NULL
};

const usbd_class_driver_t *xboneClassDriver(void)
{
	return &g_xbDriver;
}

class Adafruit_USBD_Xbone : public Adafruit_USBD_Interface {
    public:
	static constexpr uint16_t kLen = 9 + 7 + 7;
	uint16_t getInterfaceDescriptor(uint8_t itfnum, uint8_t *buf,
					uint16_t bufsize) override
	{
		if (!buf)
			return kLen;
		if (bufsize < kLen)
			return 0;
		(void)itfnum;
		const uint8_t itf = TinyUSBDevice.allocInterface(1);
		s_cfgEpIn = TinyUSBDevice.allocEndpoint(TUSB_DIR_IN);
		s_cfgEpOut = TinyUSBDevice.allocEndpoint(TUSB_DIR_OUT);
		const uint8_t desc[kLen] = {
			9,
			TUSB_DESC_INTERFACE,
			itf,
			0,
			2,
			0xFF,
			0x47,
			0xD0,
			0,
			7,
			TUSB_DESC_ENDPOINT,
			s_cfgEpIn,
			TUSB_XFER_INTERRUPT,
			64,
			0,
			1,
			7,
			TUSB_DESC_ENDPOINT,
			s_cfgEpOut,
			TUSB_XFER_INTERRUPT,
			64,
			0,
			1,
		};
		memcpy(buf, desc, kLen);
		return kLen;
	}
	bool begin()
	{
		return TinyUSBDevice.addInterface(*this);
	}
};
static Adafruit_USBD_Xbone g_xboneItf;

// ---- Microsoft OS 1.0 descriptors (Windows only)
// ---------------------------------------------------

static constexpr uint8_t kMsVendorCode = 0x20;

const uint16_t *xboneStringDescriptor(uint8_t index)
{
	if (index != 0xEE)
		return nullptr;
	static const char sig[] = "MSFT100";
	static uint16_t desc[1 + 8];
	desc[0] = (TUSB_DESC_STRING << 8) | sizeof desc;
	for (int i = 0; i < 7; i++)
		desc[1 + i] = (uint8_t)sig[i];
	desc[8] = kMsVendorCode; // bMS_VendorCode, bPad 0
	return desc;
}

bool xboneVendorControlXfer(uint8_t rhport, uint8_t stage,
			    const tusb_control_request_t *request)
{
	// Extended compat ID "XGIP10" for interface 0.
	static const uint8_t compat[40] = {
		40, 0, 0, 0, 0x00, 0x01, 0x04, 0x00, 1,	  0,   0, 0, 0, 0,
		0,  0, 0, 1, 'X',  'G',	 'I',  'P',  '1', '0', 0, 0, 0, 0,
		0,  0, 0, 0, 0,	   0,	 0,    0,    0,	  0,   0, 0,
	};
	if (request->bRequest != kMsVendorCode || request->wIndex != 0x0004 ||
	    request->bmRequestType_bit.direction != TUSB_DIR_IN)
		return false;
	if (stage != CONTROL_STAGE_SETUP)
		return true;
	return tud_control_xfer(rhport, request, (void *)compat,
				request->wLength < sizeof compat ?
					request->wLength :
					sizeof compat);
}

// ---- Loop side ----------------------------------------------------------------------------------

// Runs from usbTxPump() in loop(): console packets in, the next packet for the console out.
static void xbDrain(void)
{
	if (!tud_mounted() || !g_xb.open)
		return;
	const uint8_t rhport = g_xb.rhport;
	if (g_xb.outRearm && !usbd_edpt_busy(rhport, g_xb.epOut) &&
	    usbd_edpt_claim(rhport, g_xb.epOut)) {
		g_xb.outRearm = false;
		if (!usbd_edpt_xfer(rhport, g_xb.epOut, g_xb.outBuf,
				    sizeof g_xb.outBuf)) {
			g_xb.outRearm = true;
			usbd_edpt_release(rhport, g_xb.epOut);
		}
	}
	const uint32_t now = millis();
	if (g_xb.resetPending) {
		g_xb.resetPending = false;
		s_gip.reset(now);
	}
	while (g_xb.tail != g_xb.head) {
		const OutPacket &o = g_xb.ring[g_xb.tail];
		s_gip.on_console_packet(o.data, o.len);
		g_xb.tail = (g_xb.tail + 1) % kOutRing;
	}
	s_gip.tick(now);
	if (usbd_edpt_busy(rhport, g_xb.epIn) ||
	    !usbd_edpt_claim(rhport, g_xb.epIn))
		return;
	const sp::GipPacket *p = s_gip.next(now, s_state);
	if (!p) {
		usbd_edpt_release(rhport, g_xb.epIn);
		return;
	}
	memcpy(g_xb.inBuf, p->data, p->len);
	if (usbd_edpt_xfer(rhport, g_xb.epIn, g_xb.inBuf, p->len))
		s_gip.sent(now);
	else
		usbd_edpt_release(rhport, g_xb.epIn);
}

static void onBridgePacket(const sp::Packet &p)
{
	switch (p.type) {
	case sp::MessageType::GipFromPad: {
		bool guide;
		sp::XboxState pad;
		if (sp::parse_input_report(p.gip.data, p.gip.len, pad))
			s_pad = pad;
		else if (sp::parse_guide(p.gip.data, p.gip.len, guide))
			s_padGuide = guide;
		else
			s_gip.on_pad_packet(p.gip.data, p.gip.len);
		break;
	}
	case sp::MessageType::HostStatus: {
		const uint8_t lost = s_hostFlags & ~p.host.flags;
		s_hostFlags = p.host.flags;
		if (lost & sp::PadMounted) {
			s_pad = sp::XboxState{};
			s_padGuide = false;
		}
		if (lost & sp::KeyboardMounted)
			s_kbm.keyboard_lost();
		if (lost & sp::MouseMounted)
			s_kbm.mouse_lost();
		break;
	}
	case sp::MessageType::Keyboard:
		s_kbm.keyboard(p.keyboard);
		break;
	case sp::MessageType::Mouse:
		s_kbm.mouse(p.mouse);
		break;
	default:
		break;
	}
}

static uint32_t steamButtons(uint32_t tb)
{
	struct Pair {
		uint32_t tb, sp;
	};
	static const Pair kMap[] = {
		{ TB_A, sp::A },
		{ TB_B, sp::B },
		{ TB_X, sp::X },
		{ TB_Y, sp::Y },
		{ TB_LB, sp::LB },
		{ TB_RB, sp::RB },
		{ TB_L3, sp::L3 },
		{ TB_R3, sp::R3 },
		// TB_VIEW is the Start-side button (triton.h)
		{ TB_VIEW, sp::Menu },
		{ TB_MENU, sp::View },
		{ TB_DUP, sp::DpadUp },
		{ TB_DDN, sp::DpadDown },
		{ TB_DLF, sp::DpadLeft },
		{ TB_DRT, sp::DpadRight },
		{ TB_L4, sp::L4 },
		{ TB_L5, sp::L5 },
		{ TB_R4, sp::R4 },
		{ TB_R5, sp::R5 },
		{ TB_LPADC, sp::LPadClick },
		{ TB_RPADC, sp::RPadClick },
		{ TB_LPADT, sp::LPadTouch },
		{ TB_RPADT, sp::RPadTouch },
		{ TB_L2, sp::LTClick },
		{ TB_R2, sp::RTClick },
		{ TB_STEAM, sp::Guide },
	};
	uint32_t out = 0;
	for (const Pair &p : kMap)
		if (tb & p.tb)
			out |= p.sp;
	return out;
}

static sp::Input fromPuck(const PuckInput &in)
{
	sp::Input out;
	out.buttons = steamButtons(in.buttons);
	out.lx = in.lx;
	out.ly = in.ly;
	out.rx = in.rx;
	out.ry = in.ry;
	out.lt = (uint16_t)(in.lt * 257u);
	out.rt = (uint16_t)(in.rt * 257u);
	out.lpad_x = in.lpx;
	out.lpad_y = in.lpy;
	out.rpad_x = in.rpx;
	out.rpad_y = in.rpy;
	out.gyro_x = in.gx;
	out.gyro_y = in.gy;
	out.gyro_z = in.gz;
	out.accel_x = in.ax;
	out.accel_y = in.ay;
	out.accel_z = in.az;
	out.timestamp_us = in.imuTimestampUs;
	return out;
}

static bool slotAlive(int s, unsigned long now)
{
	return s >= 0 && s < NSLOT && g_slot[s].used &&
	       now - g_connReplyMs[s] < kLinkTimeoutMs;
}

void XboneController::usbIdentity()
{
	USBDevice.setID(0x0E6F, 0x02A4);
	USBDevice.setVersion(0x0200);
	USBDevice.setDeviceVersion(0x0101);
	USBDevice.setManufacturerDescriptor("SeriousPuck");
	USBDevice.setProductDescriptor("SeriousPuck (Xbox One)");
	USBDevice.setConfigurationAttribute(0xA0);
	USBDevice.setConfigurationMaxPower(500);
	tusb_desc_device_t *device =
		(tusb_desc_device_t *)tud_descriptor_device_cb();
	device->bDeviceClass = 0xFF;
	device->bDeviceSubClass = 0xFF;
	device->bDeviceProtocol = 0xFF;
}

void XboneController::begin()
{
	xbClear();
	usbIdentity();
	g_xboneItf.begin();
	usbTxRegisterDrain(xbDrain);
	spLinkSetHandler(onBridgePacket);
	for (uint32_t pin : { kLedRed, kLedGreen, kLedBlue }) {
		nrf_gpio_pin_set(pin);
		nrf_gpio_cfg_output(pin);
	}
}

uint8_t xboneAuthState()
{
	return s_authState;
}

static void ledShow(unsigned long now)
{
	const bool blink = (now / 250) & 1;
	bool r = false, g = false, b = false;
	switch (s_authState) {
	case XB_AUTH_NO_BRIDGE:
		r = blink;
		break;
	case XB_AUTH_NO_PAD:
		r = true;
		break;
	case XB_AUTH_PAD_READY:
		b = true;
		break;
	case XB_AUTH_DONE:
		g = true;
		break;
	}
	nrf_gpio_pin_write(kLedRed, !r);
	nrf_gpio_pin_write(kLedGreen, !g);
	nrf_gpio_pin_write(kLedBlue, !b);
}

void XboneController::onReport45(int slot, const uint8_t *rep, bool fresh,
				 uint8_t bodyTlen)
{
	(void)rep;
	(void)bodyTlen;
	if (!fresh || slot < 0 || slot >= NSLOT)
		return;
	const unsigned long now = millis();
	// first live controller drives the mapper
	if (!slotAlive(s_slot, now))
		s_slot = slot;
	if (slot == s_slot)
		s_mapper.push(fromPuck(g_in[slot]), micros());
}

void XboneController::task()
{
	const unsigned long now = millis();
	const uint32_t nowUs = micros();

	if (s_cfgGen != xsConfigGeneration()) {
		s_cfgGen = xsConfigGeneration();
		s_mapper.set_config(xsConfig().mapper());
		s_kbm.set_config(xsConfig().kbm());
		s_gip.set_forward_rumble(xsConfig().rumble_to_pad());
	}

	// USB reconnect asked for by GipDevice (console tried auth before the controller was ready)
	if (s_detached && now - s_detachMs >= kReconnectGapMs) {
		s_detached = false;
		USBDevice.attach();
	}
	if (s_gip.take_reconnect_request() && !s_detached) {
		USBDevice.detach();
		s_detached = true;
		s_detachMs = now;
	}

	// bridge
	if (!spLinkBridgeAlive() && now - s_helloMs >= kHelloPeriodMs) {
		s_helloMs = now;
		spLinkSendCommand(sp::BridgeCommand::Hello);
	}
	if (!spLinkBridgeAlive() && s_hostFlags) {
		sp::Packet gone;
		gone.type = sp::MessageType::HostStatus;
		// releases everything the bridge's devices held
		onBridgePacket(gone);
	}
	const bool padReady = spLinkBridgeAlive() &&
			      (s_hostFlags & sp::PadReady);
	s_gip.set_pad_ready(padReady);
	s_authState = !spLinkBridgeAlive()   ? XB_AUTH_NO_BRIDGE :
		      !padReady		     ? XB_AUTH_NO_PAD :
		      s_gip.auth_completed() ? XB_AUTH_DONE :
					       XB_AUTH_PAD_READY;
	ledShow(now);
	auto &toPad = s_gip.to_pad();
	while (!toPad.empty()) {
		sp::Packet p;
		p.type = sp::MessageType::GipToPad;
		p.gip.len = toPad.front().len;
		memcpy(p.gip.data, toPad.front().data, p.gip.len);
		// UART queue full: the rest goes next loop
		if (!spLinkSend(p))
			break;
		toPad.pop();
	}

	// output = Steam Controller (mapper) + keyboard/mouse + real controller
	sp::XboxState pad = s_pad;
	if (s_padGuide)
		pad.buttons |= sp::XboxGuide;
	s_state = sp::combine(
		sp::combine(s_mapper.map(nowUs), s_kbm.update(nowUs)), pad);

	// rumble from the console -> the Steam Controller
	if (s_gip.rumble_changed()) {
		const sp::GipRumble r = s_gip.take_rumble();
		if (g_rumble && slotAlive(s_slot, now))
			hapticSteamRumble(
				(uint16_t)((r.left > 100 ? 100 : r.left) *
					   655u),
				(uint16_t)((r.right > 100 ? 100 : r.right) *
					   655u),
				(uint8_t)s_slot);
	}
}

#endif // SERIOUSPUCK
