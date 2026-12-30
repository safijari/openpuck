// SeriousPuck USB host bridge (XIAO RP2040).
//
// The nRF52840 is the controller the Xbox sees. This board gives it what the nRF cannot do itself:
//  - a real Xbox One / Series controller on the USB host port, started by seriouspuck::GipHost,
//    whose answers to the console's authentication are relayed over UART (GipToPad / GipFromPad).
//
// Wiring (stacked XIAO boards): RP D6 (GP0, TX) -> nRF D6 (RX), RP D7 (GP1, RX) <- nRF D7 (TX),
// 5V and GND shared. The controller plugs into the RP2040's USB-C through an OTG adapter or hub.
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

#if SP_UART_D2D3
constexpr uint kTxPin = 28; // D2
constexpr uint kRxPin = 29; // D3
#else
constexpr uint kTxPin = 0; // D6
constexpr uint kRxPin = 1; // D7
#endif
uart_inst_t *const kUart = uart0;
constexpr uint32_t kStatusPeriodMs = 1000;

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
	p.type = MessageType::BridgeBuild;
	p.build = build_stamp();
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

// Blue LED: off = nothing, blink = controller started, on = controller ready for auth.
void led(uint32_t now)
{
	bool on = false;
	if (gip.ready())
		on = true;
	else if (xbone_host::address())
		on = (now / 250) & 1;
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

int main()
{
	gpio_init(PICO_DEFAULT_LED_PIN);
	gpio_set_dir(PICO_DEFAULT_LED_PIN, GPIO_OUT);
	gpio_put(PICO_DEFAULT_LED_PIN, 1);

	uart_setup();
	tusb_rhport_init_t host_init = { .role = TUSB_ROLE_HOST,
					 .speed = TUSB_SPEED_AUTO };
	tusb_init(BOARD_TUH_RHPORT, &host_init);

	while (true) {
		tuh_task();
		poll_link();
		const uint32_t ms = now_ms();
		pump_gip(ms);
		send_status(ms);
		led(ms);
	}
}
