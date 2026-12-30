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
/** Set command in place of a field: switch to profile `value`. */
export const XS_SELECT_PROFILE = 0xfe;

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
	qam: 13,
	swapAbXy: 14,
	padHaptics: 15,
	ledBright: 16,
	steamRumble: 17,
	padMouseSpeed: 18,
	padMouseDeadzone: 19,
	leftPadClick: 20,
	rightPadClick: 21,
	leftPadZones: 22,
	zoneUp: 23,
	zoneRight: 24,
	zoneDown: 25,
	zoneLeft: 26,
	gyroButton: 27,
	gyroButtonMode: 28,
	leftStickDeadzone: 29,
	leftStickCurve: 30,
	rightStickDeadzone: 31,
	rightStickCurve: 32,
	leftTriggerStart: 33,
	leftTriggerFull: 34,
	rightTriggerStart: 35,
	rightTriggerFull: 36,
	profileChord: 37,
	// Not offered: the console shows every wired controller as plugged in,
	// Microsoft's own included, whatever battery level it reports.
	battery: 38,
	padMouseGlide: 39,
	padMouseDiv: 40,
	// RemapButton in mapper.hpp: 0 keeps the button's own function, XS_NOTHING
	// silences it.
	a: 41,
	b: 42,
	x: 43,
	y: 44,
	lb: 45,
	rb: 46,
	l3: 47,
	r3: 48,
	menu: 49,
	view: 50,
	dpadUp: 51,
	dpadDown: 52,
	dpadLeft: 53,
	dpadRight: 54,
	guide: 55,
	lt: 56,
	rt: 57,
} as const;

/** Bits of XS_FIELD.padSticks. */
export const XS_PAD = {
	leftToLeft: 1,
	rightToRight: 2,
	leftToDpad8: 4,
	leftToRight: 8,
	rightToLeft: 16,
	leftToDpad4: 32,
	rightToMouseStick: 64,
} as const;

/** The bit for each choice of PAD_STICK_OPTS (off, left stick, right stick), per trackpad; then XS_DPAD_OPTS or XS_MOUSE_CHOICE. */
export const XS_PAD_CHOICES: readonly (readonly number[])[] = [
	[0, XS_PAD.leftToLeft, XS_PAD.leftToRight, XS_PAD.leftToDpad8, XS_PAD.leftToDpad4],
	[0, XS_PAD.rightToLeft, XS_PAD.rightToRight, XS_PAD.rightToMouseStick],
];

export const XS_MOUSE_CHOICE = 3;
export const XS_DPAD_OPTS: readonly [number, string][] = [
	[4, 'D-pad (4-way)'],
	[3, 'D-pad (8-way)'],
];

export function xsPadChoice(padSticks: number, pad: 0 | 1): number {
	// The last one set wins: D-pad and mouse go before a stick, as in the firmware.
	return XS_PAD_CHOICES[pad].findLastIndex((bit) => !bit || (padSticks & bit) !== 0);
}

/** padSticks with one trackpad's choice replaced. */
export function xsWithPadChoice(padSticks: number, pad: 0 | 1, choice: number): number {
	const mine = XS_PAD_CHOICES[pad].reduce((a, b) => a | b, 0);
	return (padSticks & ~mine) | XS_PAD_CHOICES[pad][choice];
}

/**
 * Fields are only ever appended, so a shorter table is older firmware: it lacks
 * QAM and everything after it, and clamps the action and gyro-mode values that
 * came with them to its own last one.
 */
export const xsHasExtras = (v: readonly number[]) => v.length > XS_FIELD.steamRumble;
/** The right trackpad can steer the right stick by finger speed. */
export const xsHasMouse = (v: readonly number[]) => v.length > XS_FIELD.padMouseDeadzone;
/** Profiles, trackpad clicks, gyro button, stick and trigger shaping, battery. */
export const xsHasProfiles = (v: readonly number[]) => v.length > XS_FIELD.battery;
/** The mouse-like trackpad has the divisor and friction of the trackpad mouse. */
export const xsHasGlide = (v: readonly number[]) => v.length > XS_FIELD.padMouseDiv;

/** Every button can press something else, not only the paddles, QAM and trackpads. */
export const xsHasRemap = (v: readonly number[]) => v.length > XS_FIELD.rt;

/** How many XS_ACTIONS / XS_GYRO_MODES firmware without the extras knows. */
export const XS_OLD_ACTIONS = 16;
export const XS_OLD_GYRO_MODES = 4;

/** ActNothing in xs_settings.hpp. */
export const XS_NOTHING = 63;
/** XsAction: what a remapped button presses. */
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
	'Menu (Start)',
	'View (Back)',
	'D-pad up',
	'D-pad down',
	'D-pad left',
	'D-pad right',
	'Guide (Xbox)',
	'Share',
	'LT',
	'RT',
] as const;

export const XS_GYRO_MODES = [
	'Off',
	'Always',
	'While right pad touched',
	'While LT held (aim)',
	'While either grip held',
	'While left grip held',
	'While right grip held',
	'While both grips held',
] as const;
/** kGyroButtons in xs_settings.cpp. */
export const XS_GYRO_BUTTONS = [
	'— none —',
	'L4',
	'L5',
	'R4',
	'R5',
	'QAM (3 dots)',
	'Left trackpad click',
	'Right trackpad click',
] as const;
export const XS_GYRO_BUTTON_MODES = ['Hold: gyro on', 'Hold: gyro paused', 'Press: gyro on / off'] as const;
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
	leftGrip: boolean;
	rightGrip: boolean;
	/** The button reserved for the gyro. */
	button: boolean;
}

/** Which firmware image a board runs (build_stamp.hpp). */
export interface XsStamp {
	/** Equal ids mean the same firmware. */
	id: number;
	/** Unix time of the build. */
	time: number;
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
	/** How the console sees the puck; null on older firmware. */
	console: { configured: boolean; suspended: boolean; packets: number; authDone: boolean } | null;
	/** Settings profile in use; null on firmware without profiles. */
	profile: { active: number; count: number } | null;
	/** The images the boards run; null on firmware that does not say. */
	builds: { nrf52840: XsStamp | null; rp2040: XsStamp | null };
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
		console: null,
		profile: null,
		builds: { nrf52840: null, rp2040: null },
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
			leftGrip: !!(gate & 4),
			rightGrip: !!(gate & 8),
			button: !!(gate & 16),
		};
	}
	if (p.length >= d + 50) {
		const c = d + 46;
		out.console = {
			configured: !!(p[c] & 1),
			suspended: !!(p[c] & 2),
			// XB_AUTH_DONE in mode_xbone.h
			authDone: p[c + 1] === 3,
			packets: u16(p, c + 2),
		};
	}
	if (p.length >= d + 52) out.profile = { active: p[d + 50], count: p[d + 51] };
	if (p.length >= d + 68) {
		const stamp = (o: number) => (u32(p, o) ? { id: u32(p, o), time: u32(p, o + 4) } : null);
		out.builds = { nrf52840: stamp(d + 52), rp2040: stamp(d + 60) };
	}
	return out;
}

/** The gyro part of XsSettings::mapper_config(), from the raw setting bytes. */
export interface XsGyroConfig {
	mode: number;
	/** 0 none; otherwise buttonMode says what the reserved button does. */
	button: number;
	buttonMode: number;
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
		button: v[XS_FIELD.gyroButton] ?? 0,
		buttonMode: v[XS_FIELD.gyroButtonMode] ?? 0,
		roll: v[XS_FIELD.gyroAxis] === 1,
		fullScaleDps: 3600 / Math.max(1, v[XS_FIELD.gyroSensitivity]),
		curve: v[XS_FIELD.gyroCurve] / 100,
		deadzone: Math.min(0.9, v[XS_FIELD.gyroDeadzone] / 100),
		smoothing: 1 - (0.9 * v[XS_FIELD.gyroSmoothing]) / 100,
		invertX: !!(v[XS_FIELD.gyroInvert] & 1),
		invertY: !!(v[XS_FIELD.gyroInvert] & 2),
	};
}

/** gyro_gate() in mapper.cpp: whether the mode's condition holds for this sample. */
export function gyroGate(mode: number, s: XsGyroSample): boolean {
	switch (mode) {
		case 1:
			return true;
		case 2:
			return s.rightPadTouched;
		case 3:
			return s.aimHeld;
		case 4:
			return s.leftGrip || s.rightGrip;
		case 5:
			return s.leftGrip;
		case 6:
			return s.rightGrip;
		case 7:
			return s.leftGrip && s.rightGrip;
		default:
			return false;
	}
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
	private toggled = false;
	private held = false;

	reset() {
		Object.assign(this, { calibrated: false, active: false, speed: 0, rx: 0, ry: 0, stillUs: 0, vx: 0, vy: 0 });
		this.bias = [0, 0, 0];
		this.prev = [0, 0, 0];
		this.lastTs = null;
		this.toggled = this.held = false;
	}

	/** Mapper::gyro_active(). */
	private gate(s: XsGyroSample, c: XsGyroConfig): boolean {
		const gate = gyroGate(c.mode, s);
		if (!c.button) return gate;
		if (s.button && !this.held) this.toggled = !this.toggled;
		this.held = s.button;
		if (c.buttonMode === 1) return gate && !s.button;
		if (c.buttonMode === 2) return c.mode === 0 ? this.toggled : gate && !this.toggled;
		return gate || s.button;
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

		this.active = this.gate(s, c);
		if (!this.active || !this.calibrated) {
			this.vx = this.vy = 0;
		} else {
			const pitch = (raw[0] - this.bias[0]) / COUNTS_PER_DPS;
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
