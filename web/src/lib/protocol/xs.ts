// SeriousPuck XS (Xbox Series mode 15) settings, bridge status and gyro tester.
//
// Only the XS firmware build answers these opcodes; it advertises that with
// 0x58 at status-blob p[200] (firmware buffer p[202]), and the panel sends
// nothing here to a puck without it. Every 0x26/0x27/0x28 request is answered
// with one 0xAE frame, decoded by parseXsReply().

export const MARK_XS = 0xae;

export const XS_OP = {
	/** [op][field][value]; field 0xFF restores every default. */
	set: 0x26,
	/** [op]: read the settings and the bridge state. */
	read: 0x27,
	/** [op][cmd]: a bridge command, see XS_CMD. */
	command: 0x28,
} as const;

export const XS_CMD = {
	hello: 1,
	bootsel: 2,
	restartPad: 3,
	/** Handled on the nRF itself: re-run the RX-wire test. */
	probe: 0x80,
} as const;

export const XS_RESTORE_DEFAULTS = 0xff;

/** kXsSettingsVersion in xs_settings.hpp; the field numbers below follow it. */
export const XS_VERSION = 2;

/** XsField in xs_settings.hpp. */
export const XS_FIELD = {
	gyroMode: 0,
	gyroAxis: 1,
	gyroSensitivity: 2,
	gyroCurve: 3,
	gyroDeadzone: 4,
	gyroSmoothing: 5,
	gyroInvert: 6,
	padSticks: 7,
	rumbleToPad: 8,
	paddleL4: 9,
	paddleL5: 10,
	paddleR4: 11,
	paddleR5: 12,
} as const;

/** XsAction: what a back paddle presses. */
export const XS_ACTIONS = [
	'— none —',
	'A',
	'B',
	'X',
	'Y',
	'LB',
	'RB',
	'L3',
	'R3',
	'Menu',
	'View',
	'D-pad up',
	'D-pad down',
	'D-pad left',
	'D-pad right',
	'Guide (Xbox)',
] as const;

export const XS_GYRO_MODES = ['Off', 'Always', 'While right pad touched', 'While LT held (aim)'] as const;
export const XS_GYRO_AXES = ['Yaw (turn)', 'Roll (tilt)'] as const;

/** UARTE ERRORSRC bits, as the nRF ORs them together. */
const UART_ERROR_NAMES: [number, string][] = [
	[1, 'overrun'],
	[2, 'parity'],
	[4, 'framing'],
	[8, 'break'],
];

export interface XsGyroSample {
	gx: number;
	gy: number;
	gz: number;
	/** Controller IMU clock, µs; only differences are meaningful. */
	timestampUs: number;
	rightPadTouched: boolean;
	aimHeld: boolean;
}

export interface XsReply {
	version: number;
	/** The setting bytes, or null when the table is another version (field numbers differ). */
	values: number[] | null;
	bridgeAlive: boolean;
	padMounted: boolean;
	padReady: boolean;
	padVid: number;
	padPid: number;
	badFrames: number;
	uart: {
		rxBytes: number;
		lineErrors: number;
		errorNames: string[];
		decoderBad: number;
		lost: number;
		ringOverruns: number;
	} | null;
	/** Result of the RX-wire test, or '' when none has run. */
	probe: string;
	/** kLinkRevision reported by the bridge (0 = too old to say) and built into the nRF. */
	linkRevision: { bridge: number; nrf: number } | null;
	/** Application base of the running bootloader layout. */
	appBase: number | null;
	gyro: XsGyroSample | null;
}

const u16 = (p: Uint8Array, o: number) => p[o] | (p[o + 1] << 8);
const u32 = (p: Uint8Array, o: number) => (p[o] | (p[o + 1] << 8) | (p[o + 2] << 16) | (p[o + 3] << 24)) >>> 0;
const s16 = (p: Uint8Array, o: number) => {
	const v = u16(p, o);
	return v > 32767 ? v - 65536 : v;
};

function probeText(pr: number): string {
	if (!(pr & 8)) return '';
	if (pr & 1) return 'RX wire driven high by the RP2040 (OK)';
	if (!(pr & 2)) return 'RX wire held LOW: shorted to GND or a damaged pin';
	if (!(pr & 4)) return 'RX wire shorted to TX';
	return 'RX wire floating: no connection to the RP2040';
}

/** Decode an 0xAE payload (after readFrame strips [0xAE][len]). */
export function parseXsReply(p: Uint8Array | null): XsReply | null {
	if (!p || p.length < 2) return null;
	const version = p[0];
	const count = p[1];
	const d = 2 + count;
	if (p.length < d) return null;
	const values = version === XS_VERSION ? Array.from(p.subarray(2, d)) : null;
	const out: XsReply = {
		version,
		values,
		bridgeAlive: false,
		padMounted: false,
		padReady: false,
		padVid: 0,
		padPid: 0,
		badFrames: 0,
		uart: null,
		probe: '',
		linkRevision: null,
		appBase: null,
		gyro: null,
	};
	if (p.length < d + 10) return out;
	const flags = p[d + 1];
	out.bridgeAlive = !!p[d];
	out.padMounted = !!(flags & 1);
	out.padReady = !!(flags & 2);
	out.padVid = u16(p, d + 2);
	out.padPid = u16(p, d + 4);
	out.badFrames = u32(p, d + 6);
	if (p.length >= d + 31) {
		const src = p[d + 18];
		out.uart = {
			rxBytes: u32(p, d + 10),
			lineErrors: u32(p, d + 14),
			errorNames: UART_ERROR_NAMES.filter(([b]) => src & b).map(([, n]) => n),
			decoderBad: u32(p, d + 19),
			lost: u32(p, d + 23),
			ringOverruns: u32(p, d + 27),
		};
	}
	if (p.length > d + 31) out.probe = probeText(p[d + 31]);
	if (p.length > d + 33) out.linkRevision = { bridge: p[d + 32], nrf: p[d + 33] };
	if (p.length > d + 34) out.appBase = p[d + 34] << 12;
	if (p.length > d + 45) {
		const g = d + 35;
		const gate = p[g + 10];
		out.gyro = {
			gx: s16(p, g),
			gy: s16(p, g + 2),
			gz: s16(p, g + 4),
			timestampUs: u32(p, g + 6),
			rightPadTouched: !!(gate & 1),
			aimHeld: !!(gate & 2),
		};
	}
	return out;
}

/** The gyro part of XsSettings::mapper_config(), from the raw setting bytes. */
export interface XsGyroConfig {
	mode: number;
	roll: boolean;
	fullScaleDps: number;
	curve: number;
	deadzone: number;
	smoothing: number;
	invertX: boolean;
	invertY: boolean;
}

export function gyroConfig(v: readonly number[]): XsGyroConfig {
	return {
		mode: v[XS_FIELD.gyroMode],
		roll: v[XS_FIELD.gyroAxis] === 1,
		fullScaleDps: 3600 / Math.max(1, v[XS_FIELD.gyroSensitivity]),
		curve: v[XS_FIELD.gyroCurve] / 100,
		deadzone: Math.min(0.9, v[XS_FIELD.gyroDeadzone] / 100),
		smoothing: 1 - (0.9 * v[XS_FIELD.gyroSmoothing]) / 100,
		invertX: !!(v[XS_FIELD.gyroInvert] & 1),
		invertY: !!(v[XS_FIELD.gyroInvert] & 2),
	};
}

/** Stick deflection (0..1) for a rotation speed, as Mapper::map() shapes it. */
export function shapeGyro(speedDps: number, c: XsGyroConfig): number {
	if (speedDps <= 0) return 0;
	const curved = Math.pow(Math.min(1, speedDps / Math.max(1, c.fullScaleDps)), c.curve);
	return c.deadzone + (1 - c.deadzone) * curved;
}

// Constants of mapper.cpp.
const NOMINAL_FRAME_US = 4000;
const STILL_DELTA_DPS = 3;
const STILL_BIAS_DPS = 6;
const STILL_TIME_US = 500000;
const BIAS_FOLLOW = 0.02;
const NOISE_DPS = 1;
const COUNTS_PER_DPS = 16.384;

/**
 * Port of Mapper::update_gyro() and the gyro part of Mapper::map(): bias
 * calibration while the controller lies still, smoothing, response curve and
 * dead-zone offset. Fed the samples the panel polls, which arrive far less
 * often than the 4 ms the firmware sees; dt scales the filters the same way.
 */
export class GyroSim {
	calibrated = false;
	active = false;
	/** Smoothed rotation speed in stick space, dps. */
	speed = 0;
	/** Right-stick output, -1..1. */
	rx = 0;
	ry = 0;

	private bias = [0, 0, 0];
	private prev = [0, 0, 0];
	private stillUs = 0;
	private vx = 0;
	private vy = 0;
	private lastTs: number | null = null;

	reset() {
		Object.assign(this, { calibrated: false, active: false, speed: 0, rx: 0, ry: 0, stillUs: 0, vx: 0, vy: 0 });
		this.bias = [0, 0, 0];
		this.prev = [0, 0, 0];
		this.lastTs = null;
	}

	/** Returns false when the sample repeats the previous one. */
	push(s: XsGyroSample, c: XsGyroConfig): boolean {
		if (s.timestampUs === this.lastTs) return false;
		let dt = this.lastTs === null ? NOMINAL_FRAME_US : (s.timestampUs - this.lastTs) >>> 0;
		this.lastTs = s.timestampUs;
		if (dt <= 0 || dt > 200000) dt = NOMINAL_FRAME_US;
		const frames = dt / NOMINAL_FRAME_US;
		const raw = [s.gx, s.gy, s.gz];

		let still = true;
		for (let i = 0; i < 3; i++) {
			if (Math.abs(raw[i] - this.prev[i]) > STILL_DELTA_DPS * COUNTS_PER_DPS) still = false;
			if (this.calibrated && Math.abs(raw[i] - this.bias[i]) > STILL_BIAS_DPS * COUNTS_PER_DPS) still = false;
			this.prev[i] = raw[i];
		}
		this.stillUs = still ? this.stillUs + dt : 0;
		if (this.stillUs >= STILL_TIME_US) {
			const follow = this.calibrated ? 1 - Math.pow(1 - BIAS_FOLLOW, frames) : 1;
			for (let i = 0; i < 3; i++) this.bias[i] += (raw[i] - this.bias[i]) * follow;
			this.calibrated = true;
		}

		this.active = c.mode === 1 || (c.mode === 2 && s.rightPadTouched) || (c.mode === 3 && s.aimHeld);
		if (!this.active || !this.calibrated) {
			this.vx = this.vy = 0;
		} else {
			const pitch = -(raw[0] - this.bias[0]) / COUNTS_PER_DPS;
			const roll = (raw[1] - this.bias[1]) / COUNTS_PER_DPS;
			const yaw = (raw[2] - this.bias[2]) / COUNTS_PER_DPS;
			let x = -(c.roll ? roll : yaw);
			let y = pitch;
			if (c.invertX) x = -x;
			if (c.invertY) y = -y;
			if (Math.hypot(x, y) < NOISE_DPS) x = y = 0;
			const alpha = 1 - Math.pow(1 - Math.min(1, Math.max(0.01, c.smoothing)), frames);
			this.vx += (x - this.vx) * alpha;
			this.vy += (y - this.vy) * alpha;
		}
		this.speed = Math.hypot(this.vx, this.vy);
		const shaped = shapeGyro(this.speed, c);
		this.rx = this.speed > 0 ? (this.vx / this.speed) * shaped : 0;
		this.ry = this.speed > 0 ? (this.vy / this.speed) * shaped : 0;
		return true;
	}
}
