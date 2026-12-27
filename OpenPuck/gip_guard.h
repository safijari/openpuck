// gip_guard.h -- keeps the puck reachable when a host cannot cope with the
// Xbox Series X mode. The mode has no WebUSB, so if it crashed the host on
// enumeration and "persist last mode" were on, every replug would do it again
// and only the back4 + A chord would lead out. Pure C++: tests/gip runs it.
//
//   - Boots: with persist on, every boot into the mode counts until the
//     host's GIP driver has sent Start and stayed up for GIP_GUARD_HEALTHY_MS.
//     The GIP_GUARD_MAX_BOOTS-th unconfirmed boot in a row runs Steam mode.
//     (With persist off, the next boot is Steam mode anyway.)
//   - Enumerations: a host that reboots after a crash enumerates the puck
//     again without resetting it. GIP_GUARD_MAX_MOUNTS of them in one session
//     without a healthy host -> Steam mode.
#pragma once
#include <stdint.h>

#define GIP_GUARD_MAX_BOOTS 3u
#define GIP_GUARD_MAX_MOUNTS 5u
#define GIP_GUARD_HEALTHY_MS 5000u

// Count one boot into the mode. True: give up and run Steam mode instead.
// 0xFF is a counter byte that was never written.
static inline bool gipGuardBoot(uint8_t *count)
{
	*count = *count == 0xFFu ? 1u : (uint8_t)(*count + 1u);
	if (*count < GIP_GUARD_MAX_BOOTS)
		return false;
	*count = 0;
	return true;
}

enum GipGuardVerdict : uint8_t {
	GIP_GUARD_WAIT,
	GIP_GUARD_HEALTHY,
	GIP_GUARD_FALLBACK
};

struct GipGuard {
	bool healthy;
	bool wasMounted;
	bool startSeen;
	uint8_t mounts;
	unsigned long startMs;
};

static inline GipGuardVerdict gipGuardPoll(GipGuard *g, bool mounted,
					   bool started, unsigned long nowMs)
{
	if (g->healthy)
		return GIP_GUARD_HEALTHY;
	if (mounted && !g->wasMounted)
		g->mounts++;
	g->wasMounted = mounted;
	if (!mounted || !started) {
		g->startSeen = false;
	} else if (!g->startSeen) {
		g->startSeen = true;
		g->startMs = nowMs;
	} else if (nowMs - g->startMs >= GIP_GUARD_HEALTHY_MS) {
		g->healthy = true;
		return GIP_GUARD_HEALTHY;
	}
	return g->mounts >= GIP_GUARD_MAX_MOUNTS && !g->startSeen ?
		       GIP_GUARD_FALLBACK :
		       GIP_GUARD_WAIT;
}
