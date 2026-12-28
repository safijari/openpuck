import { describe, expect, it } from 'vitest';
import { GyroSim, XS_VERSION, gyroConfig, parseXsReply, shapeGyro } from '../xs';

// Default table of xs_settings.cpp: gyro while LT is held, yaw, 360 dps full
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
			sim.push({ gx: 0, gy: 0, gz, timestampUs: (ts += 20000), rightPadTouched: false, aimHeld: false }, c);
		}
		expect(sim.active).toBe(false);
		expect(sim.rx).toBe(0);
	});
});
