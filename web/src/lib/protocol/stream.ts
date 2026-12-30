// De-framing for a byte-stream carrier.
//
// WebUSB hands the panel one reply per transfer, so its readers can treat each
// read as "a frame, possibly with a neighbour". The BLE console is a plain byte
// stream instead: the firmware cuts each frame into notifications of whatever
// the link's ATT MTU allows (20 bytes on a link without data-length extension),
// so a frame arrives in pieces and a piece can end anywhere.
//
// Searching the buffer for a marker byte is not enough on a stream -- 0xA5 is
// an ordinary value inside a status payload. Frames are walked from the head
// instead, each one's length taken from its own header, which keeps the walk
// aligned for as long as the stream is intact. The firmware guarantees that
// much: it drops whole frames under back-pressure, never part of one.

/** First and last device->host frame marker; every id in between is assigned. */
const MARK_MIN = 0xa5;
const MARK_MAX = 0xae;

/** Lizard map dump: its second byte is a record COUNT, not a byte length. */
const MARK_LIZARD = 0xaa;

export interface TakeResult {
	/** The whole frame, header included, or null when it has not arrived. */
	frame: Uint8Array | null;
	/** Bytes to drop from the head of the buffer, frame or not. */
	consumed: number;
}

/**
 * Size of the frame at the head of `buf`, or 0 when its header is incomplete.
 * `lizardRecSize` is 16 or 24 depending on which dump opcode was sent; the
 * frame does not say.
 */
export function frameSize(buf: Uint8Array, at: number, lizardRecSize: number): number {
	if (at + 2 > buf.length) return 0;
	return 2 + (buf[at] === MARK_LIZARD ? buf[at + 1] * lizardRecSize : buf[at + 1]);
}

/**
 * Walk complete frames from the head of `buf` and return the first one whose
 * marker is `want`. Frames of other types ahead of it are discarded: they are
 * replies nobody is waiting for any more (a reader that timed out), and leaving
 * them queued would hand every later reader a stale answer.
 *
 * A byte that is not a marker can only mean the walk lost alignment; it is
 * skipped one at a time until a marker turns up.
 */
export function takeFrame(buf: Uint8Array, want: number, lizardRecSize = 24): TakeResult {
	let i = 0;
	while (i < buf.length) {
		const m = buf[i];
		if (m < MARK_MIN || m > MARK_MAX) {
			i++;
			continue;
		}
		const size = frameSize(buf, i, lizardRecSize);
		if (size === 0 || i + size > buf.length) break;
		if (m === want) return { frame: buf.slice(i, i + size), consumed: i + size };
		i += size;
	}
	return { frame: null, consumed: i };
}

/**
 * Cut `bytes` into GATT-write-sized pieces. Web Bluetooth does not expose the
 * negotiated ATT MTU, and a write longer than MTU-3 turns into a queued "long
 * write" the puck's GATT server does not implement, so every write is held to
 * the 20 bytes that fit the smallest MTU there is.
 */
export function chunkWrites(bytes: ArrayLike<number>, max = 20): Uint8Array<ArrayBuffer>[] {
	const out: Uint8Array<ArrayBuffer>[] = [];
	for (let i = 0; i < bytes.length; i += max) {
		out.push(Uint8Array.from(Array.prototype.slice.call(bytes, i, i + max) as number[]));
	}
	return out;
}
