import { describe, expect, it } from 'vitest';
import {
	bindingProblem,
	decodeBindings,
	describeOutput,
	describeTrigger,
	encodeBinding,
	filterSavable,
	lzHasRStickVirtual,
	lzLegacyMaskToV2,
	lzPanelV2,
	lzPow2,
	lzRecSize,
	lzV2MaskToLegacy,
	lzV2Ops,
	LZO,
	LZ_MAX,
	LZ_KEYS,
	btnLabel,
	type LizardBinding,
} from '../lizard';

/** Build a dump frame the way the firmware sends one: [0xAA][count][count*recSize]. */
function frame(bindings: LizardBinding[], v2 = false): Uint8Array {
	const recSize = v2 ? 24 : 16;
	const buf = new Uint8Array(2 + bindings.length * recSize);
	buf[0] = 0xaa;
	buf[1] = bindings.length;
	bindings.forEach((b, i) => {
		const q = 2 + i * recSize;
		buf[q] = b.outType;
		for (let k = 0; k < 7; k++) buf[q + 1 + k] = b.od[k] ?? 0;
		if (v2) {
			for (let k = 0; k < 8; k++) buf[q + 8 + k] = Math.floor(b.trig / Math.pow(2, 8 * k)) & 0xff;
			for (let k = 0; k < 8; k++) buf[q + 16 + k] = Math.floor(b.hold / Math.pow(2, 8 * k)) & 0xff;
		} else {
			// Legacy frames carry the pre-v2 4-byte encoding; the decoder converts.
			const t = lzV2MaskToLegacy(b.trig);
			const h = lzV2MaskToLegacy(b.hold);
			for (let k = 0; k < 4; k++) buf[q + 8 + k] = Math.floor(t / Math.pow(2, 8 * k)) & 0xff;
			for (let k = 0; k < 4; k++) buf[q + 12 + k] = Math.floor(h / Math.pow(2, 8 * k)) & 0xff;
		}
	});
	return buf;
}

describe('lizard bindings', () => {
	const ctrlC: LizardBinding = { outType: LZO.KBD, od: [0x01, 0x06, 0, 0, 0, 0, 0], trig: 0x1, hold: 0 };
	const gyroLook: LizardBinding = { outType: LZO.AXIS, od: [2, 1, 0, 0, 0, 0, 0], trig: 0, hold: 0 };

	it('round-trips a binding through encode and decode', () => {
		const decoded = decodeBindings(frame([ctrlC]), 1);
		expect(decoded[0]).toEqual(ctrlC);
	});

	it('survives the legacy 4-byte mask conversion losslessly', () => {
		// The L-stick deflection bits move from 0x10..0x80 (bits 28-31 of the
		// legacy word) to 2^32..2^35 in the v2 representation.
		const b: LizardBinding = {
			outType: LZO.MBTN,
			od: [1, 0, 0, 0, 0, 0, 0],
			trig: lzPow2(35),
			hold: lzPow2(32),
		};
		expect(lzLegacyMaskToV2(0x80000000)).toBe(lzPow2(35));
		expect(lzV2MaskToLegacy(lzPow2(35))).toBe(0x80000000);
		const decoded = decodeBindings(frame([b]), 1)[0];
		expect(decoded.trig).toBe(lzPow2(35));
		expect(decoded.hold).toBe(lzPow2(32));
	});

	it('round-trips the R-stick bits through a v2 frame', () => {
		// 2^36+ is the whole point of the 8-byte mask: a u32 `>>> 0` would eat it.
		const b: LizardBinding = { outType: LZO.MBTN, od: [1, 0, 0, 0, 0, 0, 0], trig: lzPow2(39), hold: 0 };
		const decoded = decodeBindings(frame([b], true), 1, 24)[0];
		expect(decoded.trig).toBe(lzPow2(39));
		expect(lzHasRStickVirtual(decoded.trig)).toBe(true);
		expect(lzHasRStickVirtual(0x8000)).toBe(false);
	});

	it('encodes 26 bytes on v2 and 18 on legacy', () => {
		const b: LizardBinding = { outType: LZO.MBTN, od: [1, 0, 0, 0, 0, 0, 0], trig: lzPow2(36), hold: 0 };
		expect(encodeBinding(0, b, true, 0x18)).toHaveLength(26);
		expect(encodeBinding(0, b)).toHaveLength(18);
		// The legacy command drops bits that only exist on v2 firmware.
		const enc = encodeBinding(0, b);
		expect(enc[0]).toBe(0x12);
		expect(enc).toHaveLength(18);
	});

	it('decodes a full 32-binding map', () => {
		const many = Array.from({ length: LZ_MAX }, (_, i) => ({ ...ctrlC, trig: 1 << (i % 28) }));
		expect(decodeBindings(frame(many), LZ_MAX)).toHaveLength(LZ_MAX);
	});

	it('pads a short payload to the 7 bytes the wire format expects', () => {
		const enc = encodeBinding(0, { outType: LZO.MBTN, od: [1], trig: 0x2, hold: 0 });
		expect(enc).toHaveLength(18); // op + index + outType + 7 od + 4 trig + 4 hold
		expect(enc.slice(3, 10)).toEqual([1, 0, 0, 0, 0, 0, 0]);
	});

	it('drops a digital binding with no trigger and no hold', () => {
		// Without a trigger the firmware skips its guard and the binding fires
		// forever -- it would type or click without stopping.
		const orphan: LizardBinding = { outType: LZO.KBD, od: [0, 0x04, 0, 0, 0, 0, 0], trig: 0, hold: 0 };
		expect(filterSavable([ctrlC, orphan])).toEqual([ctrlC]);
	});

	it('keeps an analog binding that has no trigger', () => {
		// Analog outputs are driven by a source, so a missing trigger is normal.
		expect(filterSavable([gyroLook])).toEqual([gyroLook]);
	});

	it('drops disabled rows', () => {
		const none: LizardBinding = { outType: LZO.NONE, od: [0, 0, 0, 0, 0, 0, 0], trig: 0x4, hold: 0 };
		expect(filterSavable([none])).toEqual([]);
	});

	it('keeps a hold-only digital binding', () => {
		const holdOnly: LizardBinding = { outType: LZO.MBTN, od: [1, 0, 0, 0, 0, 0, 0], trig: 0, hold: 0x10 };
		expect(filterSavable([holdOnly])).toEqual([holdOnly]);
	});

	it('names known trigger bits and falls back to hex', () => {
		expect(btnLabel(0x1)).toBe('A');
		expect(btnLabel(lzPow2(35))).toBe('L-stick → up');
		expect(btnLabel(lzPow2(39))).toBe('R-stick → up');
		expect(btnLabel(0x123)).toBe('0x123');
		expect(btnLabel(0)).toBe('');
	});

	it('offers a keycode table with no duplicate values', () => {
		const values = LZ_KEYS.map(([v]) => v);
		expect(new Set(values).size).toBe(values.length);
	});
});

describe('v2 protocol selection', () => {
	it('keeps legacy ops below protocol 20', () => {
		expect(lzPanelV2(19)).toBe(false);
		expect(lzRecSize(19)).toBe(16);
	});

	it('uses the unshifted v2 ops at protocol 20', () => {
		expect(lzPanelV2(20)).toBe(true);
		expect(lzRecSize(20)).toBe(24);
		expect(lzV2Ops(20)).toEqual({ dump: 0x16, set: 0x17, save: 0x18, reset: 0x19 });
	});

	it('shifts the v2 ops one slot at protocol 21 (0x16 became rumble-test)', () => {
		expect(lzV2Ops(21)).toEqual({ dump: 0x17, set: 0x18, save: 0x19, reset: 0x1a });
		expect(lzV2Ops(22)).toEqual({ dump: 0x17, set: 0x18, save: 0x19, reset: 0x1a });
	});
});

describe('binding descriptions', () => {
	const d = (b: Partial<LizardBinding>): LizardBinding => ({
		outType: LZO.KBD,
		od: [0, 0, 0, 0, 0, 0, 0],
		trig: 0,
		hold: 0,
		...b,
	});

	it('describes a modifier combo', () => {
		expect(describeOutput(d({ od: [0x03, 0x06, 0, 0, 0, 0, 0] }))).toBe('Ctrl + Shift + C');
	});

	it('describes multi-key chords', () => {
		// 0x06 = C, 0x07 = D, 0x09 = F (HID keycodes: A starts at 0x04).
		expect(describeOutput(d({ od: [0x02, 0x06, 0x07, 0x09, 0, 0, 0] }))).toBe('Shift + C + D + F');
	});

	it('describes a modifier-only binding', () => {
		expect(describeOutput(d({ od: [0x04, 0, 0, 0, 0, 0, 0] }))).toBe('Alt');
	});

	it('says so when a keyboard binding has nothing set', () => {
		expect(describeOutput(d({}))).toBe('no key set');
	});

	it('describes the non-keyboard outputs', () => {
		expect(describeOutput(d({ outType: LZO.MBTN, od: [2, 0, 0, 0, 0, 0, 0] }))).toBe('Right click');
		expect(describeOutput(d({ outType: LZO.CONSUMER, od: [2, 0, 0, 0, 0, 0, 0] }))).toBe('Volume −');
		expect(describeOutput(d({ outType: LZO.SCROLL }))).toBe('Scroll wheel');
		expect(describeOutput(d({ outType: LZO.NONE }))).toBe('disabled');
	});

	it('describes triggers with and without a hold', () => {
		expect(describeTrigger(d({ trig: 0x1 }))).toBe('A');
		expect(describeTrigger(d({ trig: 0x1, hold: 0x20000 }))).toBe('A + hold L4 (back upper-left)');
		expect(describeTrigger(d({ hold: 0x20000 }))).toBe('hold L4 (back upper-left)');
		expect(describeTrigger(d({}))).toBe('');
	});

	it('describes an analog source instead of a trigger', () => {
		expect(describeTrigger(d({ outType: LZO.AXIS, od: [0, 0, 0, 0, 0, 0, 0] }))).toBe('Right trackpad');
		expect(describeTrigger(d({ outType: LZO.AXIS, od: [3, 0, 0, 0, 0, 0, 0] }))).toBe('Left trackpad');
		expect(describeTrigger(d({ outType: LZO.AXIS, od: [4, 0, 0, 0, 0, 0, 0] }))).toBe('Right stick');
		expect(describeTrigger(d({ outType: LZO.AXIS, od: [2, 1, 0, 0, 0, 0, 0] }))).toBe('Gyro, while right pad touched');
		expect(describeTrigger(d({ outType: LZO.SCROLL }))).toBe('Left trackpad');
	});

	it('flags exactly the rows filterSavable would drop', () => {
		const orphan = d({ trig: 0, hold: 0, od: [0x01, 0x06, 0, 0, 0, 0, 0] });
		const disabled = d({ outType: LZO.NONE, trig: 0x1 });
		const good = d({ trig: 0x1, od: [0x01, 0x06, 0, 0, 0, 0, 0] });
		expect(bindingProblem(orphan)).toMatch(/No trigger/);
		expect(bindingProblem(disabled)).toMatch(/Disabled/);
		expect(bindingProblem(good)).toBeNull();
		// The flag and the save filter must agree, or the UI lies about what saves.
		expect(filterSavable([orphan, disabled, good])).toEqual([good]);
	});

	it('flags a keyboard row with a trigger but no key', () => {
		expect(bindingProblem(d({ trig: 0x1 }))).toMatch(/No key/);
	});

	it('accepts a keyboard row whose key sits past the first slot', () => {
		expect(bindingProblem(d({ trig: 0x1, od: [0, 0, 0, 0, 0, 0x06, 0] }))).toBeNull();
	});
});
