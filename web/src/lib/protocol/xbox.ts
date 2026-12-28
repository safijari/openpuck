/**
 * Xbox controllers over BLE (firmware xbox_link.h): the v26 blob tail, the
 * action byte of field 106, and the wording for its states.
 */

/** Pads the firmware links at once (XBT_PADS). */
export const XBT_PADS = 2;
/** Tail offset in the blob payload (firmware index 202, less the 2-byte frame header): 4 common bytes, then 14 per pad. */
export const XBT_OFFSET = 200;
const PAD_LEN = 14;
export const XBT_END = XBT_OFFSET + 4 + XBT_PADS * PAD_LEN;

/** Low nibble of the per-pad actions is the pad index, not the player number. */
export const XBT_ACTION = {
	pair: 0x01,
	cancel: 0x02,
	swap: 0x03,
	unpair: 0x10,
	identify: 0x20,
	disconnect: 0x30,
	connect: 0x40,
} as const;

const PAD_STATES = ['empty', 'off', 'searching', 'connecting', 'ready', 'hold', 'closing'] as const;
export type XboxPadState = (typeof PAD_STATES)[number];

const PAIR_STATES = ['idle', 'scanning', 'linking', 'done', 'failed'] as const;
export type XboxPairState = (typeof PAIR_STATES)[number];

/** xbt_err_t; index 0 is "no error". */
const ERRORS = [
	null,
	'No controller in pairing mode was found. Hold the pair button on top of the controller until the Xbox light blinks fast, then try again.',
	'Two Xbox controllers are already paired. Unpair one first.',
	'All four controller slots belong to Steam Controllers. Unpair one of those first.',
	'That device is not an Xbox controller.',
	'The controller refused the pairing. Put it back into pairing mode and try again.',
	'The connection dropped during setup. Move the controller closer and try again.',
	'This controller no longer remembers the puck (it was paired to something else). Pair it again; it keeps its place.',
	'Not available in Joy-Con 2 mode, which uses the Bluetooth radio itself.',
] as const;

export interface XboxPad {
	/** Firmware pad index, for the action byte. */
	index: number;
	state: XboxPadState;
	/** Why the last connection failed, or null. */
	error: string | null;
	/** Controller slot 0..3, or null when a Steam Controller took the last one. */
	slot: number | null;
	/** Percent; 0 when unknown. */
	battery: number;
	/** 0 when not connected. */
	intervalMs: number;
	address: string;
	model: string;
}

export interface XboxStatus {
	auto: boolean;
	blocked: boolean;
	pair: { state: XboxPairState; error: string | null; secondsLeft: number };
	/** Paired pads in player order. */
	pads: XboxPad[];
}

/** Product ids the pads report over BLE; they differ from the USB ones. */
const MODELS: Record<number, string> = {
	0x0b13: 'Xbox Series X|S controller',
	0x0b20: 'Xbox One S controller',
	0x0b21: 'Xbox Adaptive Controller',
	0x0b22: 'Xbox Elite Series 2 controller',
};

export const NO_XBOX: XboxStatus = {
	auto: false,
	blocked: false,
	pair: { state: 'idle', error: null, secondsLeft: 0 },
	pads: [],
};

const errorText = (code: number) => (code < ERRORS.length ? ERRORS[code] : `Unknown error ${code}.`);

export function parseXbox(p: Uint8Array): XboxStatus {
	const o = XBT_OFFSET;
	const pads: XboxPad[] = [];
	for (let i = 0; i < XBT_PADS; i++) {
		const q = p.subarray(o + 4 + i * PAD_LEN, o + 4 + (i + 1) * PAD_LEN);
		const state = PAD_STATES[q[0]] ?? 'empty';
		// An unpaired pad is still closing its link for a moment, with no address.
		if (state === 'empty' || q.subarray(5, 11).every((b) => b === 0)) continue;
		pads.push({
			index: i,
			state,
			error: errorText(q[1]),
			slot: q[2] < 4 ? q[2] : null,
			battery: q[3],
			intervalMs: q[4] * 1.25,
			address: Array.from(q.subarray(5, 11))
				.reverse()
				.map((b) => b.toString(16).toUpperCase().padStart(2, '0'))
				.join(':'),
			model: MODELS[q[11] | (q[12] << 8)] ?? 'Xbox controller',
		});
	}
	pads.sort((a, b) => (a.slot ?? 99) - (b.slot ?? 99));
	return {
		auto: !!(p[o] & 1),
		blocked: !!(p[o] & 2),
		pair: {
			state: PAIR_STATES[p[o + 1]] ?? 'idle',
			error: errorText(p[o + 2]),
			secondsLeft: p[o + 3],
		},
		pads,
	};
}
