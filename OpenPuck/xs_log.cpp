#if SERIOUSPUCK
#include "xs_log.h"

#include <Arduino.h>
#include <string.h>

static constexpr uint16_t kEntries = 128;
static constexpr uint32_t kMagic = 0x58534C31;
static constexpr uint8_t kHeader = 10, kEntry = 6;

struct XsLogRam {
	uint32_t magic;
	uint16_t next; // free-running
	struct {
		uint32_t ms;
		uint8_t event, arg;
	} e[kEntries];
};
__attribute__((section(".noinit"))) static XsLogRam s_log;

void xsLogBegin()
{
	if (s_log.magic != kMagic) {
		memset(&s_log, 0, sizeof s_log);
		s_log.magic = kMagic;
	}
}

void xsLog(XsLogEvent event, uint8_t arg)
{
	auto &e = s_log.e[s_log.next % kEntries];
	e.ms = millis();
	e.event = event;
	e.arg = arg;
	s_log.next++;
}

static uint8_t *put(uint8_t *q, uint32_t v, uint8_t bytes)
{
	while (bytes--) {
		*q++ = (uint8_t)v;
		v >>= 8;
	}
	return q;
}

uint8_t xsLogFrame(uint16_t since, uint8_t *out)
{
	const uint16_t next = s_log.next;
	if ((uint16_t)(next - since) > kEntries)
		since = next - kEntries;
	uint8_t *q = out + 2;
	q = put(q, next, 2);
	q = put(q, since, 2);
	q = put(q, millis(), 4);
	while (since != next && q + kEntry <= out + XL_FRAME_MAX) {
		const auto &e = s_log.e[since++ % kEntries];
		q = put(q, e.ms, 4);
		*q++ = e.event;
		*q++ = e.arg;
	}
	out[0] = 0xAF;
	out[1] = (uint8_t)(q - out - 2);
	return (uint8_t)(q - out);
}

#endif // SERIOUSPUCK
