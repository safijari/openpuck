import { describe, expect, it } from 'vitest';
import { chunkWrites, frameSize, takeFrame } from '../stream';

const frame = (marker: number, payload: number[]) => [marker, payload.length, ...payload];
const u8 = (...parts: number[][]) => Uint8Array.from(parts.flat());

describe('takeFrame', () => {
	it('returns a complete frame with its header', () => {
		const r = takeFrame(u8(frame(0xa5, [1, 2, 3])), 0xa5);
		expect(Array.from(r.frame!)).toEqual([0xa5, 3, 1, 2, 3]);
		expect(r.consumed).toBe(5);
	});

	it('waits for a frame that is still arriving', () => {
		const whole = frame(0xa5, [1, 2, 3, 4, 5, 6]);
		for (let n = 0; n < whole.length; n++) {
			const r = takeFrame(Uint8Array.from(whole.slice(0, n)), 0xa5);
			expect(r.frame).toBeNull();
			expect(r.consumed).toBe(0);
		}
	});

	it('does not mistake a marker value inside a payload for a frame', () => {
		// The status payload carries 0xAD 0x01 mid-way; a marker search would
		// return that as a one-byte RF frame.
		const buf = u8(frame(0xa5, [9, 0xad, 1, 7]), frame(0xad, [42, 43]));
		const r = takeFrame(buf, 0xad);
		expect(Array.from(r.frame!)).toEqual([0xad, 2, 42, 43]);
		expect(r.consumed).toBe(buf.length);
	});

	it('takes the XS settings reply, the highest marker', () => {
		const buf = u8(frame(0xa5, [1]), frame(0xae, [2, 13, 0xa5]));
		expect(Array.from(takeFrame(buf, 0xae).frame!)).toEqual([0xae, 3, 2, 13, 0xa5]);
	});

	it('discards stale frames of other types ahead of the wanted one', () => {
		const buf = u8(frame(0xa7, [1]), frame(0xa5, [2]), frame(0xa5, [3]));
		const r = takeFrame(buf, 0xa5);
		expect(Array.from(r.frame!)).toEqual([0xa5, 1, 2]);
		// The second status frame stays queued for the next reader.
		expect(Array.from(buf.slice(r.consumed))).toEqual([0xa5, 1, 3]);
	});

	it('consumes unwanted frames even when the wanted one is absent', () => {
		const buf = u8(frame(0xa7, [1, 2]), [0xa5, 9, 1]);
		const r = takeFrame(buf, 0xa5);
		expect(r.frame).toBeNull();
		expect(r.consumed).toBe(4);
	});

	it('resynchronises past bytes that are not markers', () => {
		const r = takeFrame(u8([0x00, 0x13, 0xff], frame(0xa5, [5])), 0xa5);
		expect(Array.from(r.frame!)).toEqual([0xa5, 1, 5]);
		expect(r.consumed).toBe(6);
	});

	it('sizes a lizard dump by record count', () => {
		const rec = new Array(24).fill(7);
		const buf = u8([0xaa, 2], rec, rec, frame(0xa5, [1]));
		expect(frameSize(buf, 0, 24)).toBe(50);
		const lz = takeFrame(buf, 0xaa, 24);
		expect(lz.frame!.length).toBe(50);
		// Walking past it to the status frame needs the same record size.
		expect(Array.from(takeFrame(buf, 0xa5, 24).frame!)).toEqual([0xa5, 1, 1]);
		// One record short: still arriving.
		expect(takeFrame(buf.slice(0, 40), 0xaa, 24).frame).toBeNull();
	});
});

describe('chunkWrites', () => {
	it('keeps a short command whole', () => {
		expect(chunkWrites([0x02, 105, 1]).map((c) => Array.from(c))).toEqual([[0x02, 105, 1]]);
	});

	it('splits a bond-slot write at 20 bytes', () => {
		const cmd = Array.from({ length: 27 }, (_, i) => i);
		const parts = chunkWrites(cmd);
		expect(parts.map((c) => c.length)).toEqual([20, 7]);
		expect(parts.flatMap((c) => Array.from(c))).toEqual(cmd);
	});
});
