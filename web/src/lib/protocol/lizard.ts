// Lizard (desktop) binding map. Mirrors firmware lizard_map.h -- the output
// types and the per-type payload (od[]) layout must match those constants
// exactly. From docs/index.html:584-631 and the v2 overlay at :3729-3990.
//
// Masks are always kept in the v2 representation: a plain Number holding bits
// up to 2^39 (R-stick directions). Legacy firmware (< protocol 20) stores
// 4-byte masks and the panel converts at the wire edge (lzLegacyMaskToV2 /
// lzV2MaskToLegacy); v2 firmware stores 8-byte little-endian masks. Never
// `>>> 0` a mask -- it truncates anything above 2^32 to zero.

export const LZ_MAX = 32;

/** Output types. Values are the wire encoding and must match lizard_map.h. */
export const LZO = {
	NONE: 0,
	KBD: 1,
	MBTN: 2,
	AXIS: 3,
	SCROLL: 4,
	CONSUMER: 5,
} as const;

export const LZ_OUT_LABELS: [number, string][] = [
	[LZO.NONE, '(disabled)'],
	[LZO.KBD, 'Keyboard key'],
	[LZO.MBTN, 'Mouse button'],
	[LZO.AXIS, 'Mouse move'],
	[LZO.SCROLL, 'Scroll wheel'],
	[LZO.CONSUMER, 'Media key'],
];

/**
 * Controller input bits (triton.h TB_* plus the virtual stick-deflection
 * bits 32-39). The deflection bits are v2-only: legacy firmware tops out at
 * bit 31, so 2^32+ triggers need protocol v20+ and the save path refuses
 * them below that.
 */
export const LZ_BTNS: [number, string][] = [
	[0x1, 'A'],
	[0x2, 'B'],
	[0x4, 'X'],
	[0x8, 'Y'],
	[0x10, 'QAM (• • •)'],
	[0x40, 'View'],
	[0x4000, 'Menu'],
	[0x10000, 'Steam'],
	[0x20, 'R3 (stick click)'],
	[0x8000, 'L3 (stick click)'],
	[0x80, 'R4 (back upper-right)'],
	[0x100, 'R5 (back lower-right)'],
	[0x20000, 'L4 (back upper-left)'],
	[0x40000, 'L5 (back lower-left)'],
	[0x200, 'RB (bumper)'],
	[0x80000, 'LB (bumper)'],
	[0x800000, 'R2 (trigger pull)'],
	[0x8000000, 'L2 (trigger pull)'],
	[0x2000, 'D-pad Up'],
	[0x400, 'D-pad Down'],
	[0x1000, 'D-pad Left'],
	[0x800, 'D-pad Right'],
	[0x400000, 'Right pad click'],
	[0x4000000, 'Left pad click'],
	[0x200000, 'Right pad touch'],
	[0x2000000, 'Left pad touch'],
	[Math.pow(2, 32), 'L-stick → right'],
	[Math.pow(2, 33), 'L-stick → left'],
	[Math.pow(2, 34), 'L-stick → down'],
	[Math.pow(2, 35), 'L-stick → up'],
	[Math.pow(2, 36), 'R-stick → right'],
	[Math.pow(2, 37), 'R-stick → left'],
	[Math.pow(2, 38), 'R-stick → down'],
	[Math.pow(2, 39), 'R-stick → up'],
];

/** Keyboard modifier bits, held in od[0] for a KBD output. */
export const LZ_MODS: [number, string][] = [
	[0x01, 'Ctrl'],
	[0x02, 'Shift'],
	[0x04, 'Alt'],
	[0x08, 'Win/⌘'],
];

/**
 * Curated HID keycodes for od[1..6] (up to six keys per KBD output, since the
 * v2 map). 0 means no key, i.e. a modifier-only binding.
 */
export const LZ_KEYS: [number, string][] = (() => {
	const keys: [number, string][] = [[0, '— none —']];
	'ABCDEFGHIJKLMNOPQRSTUVWXYZ'.split('').forEach((c, i) => keys.push([0x04 + i, c]));
	'1234567890'.split('').forEach((c, i) => keys.push([0x1e + i, c]));
	const named: [number, string][] = [
		[0x28, 'Enter'],
		[0x29, 'Esc'],
		[0x2a, 'Backspace'],
		[0x2b, 'Tab'],
		[0x2c, 'Space'],
		[0x4f, 'Arrow Right'],
		[0x50, 'Arrow Left'],
		[0x51, 'Arrow Down'],
		[0x52, 'Arrow Up'],
		[0x4a, 'Home'],
		[0x4d, 'End'],
		[0x4b, 'Page Up'],
		[0x4e, 'Page Down'],
		[0x49, 'Insert'],
		[0x4c, 'Delete'],
		[0x2d, '- _'],
		[0x2e, '= +'],
		[0x46, 'Print Screen'],
	];
	named.forEach((k) => keys.push(k));
	for (let i = 0; i < 12; i++) keys.push([0x3a + i, `F${i + 1}`]);
	return keys;
})();

export const LZ_MBTNS: [number, string][] = [
	[1, 'Left click'],
	[2, 'Right click'],
	[4, 'Middle click'],
];

/** Mouse-move sources (LZ_MSRC_*). 3 = left trackpad as a pointer, 4 = right stick. */
export const LZ_AXIS_SRC: [number, string][] = [
	[0, 'Right trackpad'],
	[3, 'Left trackpad'],
	[1, 'Left stick'],
	[4, 'Right stick'],
	[2, 'Gyro'],
];

export const LZ_GYRO_ACT: [number, string][] = [
	[0, 'Always'],
	[1, 'While right pad touched'],
	[2, 'While left stick deflected'],
	[3, 'While hold-button held'],
];

export const LZ_CONSUMER: [number, string][] = [
	[1, 'Volume +'],
	[2, 'Volume −'],
];

export interface LizardBinding {
	outType: number;
	/** Output payload; layout depends on outType. Always 7 bytes on the wire. */
	od: number[];
	/** Trigger mask, v2 representation (Number, bits up to 2^39). */
	trig: number;
	/** Hold mask, v2 representation. */
	hold: number;
}

/** Lizard opcodes, pre-v2 firmware (< protocol 20). */
export const LZ_OP = {
	dump: 0x11,
	setBinding: 0x12,
	beginEdit: 0x13,
	commit: 0x14,
	reset: 0x15,
} as const;

/**
 * The v2 map transport appeared at protocol 20; protocol 21 (upstream #224)
 * claimed 0x16 for rumble-test, so the v2 ops shift one slot there.
 */
export function lzPanelV2(protocol: number): boolean {
	return protocol >= 20;
}

export function lzV2Ops(protocol: number): { dump: number; set: number; save: number; reset: number } {
	return protocol >= 21
		? { dump: 0x17, set: 0x18, save: 0x19, reset: 0x1a }
		: { dump: 0x16, set: 0x17, save: 0x18, reset: 0x19 };
}

/** Bytes of one binding in a dump frame: 16 on legacy, 24 on v2 firmware. */
export function lzRecSize(protocol: number): number {
	return lzPanelV2(protocol) ? 24 : 16;
}

/** Marker of a lizard-map dump: [0xAA][count][count * recSize bytes]. */
export const LIZARD_MARK = 0xaa;

/** Low 28 bits are identical in both representations. */
export const LZ_V1_LOW_MASK = 0x0fffffff;

export const lzPow2 = (bit: number) => Math.pow(2, bit);

export function lzReadLE(bytes: ArrayLike<number>, o: number, n: number): number {
	let v = 0;
	for (let i = n - 1; i >= 0; i--) v = v * 256 + bytes[o + i];
	return v;
}

export function lzWriteLE(out: number[], v: number, n: number) {
	v = Number(v) || 0;
	for (let i = 0; i < n; i++) out.push(Math.floor(v / Math.pow(2, 8 * i)) & 0xff);
}

/** Legacy 4-byte mask -> v2 Number. The high nibble's L-stick bits move to 32-35. */
export function lzLegacyMaskToV2(v: number): number {
	v = Number(v) >>> 0;
	let out = v & LZ_V1_LOW_MASK;
	if (v & 0x10000000) out += lzPow2(32);
	if (v & 0x20000000) out += lzPow2(33);
	if (v & 0x40000000) out += lzPow2(34);
	if (v & 0x80000000) out += lzPow2(35);
	return out;
}

export function lzV2MaskToLegacy(v: number): number {
	v = Number(v) || 0;
	let out = (v % lzPow2(28)) >>> 0;
	if (Math.floor(v / lzPow2(32)) & 1) out |= 0x10000000;
	if (Math.floor(v / lzPow2(33)) & 1) out |= 0x20000000;
	if (Math.floor(v / lzPow2(34)) & 1) out |= 0x40000000;
	if (Math.floor(v / lzPow2(35)) & 1) out |= 0x80000000;
	return out >>> 0;
}

/** Any R-stick direction bit needs protocol v20+ -- the firmware below lacks them. */
export function lzHasRStickVirtual(v: number): boolean {
	return Number(v || 0) >= lzPow2(36);
}

/** Analog outputs are driven by a source, not a button, so they have no trigger. */
export const isAnalog = (b: LizardBinding) => b.outType === LZO.AXIS || b.outType === LZO.SCROLL;

/** Digital outputs fire on a trigger and must have one -- see filterSavable. */
export const isDigital = (b: LizardBinding) =>
	b.outType === LZO.KBD || b.outType === LZO.MBTN || b.outType === LZO.CONSUMER;

/**
 * A digital binding with neither a trigger nor a hold fires unconditionally in
 * the firmware (the trigMask==0 guard is skipped) -- it would type or click
 * forever. Drop those rows so a half-finished binding cannot brick desktop
 * input.
 */
export function filterSavable(bindings: LizardBinding[]): LizardBinding[] {
	return bindings.filter((b) => b.outType !== LZO.NONE && (!isDigital(b) || b.trig || b.hold));
}

/** Payload defaults when the output type changes. */
export function defaultPayload(outType: number): number[] {
	if (outType === LZO.MBTN || outType === LZO.CONSUMER) return [1, 0, 0, 0, 0, 0, 0];
	return [0, 0, 0, 0, 0, 0, 0];
}

export function btnLabel(mask: number): string {
	const m = LZ_BTNS.find((b) => b[0] === (Number(mask) || 0));
	if (m) return m[1];
	return mask ? `0x${Number(mask).toString(16)}` : '';
}

/** Decode a [0xAA][count][count*recSize] frame body into bindings. */
export function decodeBindings(acc: Uint8Array, count: number, recSize = 16): LizardBinding[] {
	const v2 = recSize === 24;
	const out: LizardBinding[] = [];
	for (let b = 0; b < count; b++) {
		const q = 2 + b * recSize;
		const od: number[] = [];
		for (let k = 0; k < 7; k++) od.push(acc[q + 1 + k] || 0);
		const trig = v2 ? lzReadLE(acc, q + 8, 8) : lzLegacyMaskToV2(lzReadLE(acc, q + 8, 4));
		const hold = v2 ? lzReadLE(acc, q + 16, 8) : lzLegacyMaskToV2(lzReadLE(acc, q + 12, 4));
		out.push({ outType: acc[q] || 0, od, trig, hold });
	}
	return out;
}

/**
 * Encode one binding as a set-binding command. v2 carries 8-byte masks (and a
 * 26-byte command); legacy converts down to 4 bytes and the 0x12 shape.
 */
export function encodeBinding(index: number, b: LizardBinding, v2 = false, setOp: number | null = null): number[] {
	const od = (b.od ?? []).slice(0, 7);
	while (od.length < 7) od.push(0);
	const cmd = [setOp ?? (v2 ? 0x18 : LZ_OP.setBinding), index, b.outType || 0, ...od.map((x) => x & 0xff)];
	if (v2) {
		lzWriteLE(cmd, b.trig, 8);
		lzWriteLE(cmd, b.hold, 8);
	} else {
		lzWriteLE(cmd, lzV2MaskToLegacy(b.trig), 4);
		lzWriteLE(cmd, lzV2MaskToLegacy(b.hold), 4);
	}
	return cmd;
}

const label = (table: [number, string][], v: number, fallback = '?') => table.find(([k]) => k === v)?.[1] ?? fallback;

/**
 * What fires the binding, as readable text: "A", "A + hold L4", or the analog
 * source for outputs that have no trigger.
 */
export function describeTrigger(b: LizardBinding): string {
	if (isAnalog(b)) {
		if (b.outType === LZO.SCROLL) return 'Left trackpad';
		const src = label(LZ_AXIS_SRC, b.od[0] ?? 0, 'source');
		// Gyro is the only source with an activation condition.
		if ((b.od[0] ?? 0) === 2) return `${src}, ${label(LZ_GYRO_ACT, b.od[1] ?? 0).toLowerCase()}`;
		return src;
	}
	const trig = btnLabel(b.trig);
	const hold = btnLabel(b.hold);
	if (!trig && !hold) return '';
	if (trig && hold) return `${trig} + hold ${hold}`;
	return trig || `hold ${hold}`;
}

/** What the binding does, as readable text: "Ctrl + C", "Left click", "Volume +". */
export function describeOutput(b: LizardBinding): string {
	switch (b.outType) {
		case LZO.KBD: {
			const mods = LZ_MODS.filter(([bit]) => b.od[0] & bit).map(([, name]) => name);
			const keys: string[] = [];
			for (let k = 1; k < 7; k++) {
				if (b.od[k]) keys.push(label(LZ_KEYS, b.od[k], `0x${b.od[k].toString(16)}`));
			}
			if (!mods.length && !keys.length) return 'no key set';
			return [...mods, ...keys].filter(Boolean).join(' + ');
		}
		case LZO.MBTN:
			return label(LZ_MBTNS, b.od[0] || 1);
		case LZO.AXIS:
			return 'Mouse move';
		case LZO.SCROLL:
			return 'Scroll wheel';
		case LZO.CONSUMER:
			return label(LZ_CONSUMER, b.od[0] || 1);
		default:
			return 'disabled';
	}
}

/**
 * Why a row would be dropped on save, or null if it is fine. Surfacing this on
 * the row means an incomplete binding is visible while editing, rather than
 * only appearing as a "skipped N" note in the log after saving.
 */
export function bindingProblem(b: LizardBinding): string | null {
	if (b.outType === LZO.NONE) return 'Disabled — will not be saved';
	if (isDigital(b) && !b.trig && !b.hold) return 'No trigger — will not be saved';
	if (b.outType === LZO.KBD && !(b.od[0] & 0x0f) && !b.od.slice(1, 7).some(Boolean)) return 'No key or modifier set';
	return null;
}
