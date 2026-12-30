#include "xbone_host.h"

#include <cstring>

#include "host/usbh.h"
#include "host/usbh_pvt.h"
#include "tusb.h"

namespace
{

constexpr uint8_t kSubclass = 0x47;
constexpr uint8_t kProtocol = 0xD0;

struct Pad {
	uint8_t dev_addr = 0;
	uint8_t itf_num = 0;
	uint8_t ep_in = 0, ep_out = 0;
	uint16_t in_size = 64, out_size = 64;
	bool configured = false;
	CFG_TUH_MEM_ALIGN uint8_t in_buf[64];
	CFG_TUH_MEM_ALIGN uint8_t out_buf[64];
};

Pad pad;

bool receive()
{
	if (!usbh_edpt_claim(pad.dev_addr, pad.ep_in))
		return false;
	if (!usbh_edpt_xfer(pad.dev_addr, pad.ep_in, pad.in_buf, pad.in_size)) {
		usbh_edpt_release(pad.dev_addr, pad.ep_in);
		return false;
	}
	return true;
}

bool drv_init()
{
	pad = Pad{};
	return true;
}

bool drv_deinit()
{
	return true;
}

bool drv_open(uint8_t rhport, uint8_t dev_addr,
	      const tusb_desc_interface_t *itf, uint16_t max_len)
{
	(void)rhport;
	TU_VERIFY(itf->bInterfaceClass == TUSB_CLASS_VENDOR_SPECIFIC &&
		  itf->bInterfaceSubClass == kSubclass &&
		  itf->bInterfaceProtocol == kProtocol);
	// Only the main GIP interface (number 0, two endpoints) and one controller at a time.
	TU_VERIFY(itf->bNumEndpoints >= 2 && itf->bAlternateSetting == 0);
	TU_VERIFY(pad.dev_addr == 0);

	Pad p{};
	p.dev_addr = dev_addr;
	p.itf_num = itf->bInterfaceNumber;
	const uint8_t *desc = reinterpret_cast<const uint8_t *>(itf);
	const uint8_t *end = desc + max_len;
	desc = tu_desc_next(desc);
	while (desc < end && (!p.ep_in || !p.ep_out)) {
		if (tu_desc_type(desc) == TUSB_DESC_ENDPOINT) {
			auto ep =
				reinterpret_cast<const tusb_desc_endpoint_t *>(
					desc);
			if (ep->bmAttributes.xfer == TUSB_XFER_INTERRUPT) {
				TU_ASSERT(tuh_edpt_open(dev_addr, ep));
				if (tu_edpt_dir(ep->bEndpointAddress) ==
				    TUSB_DIR_IN) {
					p.ep_in = ep->bEndpointAddress;
					p.in_size = tu_edpt_packet_size(ep);
				} else {
					p.ep_out = ep->bEndpointAddress;
					p.out_size = tu_edpt_packet_size(ep);
				}
			}
		}
		desc = tu_desc_next(desc);
	}
	TU_VERIFY(p.ep_in && p.ep_out);
	if (p.in_size > sizeof(p.in_buf))
		p.in_size = sizeof(p.in_buf);
	if (p.out_size > sizeof(p.out_buf))
		p.out_size = sizeof(p.out_buf);
	pad = p;
	return true;
}

bool drv_set_config(uint8_t dev_addr, uint8_t itf_num)
{
	if (dev_addr != pad.dev_addr || itf_num != pad.itf_num)
		return false;
	pad.configured = true;
	usbh_driver_set_config_complete(dev_addr, itf_num);
	xbone_host::on_mount(dev_addr);
	receive();
	return true;
}

bool drv_xfer_cb(uint8_t dev_addr, uint8_t ep_addr, xfer_result_t result,
		 uint32_t xferred)
{
	if (dev_addr != pad.dev_addr)
		return false;
	if (ep_addr == pad.ep_in) {
		if (result == XFER_RESULT_SUCCESS && xferred > 0)
			xbone_host::on_packet(dev_addr, pad.in_buf,
					      static_cast<uint16_t>(xferred));
		if (pad.configured)
			receive();
	} else if (ep_addr == pad.ep_out) {
		xbone_host::on_sent(dev_addr);
	}
	return true;
}

void drv_close(uint8_t dev_addr)
{
	if (dev_addr != pad.dev_addr)
		return;
	const bool was_configured = pad.configured;
	pad = Pad{};
	if (was_configured)
		xbone_host::on_unmount(dev_addr);
}

const usbh_class_driver_t kDriver = {
	.name = "XBONE",
	.init = drv_init,
	.deinit = drv_deinit,
	.open = drv_open,
	.set_config = drv_set_config,
	.xfer_cb = drv_xfer_cb,
	.close = drv_close,
};

} // namespace

extern "C" const usbh_class_driver_t *
usbh_app_driver_get_cb(uint8_t *driver_count)
{
	*driver_count = 1;
	return &kDriver;
}

namespace xbone_host
{

bool can_send()
{
	return pad.configured && !usbh_edpt_busy(pad.dev_addr, pad.ep_out);
}

bool send(const uint8_t *data, uint16_t len)
{
	if (!pad.configured || len == 0 || len > pad.out_size)
		return false;
	if (!usbh_edpt_claim(pad.dev_addr, pad.ep_out))
		return false;
	std::memcpy(pad.out_buf, data, len);
	if (!usbh_edpt_xfer(pad.dev_addr, pad.ep_out, pad.out_buf, len)) {
		usbh_edpt_release(pad.dev_addr, pad.ep_out);
		return false;
	}
	return true;
}

uint8_t address()
{
	return pad.configured ? pad.dev_addr : 0;
}

} // namespace xbone_host
