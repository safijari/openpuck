import { describe, expect, it } from 'vitest';
import { buildXsReply } from '../fixtures';
import {
	GyroSim,
	XS_ACTIONS,
	XS_FIELD,
	XS_MOUSE_CHOICE,
	XS_PAD,
	XS_VERSION,
	XS_PAD_CHOICES,
	gyroConfig,
	gyroGate,
	parseXsReply,
	shapeGyro,
	xsHasExtras,
	xsHasRemap,
	xsPadChoice,
	xsWithPadChoice,
} from '../xs';

// A table as saved by a puck without the extra fields: gyro while LT is held, yaw, 360 dps full
// scale, curve 70 %, dead-zone offset 20 %, smoothing 70 %, pads as sticks,
// rumble on the pad, paddles unbound.
const DEFAULTS = [3, 0, 10, 70, 20, 70, 0, 3, 1, 0, 0, 0, 0];

function reply(opts: { version?: number; gyro?: number[]; gate?: number; ts?: number } = {}): Uint8Array {
	const v = opts.version ?? XS_VERSION;
	const bytes = [v, DEFAULTS.length, ...DEFAULTS];
	// alive, flags (mounted + ready), vid 045e, pid 0b12, badFrames 7
	bytes.push(1, 3, 0x5e, 0x04, 0x12, 0x0b, 7, 0, 0, 0);
	// rxBytes 1000, lineErrors 2, errorSrc framing, decoderBad 3, lost 4, overruns 5
	bytes.push(0xe8, 0x03, 0, 0, 2, 0, 0, 0, 4, 3, 0, 0, 0, 4, 0, 0, 0, 5, 0, 0, 0);
	// probe OK, bridge rev 2, nrf rev 2, app base 0x27000
	bytes.push(9, 2, 2, 0x27);
	const [gx, gy, gz] = opts.gyro ?? [0, 0, 0];
	const ts = opts.ts ?? 1000;
	for (const g of [gx, gy, gz]) bytes.push(g & 0xff, (g >> 8) & 0xff);
	bytes.push(ts & 0xff, (ts >> 8) & 0xff, (ts >> 16) & 0xff, (ts >>> 24) & 0xff, opts.gate ?? 0);
	return new Uint8Array(bytes);
}

describe('parseXsReply', () => {
	it('decodes settings, bridge state and the gyro sample', () => {
		const r = parseXsReply(reply({ gyro: [-100, 200, -300], gate: 2, ts: 123456 }))!;
		expect(r.values).toEqual(DEFAULTS);
		expect(r.bridgeAlive).toBe(true);
		expect(r.padReady).toBe(true);
		expect([r.padVid, r.padPid]).toEqual([0x045e, 0x0b12]);
		expect(r.badFrames).toBe(7);
		expect(r.uart).toMatchObject({ rxBytes: 1000, lineErrors: 2, errorNames: ['framing'], lost: 4 });
		expect(r.probe).toMatch(/OK/);
		expect(r.linkRevision).toEqual({ bridge: 2, nrf: 2 });
		expect(r.appBase).toBe(0x27000);
		expect(r.gyro).toEqual({
			gx: -100,
			gy: 200,
			gz: -300,
			timestampUs: 123456,
			rightPadTouched: false,
			aimHeld: true,
			leftGrip: false,
			rightGrip: false,
			button: false,
		});
	});

	it('withholds the values of another table version', () => {
		expect(parseXsReply(reply({ version: 1 }))!.values).toBeNull();
	});

	it('reads replies from firmware without the gyro tail', () => {
		const r = parseXsReply(reply().subarray(0, 2 + DEFAULTS.length + 35))!;
		expect(r.appBase).toBe(0x27000);
		expect(r.gyro).toBeNull();
	});
});

describe('gyro mapping', () => {
	const c = gyroConfig(DEFAULTS);

	it('matches the firmware settings conversion', () => {
		expect(c.fullScaleDps).toBe(360);
		expect(c.curve).toBeCloseTo(0.7);
		expect(c.smoothing).toBeCloseTo(0.37);
	});

	it('lifts any motion over the dead zone and saturates at full scale', () => {
		expect(shapeGyro(0, c)).toBe(0);
		expect(shapeGyro(1, c)).toBeGreaterThan(0.2);
		expect(shapeGyro(360, c)).toBeCloseTo(1);
		expect(shapeGyro(1000, c)).toBeCloseTo(1);
	});

	it('calibrates while still, then turns right for a right-hand yaw', () => {
		const sim = new GyroSim();
		const sample = (gz: number, ts: number) => ({
			gx: 0,
			gy: 0,
			gz,
			timestampUs: ts,
			rightPadTouched: false,
			aimHeld: true,
			leftGrip: false,
			rightGrip: false,
			button: false,
		});
		let ts = 0;
		for (let i = 0; i < 40; i++) sim.push(sample(20, (ts += 20000)), c);
		expect(sim.calibrated).toBe(true);
		// Turning right is a negative yaw rate: 90 dps below the zero point.
		for (let i = 0; i < 20; i++) sim.push(sample(20 - 90 * 16.384, (ts += 20000)), c);
		expect(sim.active).toBe(true);
		expect(sim.rx).toBeGreaterThan(0.5);
		expect(Math.abs(sim.ry)).toBeLessThan(0.01);
	});

	it('stays neutral while the gate is closed', () => {
		const sim = new GyroSim();
		let ts = 0;
		for (let i = 0; i < 60; i++) {
			const gz = i < 40 ? 0 : -2000;
			sim.push(
				{
					gx: 0,
					gy: 0,
					gz,
					timestampUs: (ts += 20000),
					rightPadTouched: false,
					aimHeld: false,
					leftGrip: false,
					rightGrip: false,
					button: false,
				},
				c,
			);
		}
		expect(sim.active).toBe(false);
		expect(sim.rx).toBe(0);
	});
});

describe('grip gates and appended fields', () => {
	const sample = (leftGrip: boolean, rightGrip: boolean) => ({
		gx: 0,
		gy: 0,
		gz: 0,
		timestampUs: 0,
		rightPadTouched: false,
		aimHeld: false,
		leftGrip,
		rightGrip,
		button: false,
	});

	it('opens the gyro for the grips each mode asks for', () => {
		const open = (mode: number) =>
			[sample(false, false), sample(true, false), sample(false, true), sample(true, true)].map((s) =>
				gyroGate(mode, s),
			);
		expect(open(4)).toEqual([false, true, true, true]);
		expect(open(5)).toEqual([false, true, false, true]);
		expect(open(6)).toEqual([false, false, true, true]);
		expect(open(7)).toEqual([false, false, false, true]);
	});

	it('tells a table without the appended fields from a full one', () => {
		expect(xsHasExtras(DEFAULTS)).toBe(false);
		expect(xsHasExtras([...DEFAULTS, 16, 0, 1, 0, 1])).toBe(true);
	});

	it('numbers the actions like XsAction', () => {
		expect([XS_ACTIONS[9], XS_ACTIONS[15], XS_ACTIONS[16], XS_ACTIONS[17], XS_ACTIONS[18]]).toEqual([
			'Menu (Start)',
			'Guide (Xbox)',
			'Share',
			'LT',
			'RT',
		]);
	});
});

describe('trackpad choices', () => {
	it('round-trips every choice without touching the other trackpad', () => {
		XS_PAD_CHOICES.forEach((bits, p) => {
			const pad = p as 0 | 1;
			const other = (1 - p) as 0 | 1;
			bits.forEach((_, choice) => {
				const next = xsWithPadChoice(xsWithPadChoice(0, other, 2), pad, choice);
				expect(xsPadChoice(next, pad)).toBe(choice);
				expect(xsPadChoice(next, other)).toBe(2);
			});
		});
	});

	it('reads tables saved before the crossed choices', () => {
		expect([xsPadChoice(3, 0), xsPadChoice(3, 1)]).toEqual([1, 2]);
		expect(xsPadChoice(7, 0)).toBe(3);
		expect(xsPadChoice(XS_PAD.rightToMouseStick | XS_PAD.rightToRight, 1)).toBe(XS_MOUSE_CHOICE);
	});
});

describe('console state', () => {
	it('is read from the bytes after the gyro sample, and absent on older firmware', () => {
		const old = reply();
		expect(parseXsReply(old)?.console).toBeNull();
		const p = new Uint8Array([...old, 1 | 4, 3, 0x2c, 0x01]);
		expect(parseXsReply(p)?.console).toEqual({
			configured: true,
			suspended: false,
			authDone: true,
			packets: 300,
		});
	});
});

describe('profiles and the gyro button', () => {
	const values = Array.from({ length: 39 }, () => 0);
	const reply = (gate: number, tail: number[]) => {
		const p = new Uint8Array(2 + values.length + 50 + tail.length);
		p.set([2, values.length, ...values]);
		p[2 + values.length + 45] = gate;
		p.set(tail, 2 + values.length + 50);
		return parseXsReply(p)!;
	};

	it('reads the profile in use, and does without on older firmware', () => {
		expect(reply(0, [2, 4]).profile).toEqual({ active: 2, count: 4 });
		expect(reply(0, []).profile).toBeNull();
		expect(reply(16, []).gyro?.button).toBe(true);
	});

	it('opens the gyro as Mapper::gyro_active() does', () => {
		const run = (mode: number, buttonMode: number) => {
			const v = [...values];
			Object.assign(v, { 0: mode, 2: 10, 3: 100, 27: 1, 28: buttonMode });
			const sim = new GyroSim();
			let timestampUs = 0;
			return [false, true, false, true, false].map((button) => {
				const s = { gx: 0, gy: 0, gz: 0, timestampUs: (timestampUs += 4000), button };
				sim.push({ ...s, rightPadTouched: false, aimHeld: false, leftGrip: false, rightGrip: false }, gyroConfig(v));
				return sim.active;
			});
		};
		expect(run(0, 0)).toEqual([false, true, false, true, false]);
		expect(run(1, 1)).toEqual([true, false, true, false, true]);
		expect(run(0, 2)).toEqual([false, true, true, false, false]);
		expect(run(1, 2)).toEqual([true, false, false, true, true]);
	});
});

describe('demo fixture', () => {
	it('carries every settings field and a profile', () => {
		const r = parseXsReply(buildXsReply());
		expect(r?.values).toHaveLength(Math.max(...Object.values(XS_FIELD)) + 1);
		expect(xsHasRemap(r!.values!)).toBe(true);
		expect(xsHasRemap(r!.values!.slice(0, XS_FIELD.a))).toBe(false);
		expect(r?.profile).toEqual({ active: 1, count: 4 });
		expect(r?.console?.authDone).toBe(true);
		expect(r?.padReady).toBe(true);
	});
});
