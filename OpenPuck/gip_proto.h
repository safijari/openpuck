// gip_proto.h -- pure MS-GIPUSB framing, handshake, rumble envelope and input
// report helpers, shared by mode_xbox_series.cpp and tests/gip (no Arduino).
#pragma once
#include <stdint.h>
#include <string.h>

enum GipCmd : uint8_t {
	GIP_CMD_ACK = 0x01,
	GIP_CMD_ANNOUNCE = 0x02,
	GIP_CMD_STATUS = 0x03,
	GIP_CMD_IDENTIFY = 0x04,
	GIP_CMD_POWER = 0x05,
	GIP_CMD_AUTH = 0x06,
	GIP_CMD_GUIDE = 0x07,
	GIP_CMD_RUMBLE = 0x09,
	// Host clock probe (Windows sends it every ~5 s, system flag, no ACK):
	// payload 00 + 4-byte host time. The device answers 00 + that time +
	// its receive and send times, both on a microsecond clock.
	GIP_CMD_TIME_SYNC = 0x0D,
	GIP_CMD_SERIAL = 0x1E,
	GIP_CMD_INPUT = 0x20
};

enum GipFlags : uint8_t {
	GIP_FLAG_NEEDS_ACK = 0x10,
	GIP_FLAG_SYSTEM = 0x20,
	GIP_FLAG_CHUNK_START = 0x40,
	GIP_FLAG_CHUNK = 0x80
};

// GIP 0x05 Set Device State payloads (MS-GIPUSB 3.1.5.5.5)
enum GipPowerMode : uint8_t {
	GIP_POWER_ON = 0x00, // Start
	GIP_POWER_SLEEP = 0x01, // Stop
	GIP_POWER_FULL = 0x03, // wireless idle-timer reset; USB ignores it
	GIP_POWER_OFF = 0x04,
	// Quiesce: focus change / Guide opened -> clear all motor state
	GIP_POWER_QUIESCE = 0x05,
	GIP_POWER_RESET = 0x07
};

// GIP 0x1E Extended Command sub-commands and status codes (3.1.5.5.10)
#define GIP_EXT_GET_CAPS 0x00u
#define GIP_EXT_GET_TELEMETRY 0x01u
#define GIP_EXT_GET_SERIAL 0x04u
#define GIP_EXT_OK 0x00u
#define GIP_EXT_NOT_SUPPORTED 0x01u

// GIP 0x20 button byte 0 (data[4]) and byte 1 (data[5])
enum GipBtn0 : uint8_t {
	GIP_BTN_MENU = 0x04, // Start
	GIP_BTN_VIEW = 0x08, // Back
	GIP_BTN_A = 0x10,
	GIP_BTN_B = 0x20,
	GIP_BTN_X = 0x40,
	GIP_BTN_Y = 0x80
};

enum GipBtn1 : uint8_t {
	GIP_BTN_DUP = 0x01,
	GIP_BTN_DDOWN = 0x02,
	GIP_BTN_DLEFT = 0x04,
	GIP_BTN_DRIGHT = 0x08,
	GIP_BTN_LB = 0x10,
	GIP_BTN_RB = 0x20,
	GIP_BTN_L3 = 0x40,
	GIP_BTN_R3 = 0x80
};

// GIP 0x09 motor enable bits (payload[1])
#define GIP_MOTOR_RM 0x01u
#define GIP_MOTOR_LM 0x02u
#define GIP_MOTOR_RT 0x04u
#define GIP_MOTOR_LT 0x08u

#define GIP_MAX_PACKET 64u
#define GIP_CHUNK_PAYLOAD 58u
// Series X|S fw 5.5+ 0x20 payload (genuine 5.9 captures; SDL reads Share at
// payload[18] for a 44-byte report). The last 8 bytes are two device-clock
// stamps (us).
#define GIP_SERIES_INPUT_LEN 44u
#define GIP_SERIES_SHARE_AT 18u
#define GIP_SERIES_STAMP_AT 36u
// 0x1E Get Capabilities bitmap of a genuine Series X|S (subs 0, 1, 2, 4, 8,
// 9, 10). Windows asks only for 0, 1 and 4; the rest answer NOT_SUPPORTED.
#define GIP_SERIES_EXT_CAPS0 0x17u
#define GIP_SERIES_EXT_CAPS1 0x07u
#define GIP_ANNOUNCE_MS 500u
// Longest fragmented host message accepted (a 0x06 certificate exchange
// message)
#define GIP_RX_ASM_MAX 320u

// ---- 0x06 Security ----
// Layout from medusalix/xone auth/auth.c and the genuine Series X|S <->
// Windows exchange. A handshake payload starts context (00), options, error,
// command, length (BE16); options 0x40 = from host, 0xC0 = from client,
// 0x01 = acknowledge, 0x02 = request. Context 01 is control: 01 00 =
// complete (the host's "auth done", 06 20 xx 02 01 00), 01 01 = reset.
// The host sends Hello (v1 0x01 / v2 0x21), then requests the client hello,
// certificate and public key (v1 RSA, v2 ECDH P-256), exchanges finished
// transcripts (HMAC-SHA256 PRF) and sends complete. The certificate and the
// signatures need the genuine controller's security chip: the puck cannot
// produce them, so on its own it acknowledges the Hello and declines the
// first request with an error, which ends the handshake at once instead of
// leaving the host to time out.
// MS-GIPUSB (rev. 2024-09-16) 5.1 and note <1>: Windows 10 21H2 / 11 no
// longer require USB devices to authenticate; a device opts out of the USB
// security exchange with this interface GUID in its metadata, and the host
// then succeeds the exchange by default.
#define GIP_AUTH_CTX_HANDSHAKE 0x00u
#define GIP_AUTH_CTX_CONTROL 0x01u
#define GIP_AUTH_OPT_ACK 0x01u
#define GIP_AUTH_OPT_REQUEST 0x02u
#define GIP_AUTH_OPT_FROM_CLIENT 0xC0u
#define GIP_AUTH_CTRL_COMPLETE 0x00u
#define GIP_AUTH_CTRL_RESET 0x01u
// "declined": no capture shows a device-side refusal; any non-zero error
// byte makes xone stop (auth.c: hdr->error -> -EPROTO)
#define GIP_AUTH_ERR_DECLINED 0x01u
// Status cadence after Start: every second for 10 s, then every 20 s
#define GIP_STATUS_FAST_MS 1000u
#define GIP_STATUS_FAST_WINDOW_MS 10000u
#define GIP_STATUS_MS 20000u
// A metadata fragment waits this long for the host's ACK before it is resent
// from the last acknowledged offset. The host gives up on a reliable message
// after 1 s, so after GIP_ID_MAX_RETRIES the device goes back to Hello.
#define GIP_ID_ACK_TIMEOUT_MS 500u
#define GIP_ID_MAX_RETRIES 4u
// Off/Reset: the powering-off status must reach the host before teardown
#define GIP_RESET_DELAY_MS 500u

static inline uint8_t gipNextSeq(uint8_t &seq)
{
	if (++seq == 0)
		seq = 1;
	return seq;
}

static inline uint8_t gipDecodeVlq(const uint8_t *in, uint8_t maxLen,
				   uint16_t *out)
{
	// MS-GIPUSB allows up to 4 length bytes. A value past 64 KiB can never
	// describe a real message, so it is rejected rather than truncated.
	uint32_t val = 0;
	uint8_t shift = 0;
	for (uint8_t i = 0; i < maxLen && i < 4; i++) {
		val |= (uint32_t)(in[i] & 0x7Fu) << shift;
		if (!(in[i] & 0x80u)) {
			if (val > 0xFFFFu)
				break;
			*out = (uint16_t)val;
			return (uint8_t)(i + 1);
		}
		shift += 7;
	}
	*out = (uint16_t)(val & 0xFFFFu);
	return 0;
}

static inline void gipPutLe16(uint8_t *p, uint16_t v)
{
	p[0] = (uint8_t)(v & 0xFFu);
	p[1] = (uint8_t)(v >> 8);
}

static inline void gipPutLe32(uint8_t *p, uint32_t v)
{
	for (uint8_t i = 0; i < 4; i++)
		p[i] = (uint8_t)(v >> (8u * i));
}

static inline uint16_t gipGetLe16(const uint8_t *p)
{
	return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}

// The 0x04 metadata a genuine Series X|S (1914, fw 5.9.2709) sends Windows,
// reassembled from a USB capture: 0x20 input up to 44 B, 0x09 rumble 60 B,
// nine device -> host and eight host -> device system commands and the
// interface GUIDs (two of them not named publicly by Microsoft). One GUID is
// added at the end of that list, with the count, offset and lengths to match:
// {7A34CE77-7DE2-45C6-8CA4-0042C08BD94A}, the security opt-out (0x06 above).
static const uint8_t GIP_SERIES_META[252] = {
	0x10, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
	0x00, 0x00, 0xFC, 0x00, 0xBD, 0x00, 0x16, 0x00, 0x1B, 0x00, 0x1C, 0x00,
	0x26, 0x00, 0x2F, 0x00, 0x4C, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
	0x00, 0x00, 0x01, 0x05, 0x00, 0x09, 0x00, 0x00, 0x09, 0x01, 0x02, 0x03,
	0x04, 0x06, 0x07, 0x0C, 0x0D, 0x1E, 0x08, 0x01, 0x04, 0x05, 0x06, 0x0A,
	0x0C, 0x0D, 0x1E, 0x01, 0x1A, 0x00, 0x57, 0x69, 0x6E, 0x64, 0x6F, 0x77,
	0x73, 0x2E, 0x58, 0x62, 0x6F, 0x78, 0x2E, 0x49, 0x6E, 0x70, 0x75, 0x74,
	0x2E, 0x47, 0x61, 0x6D, 0x65, 0x70, 0x61, 0x64, 0x07, 0x56, 0xFF, 0x76,
	0x97, 0xFD, 0x9B, 0x81, 0x45, 0xAD, 0x45, 0xB6, 0x45, 0xBB, 0xA5, 0x26,
	0xD6, 0x2C, 0x40, 0x2E, 0x08, 0xDF, 0x07, 0xE1, 0x45, 0xA5, 0xAB, 0xA3,
	0x12, 0x7A, 0xF1, 0x97, 0xB5, 0xE7, 0x1F, 0xF3, 0xB8, 0x86, 0x73, 0xE9,
	0x40, 0xA9, 0xF8, 0x2F, 0x21, 0x26, 0x3A, 0xCF, 0xB7, 0xFE, 0xD2, 0xDD,
	0xEC, 0x87, 0xD3, 0x94, 0x42, 0xBD, 0x96, 0x1A, 0x71, 0x2E, 0x3D, 0xC7,
	0x7D, 0x6B, 0xE5, 0xF2, 0x87, 0xBB, 0xC3, 0xB1, 0x49, 0x82, 0x65, 0xFF,
	0xFF, 0xF3, 0x77, 0x99, 0xEE, 0x1E, 0x9B, 0xAD, 0x34, 0xAD, 0x36, 0xB5,
	0x4F, 0x8A, 0xC7, 0x17, 0x23, 0x4C, 0x9F, 0x54, 0x6F, 0x77, 0xCE, 0x34,
	0x7A, 0xE2, 0x7D, 0xC6, 0x45, 0x8C, 0xA4, 0x00, 0x42, 0xC0, 0x8B, 0xD9,
	0x4A, 0x02, 0x17, 0x00, 0x20, 0x2C, 0x00, 0x01, 0x00, 0x10, 0x00, 0x00,
	0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
	0x00, 0x17, 0x00, 0x09, 0x3C, 0x00, 0x01, 0x00, 0x08, 0x00, 0x00, 0x00,
	0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
};

// Per-motor timed envelope for GIP 0x09 rumble (duration, off-delay, repeat).
struct GipMotorEnv {
	uint8_t target; // configured intensity 0..100
	uint8_t cur; // currently playing 0..100
	uint8_t repeat; // remaining repeat cycles
	uint16_t durMs;
	uint16_t delayMs;
	bool inDelay;
	unsigned long phaseStartMs;
};

struct GipRumbleState {
	// 0 = LM, 1 = RM, 2 = LT, 3 = RT
	GipMotorEnv m[4];
	bool dirty;
};

static inline void gipRumbleReset(GipRumbleState *st)
{
	memset(st, 0, sizeof(*st));
}

// Silence every motor and make the next tick report the change, so the
// haptics layer is told to stop (a plain reset leaves nothing to report).
static inline void gipRumbleStopAll(GipRumbleState *st)
{
	gipRumbleReset(st);
	st->dirty = true;
}

// Parse a GIP 0x09 rumble payload (len >= 8) and update masked motors.
static inline void gipRumbleApply(GipRumbleState *st, const uint8_t *pl,
				  uint8_t plen, unsigned long nowMs)
{
	// pl[0] is the motor sub-command; 0x00 (Direct Motor) is the only one
	if (plen < 8 || pl[0] != 0x00u)
		return;
	// Duration 0 cancels all motors, whatever the bitmap says
	if (pl[6] == 0) {
		gipRumbleStopAll(st);
		return;
	}
	const uint8_t mask = pl[1];
	const uint8_t vals[4] = {
		pl[4] > 100u ? (uint8_t)100u : pl[4], // LM
		pl[5] > 100u ? (uint8_t)100u : pl[5], // RM
		pl[2] > 100u ? (uint8_t)100u : pl[2], // LT
		pl[3] > 100u ? (uint8_t)100u : pl[3], // RT
	};
	static const uint8_t kMaskBits[4] = { GIP_MOTOR_LM, GIP_MOTOR_RM,
					      GIP_MOTOR_LT, GIP_MOTOR_RT };
	const uint16_t durMs = (uint16_t)pl[6] * 10u;
	const uint16_t delayMs = (uint16_t)pl[7] * 10u;
	const uint8_t rep = plen >= 9 ? pl[8] : 0;

	for (uint8_t i = 0; i < 4; i++) {
		if (!(mask & kMaskBits[i]))
			continue;
		GipMotorEnv &e = st->m[i];
		e.target = vals[i];
		e.durMs = durMs;
		e.delayMs = delayMs;
		e.repeat = rep;
		e.inDelay = false;
		e.phaseStartMs = nowMs;
		e.cur = vals[i];
		st->dirty = true;
	}
}

// Advance rumble envelopes. Returns true when any motor's active output changed.
static inline bool gipRumbleTick(GipRumbleState *st, unsigned long nowMs,
				 uint8_t out[4])
{
	bool changed = st->dirty;
	st->dirty = false;
	for (uint8_t i = 0; i < 4; i++) {
		GipMotorEnv &e = st->m[i];
		if (!e.target) {
			if (e.cur) {
				e.cur = 0;
				changed = true;
			}
			out[i] = 0;
			continue;
		}
		unsigned long elapsed = nowMs - e.phaseStartMs;
		if (!e.inDelay) {
			if (e.cur && elapsed >= e.durMs) {
				if (e.repeat > 0) {
					e.repeat--;
					if (e.delayMs > 0) {
						e.inDelay = true;
						e.cur = 0;
						e.phaseStartMs = nowMs;
						changed = true;
					} else {
						e.phaseStartMs = nowMs;
					}
				} else {
					e.target = 0;
					e.cur = 0;
					changed = true;
				}
			}
		} else {
			if (elapsed >= e.delayMs) {
				e.inDelay = false;
				e.cur = e.target;
				e.phaseStartMs = nowMs;
				changed = true;
			}
		}
		out[i] = e.cur;
	}
	return changed;
}

// Pure GIP protocol state machine (announce, chunked identify, power, ack, guide).
struct GipProto {
	uint8_t addr[6];
	uint16_t vid;
	uint16_t pid;

	// The USB serial's 14 digits (gipSerialDigits): 0x1E Get Serial
	// returns the same ones, as a genuine controller does
	char serial[14];

	// Sequence pools (MS-GIPUSB 2.2.10.3): system messages share one; the
	// Guide button, Extended Commands and input reports count separately.
	uint8_t seqSys;
	uint8_t seqInput;
	uint8_t seqGuide;
	uint8_t seqExt;

	bool announced;
	bool poweredOn;
	bool guideState;
	bool firstInputSent;
	// The next input report goes out even if it equals the last one: set on
	// every Start, whose first report must carry the current state, and
	// after a neutral report. The caller clears it.
	bool inputResend;
	unsigned long lastAnnounceMs;
	unsigned long lastStatusMs;
	unsigned long startMs;
	// Series X|S: the first status after Start carries 00 in byte 1, every
	// later one 01 (genuine capture)
	bool statusSent;

	// Chunked 0x04 metadata TX
	bool idTxActive;
	bool idTxReady;
	uint16_t idTxOffset;
	uint16_t idTxAcked;
	uint8_t idTxSeq;
	uint8_t idTxRetries;
	unsigned long idTxWaitMs;

	// Pending 0x01 ACK
	bool ackPending;
	uint8_t ackCmd;
	uint8_t ackFlags;
	uint8_t ackSeq;
	uint16_t ackLen;
	// bytes still missing of the chunked message the ACK is for
	uint16_t ackRemain;

	// Host -> device fragmented message being put back together. Every
	// command goes through it: a handler sees a message once, whole, never
	// a fragment.
	bool rxAsmActive;
	bool rxAsmDone;
	uint8_t rxAsmCmd;
	uint8_t rxAsmFlags;
	uint8_t rxAsmSeq;
	uint16_t rxAsmTotal;
	uint16_t rxAsmHave;
	uint8_t rxAsm[GIP_RX_ASM_MAX];

	// 0x06: one pending single-packet reply
	bool authDeclined;
	bool authReplyPending;
	uint8_t authSeq;
	uint8_t authReplyLen;
	uint8_t authReply[GIP_MAX_PACKET - 4u];

	// Pending 0x03 Status / 0x1E Extended reply / 0x07 Guide / initial
	// neutral 0x20 report
	bool statusPending;
	bool extPending;
	uint8_t extSub;
	uint8_t extStatus;
	uint8_t extSeq;
	bool guidePending;

	// 0x0D reply: host time echoed, receive time
	bool syncPending;
	uint8_t syncEcho[4];
	uint32_t syncRxUs;
	// the device's microsecond clock, set by the caller before each
	// gipProtoOnRx / gipProtoNextCtrlTx / input build
	uint32_t nowUs;
	// 0x20: when the reported state last changed
	uint32_t inputChangeUs;
	bool neutralInputPending;

	// Off (0x04) / Reset (0x07): a powering-off status goes out first; Reset
	// then returns to the Hello stage once GIP_RESET_DELAY_MS has passed.
	bool offStatusPending;
	bool resetPending;
	unsigned long resetAtMs;

	GipRumbleState rumble;
};

// Windows treats a 045E device whose Hello device ID lacks the bits
// 0x80ED7E (ID read little-endian: byte 0 & 0x7E, byte 1 & 0xED, byte 2 &
// 0x80) as one with a corrupt EEPROM: xboxgip!gipCheckFirmwareUpdateNeeded
// sets the firmware-corrupt flag behind IsFirmwareCorrupted and
// Windows.Gaming.Input!FwUpdateGetCorruptedReason returns EEPROMCorrupt, so
// the Accessories app shows "update required" whatever the firmware version.
// Genuine IDs start 7E ED 8x: the ID has that prefix and is otherwise derived
// from the unit serial.
static inline void gipDeriveId(const char *unit, uint8_t addr[6])
{
	uint32_t h1 = 0x811C9DC5u, h2 = 0x045E0B12u;
	for (const char *p = unit; *p; p++) {
		h1 = (h1 ^ (uint8_t)*p) * 16777619u;
		h2 = (h2 * 33u) ^ (uint8_t)*p;
	}
	addr[0] = 0x7Eu;
	addr[1] = 0xEDu;
	addr[2] = (uint8_t)((h1 ^ (h1 >> 16)) | 0x80u);
	addr[3] = (uint8_t)(h1 >> 24);
	addr[4] = (uint8_t)(h2 & 0xFFu);
	addr[5] = (uint8_t)((h2 >> 8) & 0xFFu);
}

static inline void gipProtoInit(GipProto *g, const uint8_t addr[6],
				uint16_t vid, uint16_t pid)
{
	memset(g, 0, sizeof(*g));
	memcpy(g->addr, addr, 6);
	g->vid = vid;
	g->pid = pid;
}

// Back to the Arrival state (Hello every 500 ms) with every session flag
// cleared. Identity, metadata and diagnostics counters survive.
static inline void gipProtoRestart(GipProto *g)
{
	g->announced = false;
	g->poweredOn = false;
	g->firstInputSent = false;
	g->inputResend = false;
	g->lastAnnounceMs = 0;
	g->lastStatusMs = 0;
	g->startMs = 0;
	g->statusSent = false;
	g->idTxActive = false;
	g->idTxReady = false;
	g->ackPending = false;
	g->authDeclined = false;
	g->rxAsmActive = false;
	g->rxAsmDone = false;
	g->rxAsmTotal = 0;
	g->rxAsmHave = 0;
	g->authReplyPending = false;
	g->statusPending = false;
	g->extPending = false;
	g->syncPending = false;
	g->guidePending = false;
	g->neutralInputPending = false;
	g->offStatusPending = false;
	g->resetPending = false;
	gipRumbleStopAll(&g->rumble);
}

static inline uint8_t gipBuildAnnounce(GipProto *g, uint8_t out[GIP_MAX_PACKET])
{
	memset(out, 0, 32);
	out[0] = GIP_CMD_ANNOUNCE;
	out[1] = GIP_FLAG_SYSTEM;
	out[2] = gipNextSeq(g->seqSys);
	out[3] = 28u;
	uint8_t *p = out + 4;
	// Device ID: 6 bytes + 00 00, the layout genuine Microsoft controllers
	// use (a MAC-style ID; see MS-GIPUSB Table 1), with the 7E ED 8x prefix
	// (gipDeriveId). The spec's random 0000FFFB form is for
	// third-party IDs; a stable ID keeps Windows from creating a new device
	// instance on every boot.
	memcpy(p + 0, g->addr, 6);
	p[6] = 0;
	p[7] = 0;
	gipPutLe16(p + 8, g->vid);
	gipPutLe16(p + 10, g->pid);
	// Firmware: the genuine Series X|S sends 5.9.2709.0 (capture)
	gipPutLe16(p + 12, 5u);
	gipPutLe16(p + 14, 9u);
	gipPutLe16(p + 16, 2709u);
	gipPutLe16(p + 18, 0u);
	// Hardware, RF, security and GIP protocol versions, each one byte major
	// then one byte minor. RF/security/GIP MUST be 1.0; the genuine Series
	// X|S reports hardware 8.4.
	p[20] = 0x08u;
	p[21] = 0x04u;
	gipPutLe16(p + 22, 1u);
	gipPutLe16(p + 24, 1u);
	gipPutLe16(p + 26, 1u);
	return 32u;
}

static inline uint8_t gipBuildStatus(GipProto *g, uint8_t out[GIP_MAX_PACKET],
				     bool poweringOff)
{
	out[0] = GIP_CMD_STATUS;
	out[1] = GIP_FLAG_SYSTEM;
	out[2] = gipNextSeq(g->seqSys);
	out[3] = 4u;
	// Wired, no battery: Full Power / not charging / battery absent /
	// critically low = 0x80. Powering off clears the power level; zero is
	// the one valid status for a battery-less USB device shutting down.
	// Genuine on USB: 83 00 00 00 once, then 83 01 00 00.
	if (poweringOff) {
		out[4] = 0x00u;
		out[5] = 0x00u;
	} else {
		out[4] = 0x83u;
		out[5] = g->statusSent ? 0x01u : 0x00u;
		g->statusSent = true;
	}
	out[6] = 0x00u;
	out[7] = 0x00u;
	return 8u;
}

// GIP 0x1E Extended Command response. Every response carries the
// sub-command and a status byte; the payload follows only on OK. A genuine
// Series X|S answers with the request's sequence number and asks for an ACK
// (1e 30 <host seq> ...).
static inline uint8_t gipBuildExtReply(GipProto *g, uint8_t out[GIP_MAX_PACKET])
{
	out[0] = GIP_CMD_SERIAL;
	out[1] = (uint8_t)(GIP_FLAG_SYSTEM | GIP_FLAG_NEEDS_ACK);
	out[2] = g->extSeq ? g->extSeq : gipNextSeq(g->seqExt);
	out[4] = g->extSub;
	out[5] = g->extStatus;
	uint8_t plen = 2u;
	if (g->extStatus == GIP_EXT_OK && g->extSub == GIP_EXT_GET_CAPS) {
		// 32-byte bitmap, bit n = sub-command n
		memset(out + 6, 0, 32);
		out[6] = GIP_SERIES_EXT_CAPS0;
		out[7] = GIP_SERIES_EXT_CAPS1;
		plen = 34u;
	} else if (g->extStatus == GIP_EXT_OK &&
		   g->extSub == GIP_EXT_GET_SERIAL) {
		// 12..32 bytes: the 14 digits of the USB serial
		memcpy(out + 6, g->serial, 14);
		plen = 16u;
	}
	// GIP_EXT_GET_TELEMETRY answers OK with zero records (payload 2 bytes)
	out[3] = plen;
	g->extPending = false;
	return (uint8_t)(4u + plen);
}

static inline uint8_t gipBuildTimeSync(GipProto *g, uint8_t out[GIP_MAX_PACKET])
{
	out[0] = GIP_CMD_TIME_SYNC;
	out[1] = GIP_FLAG_SYSTEM;
	out[2] = gipNextSeq(g->seqSys);
	out[3] = 13u;
	out[4] = 0x00u;
	memcpy(out + 5, g->syncEcho, 4);
	gipPutLe32(out + 9, g->syncRxUs);
	gipPutLe32(out + 13, g->nowUs);
	g->syncPending = false;
	return 17u;
}

static inline uint8_t gipBuildAck(const GipProto *g,
				  uint8_t out[GIP_MAX_PACKET])
{
	memset(out, 0, 13);
	out[0] = GIP_CMD_ACK;
	out[1] = GIP_FLAG_SYSTEM;
	out[2] = g->ackSeq;
	out[3] = 9u;
	out[4] = 0x00;
	out[5] = g->ackCmd;
	out[6] = (uint8_t)(g->ackFlags & GIP_FLAG_SYSTEM);
	gipPutLe16(out + 7, g->ackLen);
	gipPutLe16(out + 9, 0u);
	gipPutLe16(out + 11, g->ackRemain);
	return 13u;
}

static inline uint8_t gipBuildIdentifyChunk(GipProto *g,
					    uint8_t out[GIP_MAX_PACKET],
					    unsigned long nowMs)
{
	if (!g->idTxActive)
		return 0;
	out[0] = GIP_CMD_IDENTIFY;
	const bool first = (g->idTxOffset == 0);
	const uint16_t total = sizeof GIP_SERIES_META;
	const uint16_t rem = (g->idTxOffset < total) ?
				     (uint16_t)(total - g->idTxOffset) :
				     0u;
	if (rem == 0) {
		// Metadata Complete: zero payload, TLO = total length, padded to
		// an even 6-byte header (MS-GIPUSB Table 38).
		out[1] = (uint8_t)(GIP_FLAG_SYSTEM | GIP_FLAG_CHUNK);
		out[2] = g->idTxSeq;
		if (total < 0x80u) {
			out[3] = 0x80u;
			out[4] = 0x00u;
			out[5] = (uint8_t)total;
		} else {
			out[3] = 0x00u;
			out[4] = (uint8_t)((total & 0x7Fu) | 0x80u);
			out[5] = (uint8_t)(total >> 7);
		}
		g->idTxActive = false;
		g->idTxReady = false;
		return 6u;
	}
	const uint8_t chunk = rem < GIP_CHUNK_PAYLOAD ? (uint8_t)rem :
							GIP_CHUNK_PAYLOAD;
	// A genuine Series X|S asks for an ACK on the first and the last
	// fragment only (f0, a0 ..., b0); the middle ones follow back to back.
	const bool waitAck = first || chunk == rem;
	uint8_t flags = (uint8_t)(GIP_FLAG_SYSTEM | GIP_FLAG_CHUNK);
	if (waitAck)
		flags |= GIP_FLAG_NEEDS_ACK;
	if (first)
		flags |= GIP_FLAG_CHUNK_START;
	out[1] = flags;
	out[2] = g->idTxSeq;
	const uint16_t vlqVal = first ? total : g->idTxOffset;
	// GIP chunk headers must be even-aligned (6 bytes): zero-extend length
	// when TLO/offset fits in one byte so payload always starts at out[6].
	if (vlqVal < 0x80u) {
		out[3] = (uint8_t)(chunk | 0x80u);
		out[4] = 0x00u;
		out[5] = (uint8_t)vlqVal;
	} else {
		out[3] = chunk;
		out[4] = (uint8_t)((vlqVal & 0x7Fu) | 0x80u);
		out[5] = (uint8_t)(vlqVal >> 7);
	}
	memcpy(out + 6, GIP_SERIES_META + g->idTxOffset, chunk);
	g->idTxOffset = (uint16_t)(g->idTxOffset + chunk);
	if (waitAck) {
		g->idTxReady = false;
		g->idTxWaitMs = nowMs ? nowMs : 1u;
	}
	return (uint8_t)(6u + chunk);
}

static inline uint8_t gipBuildGuide(GipProto *g, uint8_t out[GIP_MAX_PACKET])
{
	out[0] = GIP_CMD_GUIDE;
	out[1] = (uint8_t)(GIP_FLAG_SYSTEM | GIP_FLAG_NEEDS_ACK);
	out[2] = gipNextSeq(g->seqGuide);
	out[3] = 2u;
	out[4] = g->guideState ? 0x01u : 0x00u;
	// VK_LWIN: the Xbox button is reported as a virtual key
	out[5] = 0x5Bu;
	g->guidePending = false;
	return 6u;
}

// The two 0x20 clock stamps: when the state last changed, then now. Inferred
// from captures: the gap is a few hundred us right after a change and grows
// while the state holds.
static inline void gipStampInput(const GipProto *g, uint8_t out[GIP_MAX_PACKET])
{
	gipPutLe32(out + 4 + GIP_SERIES_STAMP_AT, g->inputChangeUs);
	gipPutLe32(out + 8 + GIP_SERIES_STAMP_AT, g->nowUs);
}

// Build a GIP 0x20 gamepad input report.
// Series X (0B12, fw 5.9): 48 bytes (44B payload), Share at payload[18],
// clock stamps at payload[36..43].
static inline uint8_t
gipBuildInputReport(GipProto *g, uint8_t out[GIP_MAX_PACKET], uint8_t btn0,
		    uint8_t btn1, uint16_t lt10, uint16_t rt10, int16_t lx,
		    int16_t ly, int16_t rx, int16_t ry, bool share)
{
	const uint8_t plen = GIP_SERIES_INPUT_LEN;
	const uint8_t total = (uint8_t)(4u + plen);
	memset(out, 0, total);
	out[0] = GIP_CMD_INPUT;
	out[1] = 0x00;
	out[2] = gipNextSeq(g->seqInput);
	out[3] = plen;
	out[4] = btn0;
	out[5] = btn1;
	if (lt10 > 1023u)
		lt10 = 1023u;
	if (rt10 > 1023u)
		rt10 = 1023u;
	gipPutLe16(out + 6, lt10);
	gipPutLe16(out + 8, rt10);
	gipPutLe16(out + 10, (uint16_t)lx);
	gipPutLe16(out + 12, (uint16_t)ly);
	gipPutLe16(out + 14, (uint16_t)rx);
	gipPutLe16(out + 16, (uint16_t)ry);
	out[4 + GIP_SERIES_SHARE_AT] = share ? 0x01u : 0x00u;
	gipStampInput(g, out);
	g->firstInputSent = true;
	return total;
}

static inline void gipProtoStart(GipProto *g, unsigned long nowMs)
{
	g->resetPending = false;
	g->offStatusPending = false;
	g->inputResend = true;
	if (!g->poweredOn) {
		g->poweredOn = true;
		g->statusPending = true;
		g->startMs = nowMs ? nowMs : 1u;
		if (!g->firstInputSent)
			g->neutralInputPending = true;
	}
}

// The controller behind the pad is gone: let go of everything it held
static inline void gipProtoReleaseInput(GipProto *g)
{
	g->neutralInputPending = true;
	g->inputResend = true;
	g->guidePending |= g->guideState;
	g->guideState = false;
}

static inline void gipProtoSetState(GipProto *g, const uint8_t *pl,
				    uint16_t plen, unsigned long nowMs)
{
	if (plen >= 2 && pl[0] == 0x0Fu) {
		// 0x0F xx is a transport switch, not a state:
		// 0F 06 (BT -> USB) keeps us running, 0F 00 (USB -> BT) is the
		// host letting go and is ignored.
		if (pl[1] != 0x00u)
			gipProtoStart(g, nowMs);
		return;
	}
	switch (pl[0]) {
	case GIP_POWER_ON:
		gipProtoStart(g, nowMs);
		break;
	case GIP_POWER_SLEEP:
		g->poweredOn = false;
		gipRumbleStopAll(&g->rumble);
		break;
	case GIP_POWER_OFF:
	case GIP_POWER_RESET:
		// Off then Reset (or the reverse) keeps the first teardown
		if (g->offStatusPending || g->resetPending)
			break;
		g->poweredOn = false;
		gipRumbleStopAll(&g->rumble);
		g->offStatusPending = true;
		if (pl[0] == GIP_POWER_RESET) {
			g->resetPending = true;
			g->resetAtMs = nowMs + GIP_RESET_DELAY_MS;
		}
		break;
	case GIP_POWER_QUIESCE:
		gipRumbleStopAll(&g->rumble);
		break;
	default:
		// 0x03 Full Power (wireless idle timer) and reserved values
		break;
	}
}

// One single-packet 0x06 reply: 06 30 <host seq> len payload, ACK asked,
// as the genuine controller sends them.
static inline void gipAuthReply(GipProto *g, uint8_t seq, const uint8_t *pl,
				uint8_t n)
{
	if (n > sizeof(g->authReply))
		n = sizeof(g->authReply);
	memcpy(g->authReply, pl, n);
	g->authReplyLen = n;
	g->authSeq = seq;
	g->authReplyPending = true;
}

static inline uint8_t gipBuildAuthReply(GipProto *g,
					uint8_t out[GIP_MAX_PACKET])
{
	out[0] = GIP_CMD_AUTH;
	out[1] = (uint8_t)(GIP_FLAG_SYSTEM | GIP_FLAG_NEEDS_ACK);
	out[2] = g->authSeq;
	out[3] = g->authReplyLen;
	memcpy(out + 4, g->authReply, g->authReplyLen);
	g->authReplyPending = false;
	return (uint8_t)(4u + g->authReplyLen);
}

// A complete host 0x06 message
static inline void gipAuthOnMessage(GipProto *g, uint8_t seq, const uint8_t *m,
				    uint16_t n, unsigned long nowMs)
{
	if (n < 2)
		return;
	// Consoles run the handshake before input flows, and xpad's init
	// sends the complete (06 20 00 02 01 00) unprompted: any 0x06 is
	// taken as Start (the host's own Start may follow or not)
	gipProtoStart(g, nowMs);
	if (m[0] == GIP_AUTH_CTX_CONTROL) {
		if (m[1] == GIP_AUTH_CTRL_COMPLETE ||
		    m[1] == GIP_AUTH_CTRL_RESET)
			g->authDeclined = false;
		return;
	}
	if (m[0] != GIP_AUTH_CTX_HANDSHAKE || n < 6)
		return;
	const uint8_t opt = m[1], cmd = m[3];
	uint8_t r[6] = { GIP_AUTH_CTX_HANDSHAKE, 0, 0x00, 0x00, 0x00, 0x00 };
	if ((opt & GIP_AUTH_OPT_ACK) && (cmd == 0x01u || cmd == 0x21u) &&
	    !g->authDeclined) {
		// genuine: 00 c1 00 01 00 00 (acknowledged, command 01 = ok)
		r[1] = (uint8_t)(GIP_AUTH_OPT_FROM_CLIENT | GIP_AUTH_OPT_ACK);
		r[3] = 0x01u;
	} else {
		// a request (client hello / certificate / key / finished) or
		// host data past Hello: the answer needs the security chip
		r[1] = (uint8_t)(GIP_AUTH_OPT_FROM_CLIENT |
				 ((opt & GIP_AUTH_OPT_REQUEST) ?
					  GIP_AUTH_OPT_REQUEST :
					  GIP_AUTH_OPT_ACK));
		r[2] = GIP_AUTH_ERR_DECLINED;
		r[3] = cmd;
		g->authDeclined = true;
	}
	gipAuthReply(g, seq, r, sizeof r);
}

// Put one host fragment in place. Returns the whole message once its last
// byte has arrived (exactly once per message), else null. The first
// fragment's offset field is the total length (MS-GIPUSB 2.2.10.4).
// Fragments of another message, beyond the bytes held so far (a gap the
// host resends from the ACKed count) or past the total are dropped; a
// repeat of bytes already held is harmless.
static inline const uint8_t *gipRxAssemble(GipProto *g, uint8_t cmd,
					   uint8_t flags, uint8_t seq,
					   uint16_t off, const uint8_t *pl,
					   uint16_t plen)
{
	const uint8_t sys = (uint8_t)(flags & GIP_FLAG_SYSTEM);
	const bool same = g->rxAsmActive && g->rxAsmCmd == cmd &&
			  g->rxAsmSeq == seq &&
			  (g->rxAsmFlags & GIP_FLAG_SYSTEM) == sys;
	if (flags & GIP_FLAG_CHUNK_START) {
		// a resent first fragment of a message already handed over
		// must not run it twice
		if (same && g->rxAsmDone)
			return nullptr;
		if (!off || off > GIP_RX_ASM_MAX) {
			g->rxAsmActive = false;
			return nullptr;
		}
		g->rxAsmActive = true;
		g->rxAsmDone = false;
		g->rxAsmCmd = cmd;
		g->rxAsmFlags = flags;
		g->rxAsmSeq = seq;
		g->rxAsmTotal = off;
		g->rxAsmHave = 0;
		off = 0;
	} else if (!same || g->rxAsmDone) {
		return nullptr;
	}
	const uint32_t end = (uint32_t)off + plen;
	if (off > g->rxAsmHave || end > g->rxAsmTotal)
		return nullptr;
	memcpy(g->rxAsm + off, pl, plen);
	if (end > g->rxAsmHave)
		g->rxAsmHave = (uint16_t)end;
	if (g->rxAsmHave != g->rxAsmTotal)
		return nullptr;
	g->rxAsmDone = true;
	return g->rxAsm;
}

// A complete host message (one packet, or reassembled fragments)
static inline void gipProtoDispatch(GipProto *g, uint8_t cmd, uint8_t flags,
				    uint8_t seq, const uint8_t *pl,
				    uint16_t plen, unsigned long nowMs)
{
	const bool sys = (flags & GIP_FLAG_SYSTEM) != 0;
	if (sys && cmd == GIP_CMD_POWER && plen >= 1) {
		g->announced = true;
		gipProtoSetState(g, pl, plen, nowMs);
	} else if (sys && cmd == GIP_CMD_AUTH) {
		g->announced = true;
		gipAuthOnMessage(g, seq, pl, plen, nowMs);
	} else if (sys && cmd == GIP_CMD_SERIAL && plen >= 1) {
		g->announced = true;
		g->extPending = true;
		g->extSub = pl[0];
		g->extSeq = seq;
		if (pl[0] == GIP_EXT_GET_CAPS ||
		    pl[0] == GIP_EXT_GET_TELEMETRY ||
		    pl[0] == GIP_EXT_GET_SERIAL) {
			g->extStatus = GIP_EXT_OK;
		} else {
			// e.g. 0x0F/0x10 stick calibration (genuine 5.19+ only):
			// the spec requires an explicit NOT_SUPPORTED
			g->extStatus = GIP_EXT_NOT_SUPPORTED;
		}
	} else if (!sys && cmd == GIP_CMD_RUMBLE) {
		g->announced = true;
		gipRumbleApply(&g->rumble, pl,
			       (uint8_t)(plen > 0xFFu ? 0xFFu : plen), nowMs);
	} else if (sys && cmd == GIP_CMD_TIME_SYNC && plen >= 5) {
		g->announced = true;
		memcpy(g->syncEcho, pl + 1, 4);
		g->syncRxUs = g->nowUs;
		g->syncPending = true;
	}
	// Anything else is ignored beyond the ACK it asks for: the Guide LED
	// (0x0A; the puck's own LED reports link state), a system 0x0C (Xbox
	// firmware update), 0x1C.
}

// Handle one host->device GIP packet received on the interrupt OUT endpoint.
static inline void gipProtoOnRx(GipProto *g, const uint8_t *buf, uint16_t len,
				unsigned long nowMs)
{
	if (!buf || len < 4)
		return;
	const uint8_t cmd = buf[0];
	const uint8_t flags = buf[1];
	const uint8_t seq = buf[2];
	uint16_t plen = 0;
	uint8_t hdrLen = gipDecodeVlq(buf + 3, (uint8_t)(len - 3), &plen);
	if (!hdrLen)
		return;
	uint16_t off = (uint16_t)(3u + hdrLen);
	uint16_t chunkOff = 0;
	if (flags & GIP_FLAG_CHUNK) {
		uint8_t cl = gipDecodeVlq(buf + off, (uint8_t)(len - off),
					  &chunkOff);
		if (!cl)
			return;
		off = (uint16_t)(off + cl);
	}
	if (off + plen > len)
		plen = (uint16_t)(len - off);
	const uint8_t *pl = buf + off;

	if ((flags & GIP_FLAG_SYSTEM) && cmd == GIP_CMD_ACK && plen >= 5) {
		if (pl[1] == GIP_CMD_IDENTIFY && g->idTxActive) {
			// The host reports the contiguous bytes it holds; the next
			// fragment resumes from there (a gap is resent).
			uint16_t rcvd = gipGetLe16(pl + 3);
			if (rcvd > 0 && rcvd <= sizeof GIP_SERIES_META) {
				g->idTxOffset = rcvd;
				g->idTxAcked = rcvd;
			}
			g->idTxRetries = 0;
			g->idTxReady = true;
		}
		return;
	}

	if ((flags & GIP_FLAG_SYSTEM) && cmd == GIP_CMD_IDENTIFY) {
		// A repeated request restarts the transfer: the device must answer
		// at least the most recent one.
		g->announced = true;
		g->idTxActive = true;
		g->idTxReady = true;
		g->idTxOffset = 0;
		g->idTxAcked = 0;
		g->idTxRetries = 0;
		// A genuine Series X|S numbers the reply from its own system
		// pool (host 04 20 01 -> device 04 f0 03 ...), not the request's
		g->idTxSeq = gipNextSeq(g->seqSys);
		return;
	}

	bool ackFragment = false;
	if (!(flags & GIP_FLAG_CHUNK)) {
		gipProtoDispatch(g, cmd, flags, seq, pl, plen, nowMs);
	} else if (plen) {
		ackFragment = true;
		const uint8_t *msg =
			gipRxAssemble(g, cmd, flags, seq, chunkOff, pl, plen);
		if (msg)
			gipProtoDispatch(g, cmd, g->rxAsmFlags, seq, msg,
					 g->rxAsmTotal, nowMs);
	}
	// the zero-length "data complete" fragment needs nothing but its ACK

	if (flags & GIP_FLAG_NEEDS_ACK) {
		g->ackPending = true;
		g->ackCmd = cmd;
		g->ackFlags = flags;
		g->ackSeq = seq;
		// a fragment is acknowledged with what has arrived so far and
		// what is still missing (genuine: 01 20 07 09 00 06 20 3a 00
		// 00 00 18 00 for 58 of 82 bytes)
		const bool ours = ackFragment && g->rxAsmActive &&
				  g->rxAsmCmd == cmd && g->rxAsmSeq == seq;
		g->ackLen = ackFragment ? (ours ? g->rxAsmHave : 0u) : plen;
		g->ackRemain = ours ? (uint16_t)(g->rxAsmTotal - g->rxAsmHave) :
				      0u;
	}
}

// True while a reply to an earlier host packet is still waiting to go out;
// draining more host packets then would overwrite it.
static inline bool gipProtoReplyPending(const GipProto *g)
{
	return g->ackPending || g->extPending || g->syncPending ||
	       g->authReplyPending;
}

static inline unsigned long gipStatusInterval(const GipProto *g,
					      unsigned long nowMs)
{
	return (unsigned long)(nowMs - g->startMs) < GIP_STATUS_FAST_WINDOW_MS ?
		       GIP_STATUS_FAST_MS :
		       GIP_STATUS_MS;
}

// Pull the next pending control/system packet to transmit.
// Priority: ACK > powering-off Status > Identify chunk > Extended reply >
// Auth / clock reply > Status > Guide > initial neutral Input > periodic Status /
// Hello.
static inline uint8_t gipProtoNextCtrlTx(GipProto *g,
					 uint8_t out[GIP_MAX_PACKET],
					 unsigned long nowMs)
{
	if (g->ackPending) {
		g->ackPending = false;
		return gipBuildAck(g, out);
	}
	if (g->offStatusPending) {
		g->offStatusPending = false;
		return gipBuildStatus(g, out, true);
	}
	if (g->resetPending) {
		// Nothing else may go out between the powering-off status and
		// the restart.
		if ((long)(nowMs - g->resetAtMs) < 0)
			return 0;
		gipProtoRestart(g);
	}
	if (g->idTxActive) {
		if (!g->idTxReady && g->idTxWaitMs &&
		    (unsigned long)(nowMs - g->idTxWaitMs) >=
			    GIP_ID_ACK_TIMEOUT_MS) {
			if (++g->idTxRetries > GIP_ID_MAX_RETRIES) {
				// The host stopped acknowledging: back to Hello
				// until it asks for metadata again.
				g->idTxActive = false;
				g->announced = false;
				g->lastAnnounceMs = 0;
			} else {
				g->idTxOffset = g->idTxAcked;
				g->idTxReady = true;
			}
		}
		if (g->idTxActive && g->idTxReady)
			return gipBuildIdentifyChunk(g, out, nowMs);
	}
	if (g->extPending)
		return gipBuildExtReply(g, out);
	if (g->authReplyPending)
		return gipBuildAuthReply(g, out);
	if (g->syncPending)
		return gipBuildTimeSync(g, out);
	if (g->statusPending) {
		g->statusPending = false;
		g->lastStatusMs = nowMs ? nowMs : 1u;
		return gipBuildStatus(g, out, false);
	}
	if (g->guidePending && g->poweredOn)
		return gipBuildGuide(g, out);
	if (g->neutralInputPending && g->poweredOn) {
		g->neutralInputPending = false;
		return gipBuildInputReport(g, out, 0, 0, 0, 0, 0, 0, 0, 0,
					   false);
	}
	if (g->poweredOn &&
	    (!g->lastStatusMs || (unsigned long)(nowMs - g->lastStatusMs) >=
					 gipStatusInterval(g, nowMs))) {
		g->lastStatusMs = nowMs ? nowMs : 1u;
		return gipBuildStatus(g, out, false);
	}
	if (!g->announced &&
	    (!g->lastAnnounceMs ||
	     (unsigned long)(nowMs - g->lastAnnounceMs) >= GIP_ANNOUNCE_MS)) {
		g->lastAnnounceMs = nowMs ? nowMs : 1u;
		return gipBuildAnnounce(g, out);
	}
	return 0;
}
