// SeriousPuck USB host bridge (XIAO RP2040).
//
// The nRF52840 is the controller the Xbox sees. This board gives it what the nRF cannot do itself:
//  - a real Xbox One / Series controller on the USB host port, started by seriouspuck::GipHost,
//    whose answers to the console's authentication are relayed over UART (GipToPad / GipFromPad);
//  - a USB keyboard and mouse (boot protocol), sent as Keyboard / Mouse frames.
//
// Wiring (stacked XIAO boards): RP D2 (GP28, TX) -> nRF D2 (RX), RP D3 (GP29, RX) <- nRF D3 (TX),
// 5V and GND shared. The devices plug into the RP2040's USB-C through an OTG adapter or hub.
#include <cstring>

#include "hardware/irq.h"
#include "hardware/uart.h"
#include "pico/bootrom.h"
#include "pico/stdlib.h"
#include "seriouspuck/gip.hpp"
#include "seriouspuck/protocol.hpp"
#include "tusb.h"
#include "xbone_host.h"

using namespace seriouspuck;

namespace
{

#if SP_UART_D6D7
constexpr uint kTxPin = 0; // D6
constexpr uint kRxPin = 1; // D7
#else
constexpr uint kTxPin = 28; // D2
constexpr uint kRxPin = 29; // D3
#endif
uart_inst_t *const kUart = uart0;
constexpr uint32_t kStatusPeriodMs = 1000;
constexpr uint32_t kMousePeriodUs = 1000;

// ---- UART link ------------------------------------------------------------------------------

// RX ring filled by the UART interrupt; the main loop decodes it.
constexpr uint32_t kRxSize = 1024;
volatile uint8_t rx_ring[kRxSize];
volatile uint32_t rx_head = 0;
volatile uint32_t rx_tail = 0;

void on_uart_rx()
{
	while (uart_is_readable(kUart)) {
		const uint8_t byte =
			static_cast<uint8_t>(uart_get_hw(kUart)->dr);
		const uint32_t next = (rx_head + 1) % kRxSize;
		if (next != rx_tail) {
			rx_ring[rx_head] = byte;
			rx_head = next;
		}
	}
}

void uart_setup()
{
	uart_init(kUart, kDefaultBaud);
	gpio_set_function(kTxPin, GPIO_FUNC_UART);
	gpio_set_function(kRxPin, GPIO_FUNC_UART);
	gpio_pull_up(kRxPin); // idle high while the nRF boots
	uart_set_format(kUart, 8, 1, UART_PARITY_NONE);
	uart_set_fifo_enabled(kUart, true);
	irq_set_exclusive_handler(UART0_IRQ, on_uart_rx);
	irq_set_enabled(UART0_IRQ, true);
	uart_set_irq_enables(kUart, true, false);
}

uint16_t tx_sequence = 0;

void send(Packet &p)
{
	uint8_t frame[kMaxEncodedFrame];
	p.sequence = tx_sequence++;
	const std::size_t n = encode(p, frame, sizeof(frame));
	if (n)
		uart_write_blocking(kUart, frame, n);
}

// ---- State ----------------------------------------------------------------------------------

GipHost gip;
Decoder decoder;

uint8_t keyboard_addr = 0, keyboard_idx = 0;
uint8_t mouse_addr = 0, mouse_idx = 0;
KeyboardReport keyboard{};
bool keyboard_dirty = false;

uint8_t mouse_buttons = 0;
int32_t mouse_dx = 0, mouse_dy = 0, mouse_wheel = 0;
bool mouse_dirty = false;
uint32_t mouse_sent_us = 0;

HostStatus last_status{};
uint32_t status_sent_ms = 0;
bool status_now = true;

uint32_t now_ms()
{
	return to_ms_since_boot(get_absolute_time());
}

HostStatus current_status()
{
	HostStatus s{};
	const uint8_t pad = xbone_host::address();
	if (pad) {
		s.flags |= PadMounted;
		if (gip.ready())
			s.flags |= PadReady;
		tuh_vid_pid_get(pad, &s.pad_vid, &s.pad_pid);
	}
	if (keyboard_addr)
		s.flags |= KeyboardMounted;
	if (mouse_addr)
		s.flags |= MouseMounted;
	return s;
}

void send_status(uint32_t now)
{
	const HostStatus s = current_status();
	const bool changed = s.flags != last_status.flags ||
			     s.pad_vid != last_status.pad_vid ||
			     s.pad_pid != last_status.pad_pid;
	if (!status_now && !changed && now - status_sent_ms < kStatusPeriodMs)
		return;
	Packet p;
	p.type = MessageType::HostStatus;
	p.host = s;
	send(p);
	last_status = s;
	status_sent_ms = now;
	status_now = false;
}

void handle_link(const Packet &p)
{
	switch (p.type) {
	case MessageType::GipToPad:
		gip.from_console(p.gip.data, p.gip.len);
		break;
	case MessageType::Command:
		switch (p.command) {
		case BridgeCommand::Hello:
			status_now = true;
			break;
		case BridgeCommand::RebootBootsel:
			reset_usb_boot(0, 0);
			break;
		case BridgeCommand::ResetPad:
			if (xbone_host::address()) {
				gip.unmounted();
				gip.mounted(now_ms());
			}
			break;
		}
		break;
	default:
		break;
	}
}

void poll_link()
{
	Packet p;
	while (rx_tail != rx_head) {
		const uint8_t byte = rx_ring[rx_tail];
		rx_tail = (rx_tail + 1) % kRxSize;
		if (decoder.push(byte, p))
			handle_link(p);
	}
}

void pump_gip(uint32_t now)
{
	gip.tick(now);
	if (xbone_host::can_send()) {
		if (const GipPacket *out = gip.next(now)) {
			if (xbone_host::send(out->data, out->len))
				gip.sent(now);
		}
	}
	auto &up = gip.to_bridge();
	while (!up.empty()) {
		Packet p;
		p.type = MessageType::GipFromPad;
		p.gip.len = up.front().len;
		std::memcpy(p.gip.data, up.front().data, p.gip.len);
		send(p);
		up.pop();
	}
}

void pump_hid(uint32_t now_us)
{
	if (keyboard_dirty) {
		Packet p;
		p.type = MessageType::Keyboard;
		p.keyboard = keyboard;
		send(p);
		keyboard_dirty = false;
	}
	if (mouse_dirty && now_us - mouse_sent_us >= kMousePeriodUs) {
		Packet p;
		p.type = MessageType::Mouse;
		auto clamp16 = [](int32_t v) -> int16_t {
			return static_cast<int16_t>(v > 32767  ? 32767 :
						    v < -32768 ? -32768 :
								 v);
		};
		p.mouse.buttons = mouse_buttons;
		p.mouse.dx = clamp16(mouse_dx);
		p.mouse.dy = clamp16(mouse_dy);
		p.mouse.wheel =
			static_cast<int8_t>(mouse_wheel > 127  ? 127 :
					    mouse_wheel < -127 ? -127 :
								 mouse_wheel);
		send(p);
		mouse_dx = mouse_dy = mouse_wheel = 0;
		mouse_dirty = false;
		mouse_sent_us = now_us;
	}
}

// Blue LED: off = nothing, blink = controller started, on = controller ready for auth.
void led(uint32_t now)
{
	bool on = false;
	if (gip.ready())
		on = true;
	else if (xbone_host::address())
		on = (now / 250) & 1;
	else if (keyboard_addr || mouse_addr)
		on = (now / 1000) % 10 == 0;
	gpio_put(PICO_DEFAULT_LED_PIN, !on); // active low
}

} // namespace

// ---- Xbox controller -------------------------------------------------------------------------

namespace xbone_host
{
void on_mount(uint8_t)
{
	gip.mounted(now_ms());
	status_now = true;
}
void on_unmount(uint8_t)
{
	gip.unmounted();
	status_now = true;
}
void on_packet(uint8_t, const uint8_t *data, uint16_t len)
{
	gip.on_pad_packet(data, len);
}
void on_sent(uint8_t)
{
}
} // namespace xbone_host

// ---- Keyboard / mouse ------------------------------------------------------------------------

extern "C" void tuh_hid_mount_cb(uint8_t dev_addr, uint8_t idx, const uint8_t *,
				 uint16_t)
{
	const uint8_t proto = tuh_hid_interface_protocol(dev_addr, idx);
	if (proto == HID_ITF_PROTOCOL_KEYBOARD && !keyboard_addr) {
		keyboard_addr = dev_addr;
		keyboard_idx = idx;
	} else if (proto == HID_ITF_PROTOCOL_MOUSE && !mouse_addr) {
		mouse_addr = dev_addr;
		mouse_idx = idx;
	} else {
		return; // not a boot keyboard / mouse: ignore it
	}
	status_now = true;
	tuh_hid_receive_report(dev_addr, idx);
}

extern "C" void tuh_hid_umount_cb(uint8_t dev_addr, uint8_t idx)
{
	if (dev_addr == keyboard_addr && idx == keyboard_idx) {
		keyboard_addr = 0;
		keyboard = KeyboardReport{};
		keyboard_dirty = true; // releases every key on the nRF
		status_now = true;
	}
	if (dev_addr == mouse_addr && idx == mouse_idx) {
		mouse_addr = 0;
		mouse_buttons = 0;
		mouse_dirty = true;
		status_now = true;
	}
}

extern "C" void tuh_hid_report_received_cb(uint8_t dev_addr, uint8_t idx,
					   const uint8_t *report, uint16_t len)
{
	if (dev_addr == keyboard_addr && idx == keyboard_idx && len >= 8) {
		KeyboardReport k{};
		k.modifiers = report[0];
		std::memcpy(k.keys, report + 2, 6);
		if (std::memcmp(&k, &keyboard, sizeof(k)) != 0) {
			keyboard = k;
			keyboard_dirty = true;
		}
	} else if (dev_addr == mouse_addr && idx == mouse_idx && len >= 3) {
		mouse_buttons = report[0] & 0x1F;
		mouse_dx += static_cast<int8_t>(report[1]);
		mouse_dy += static_cast<int8_t>(report[2]);
		if (len >= 4)
			mouse_wheel += static_cast<int8_t>(report[3]);
		mouse_dirty = true;
	}
	tuh_hid_receive_report(dev_addr, idx);
}

int main()
{
	gpio_init(PICO_DEFAULT_LED_PIN);
	gpio_set_dir(PICO_DEFAULT_LED_PIN, GPIO_OUT);
	gpio_put(PICO_DEFAULT_LED_PIN, 1);

	uart_setup();
	tuh_hid_set_default_protocol(HID_PROTOCOL_BOOT);
	tusb_rhport_init_t host_init = { .role = TUSB_ROLE_HOST,
					 .speed = TUSB_SPEED_AUTO };
	tusb_init(BOARD_TUH_RHPORT, &host_init);

	while (true) {
		tuh_task();
		poll_link();
		const uint32_t ms = now_ms();
		pump_gip(ms);
		pump_hid(time_us_32());
		send_status(ms);
		led(ms);
	}
}
