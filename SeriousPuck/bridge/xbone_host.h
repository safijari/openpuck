#pragma once
// TinyUSB host class driver for the Xbox One / Series controller interface
// (class 0xFF, subclass 0x47, protocol 0xD0). It only moves raw GIP packets: the protocol lives in
// seriouspuck::GipHost.
#include <cstdint>

namespace xbone_host
{

// Callbacks into the application (main loop context, from tuh_task()).
void on_mount(uint8_t dev_addr);
void on_unmount(uint8_t dev_addr);
void on_packet(uint8_t dev_addr, const uint8_t *data, uint16_t len);
void on_sent(uint8_t dev_addr);

// Whether the OUT endpoint of the mounted controller can take a packet.
bool can_send();
// Queues one packet (copied) on the OUT endpoint. Returns false when busy or no controller.
bool send(const uint8_t *data, uint16_t len);
uint8_t address();

} // namespace xbone_host
