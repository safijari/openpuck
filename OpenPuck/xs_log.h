// xs_log.h -- event log of the Xbox Series mode. On a console there is no USB or
// serial console to watch, so what happened around standby and authentication is
// kept in RAM that survives a reboot and read over Bluetooth (panel opcode 0x29).
#pragma once
#include <stdint.h>

enum XsLogEvent : uint8_t {
	XL_BOOT = 1, // RR_* reset reason
	XL_MOUNT, // 0/1 configured by the host
	XL_SUSPEND, // 0/1
	XL_OPEN, // the console opened the controller interface
	XL_RECONNECT, // SessionGuard::Reason, 0 = controller became ready late
	XL_PAD_RESET, // PadRestart::Step
	XL_PAD_READY, // 0/1
	XL_AUTH_START,
	XL_AUTH_DONE,
	XL_POWER, // mode byte of GIP command 0x05
	XL_LINK, // 0/1 Steam Controller
	XL_WAKE, // remote wakeup: bit 0 sent, bit 1 by switching on, bit 2 retry
	XL_STEAM, // 0/1 button as received
	XL_GUIDE, // 0/1 button as sent to the console
	XL_COMMAND, // other GIP command from the console
	XL_GUIDE_ACK, // the console acknowledged XL_GUIDE
	XL_HELLO, // announcement sent, its sequence number
	XL_PAD_LIGHT, // 0/1 light of the Xbox controller
};

#define XL_FRAME_MAX 234

#if SERIOUSPUCK
void xsLogBegin();
void xsLog(XsLogEvent event, uint8_t arg = 0);
// [0xAF][len][next index u16][first index u16][now ms u32]
// then [ms u32][event][arg] per entry, from index `since` on. Returns the size.
uint8_t xsLogFrame(uint16_t since, uint8_t *out);
#endif
