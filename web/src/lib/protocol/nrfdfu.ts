// Nordic's legacy serial DFU as the Adafruit nRF52 bootloader speaks it on its
// USB serial port, next to the UF2 drive: SLIP frames, each acknowledged.

export interface SerialIo {
	write(data: Uint8Array): Promise<void>;
	/** Bytes received so far, or null once `ms` pass without any. */
	read(ms: number): Promise<Uint8Array | null>;
}

const OP_INIT = 1;
const OP_START = 3;
const OP_DATA = 4;
const OP_STOP = 5;
const MODE_APP = 4;
const CHUNK = 512;
const PAGE = 4096;

// The CPU stands still while a page is erased or written, and USB with it.
// Worst cases of the nRF52840 with some margin.
const ERASE_PAGE_MS = 90;
const WRITE_PAGE_MS = 103;
const ACK_TIMEOUT_MS = 5000;

/** S140 7.0.1, 7.2.0 and 7.3.0: what the image is linked behind. The bootloader refuses it on any other. */
const SOFTDEVICES = [0x00ca, 0x0101, 0x0123];

const sleep = (ms: number) => new Promise((r) => setTimeout(r, ms));
const le16 = (v: number) => [v & 0xff, (v >>> 8) & 0xff];
const le32 = (v: number) => [...le16(v & 0xffff), ...le16(v >>> 16)];

/** CRC-16/CCITT-FALSE. */
export function crc16(data: ArrayLike<number>): number {
	let crc = 0xffff;
	for (let i = 0; i < data.length; i++) {
		crc ^= data[i] << 8;
		for (let b = 0; b < 8; b++) crc = (crc & 0x8000 ? (crc << 1) ^ 0x1021 : crc << 1) & 0xffff;
	}
	return crc;
}

/** One reliable HCI packet in a SLIP frame. */
export function hciFrame(seq: number, payload: ArrayLike<number>): Uint8Array {
	const head = [
		seq | (((seq + 1) % 8) << 3) | (1 << 6) | (1 << 7),
		14 | ((payload.length & 0x0f) << 4),
		(payload.length >> 4) & 0xff,
	];
	head.push(-(head[0] + head[1] + head[2]) & 0xff);
	const body = [...head, ...Array.from(payload)];
	body.push(...le16(crc16(body)));
	const out = [0xc0];
	for (const b of body) {
		if (b === 0xc0) out.push(0xdb, 0xdc);
		else if (b === 0xdb) out.push(0xdb, 0xdd);
		else out.push(b);
	}
	out.push(0xc0);
	return Uint8Array.from(out);
}

export function initPacket(image: Uint8Array): number[] {
	return [
		...le16(0x0052), // nRF52
		...le16(0xffff), // any hardware revision
		...le32(0xffffffff), // no application version
		...le16(SOFTDEVICES.length),
		...SOFTDEVICES.flatMap(le16),
		...le16(crc16(image)),
	];
}

/** Sends the application image; the board installs it and restarts afterwards. */
export async function nrfDfu(io: SerialIo, image: Uint8Array, progress: (pct: number) => void): Promise<void> {
	let seq = 0;
	let pending: number[] = [];

	async function ack(): Promise<number> {
		for (;;) {
			const start = pending.indexOf(0xc0);
			const end = start < 0 ? -1 : pending.indexOf(0xc0, start + 1);
			if (end > start + 1) {
				const first = pending[start + 1];
				pending = pending.slice(end + 1);
				return (first >> 3) & 7;
			}
			// Two delimiters in a row: the end of one frame and the start of the next.
			if (end === start + 1 && start >= 0) {
				pending = pending.slice(end);
				continue;
			}
			const got = await io.read(ACK_TIMEOUT_MS);
			if (!got) throw new Error('the bootloader does not answer');
			pending.push(...got);
		}
	}

	async function send(payload: ArrayLike<number>) {
		seq = (seq + 1) % 8;
		await io.write(hciFrame(seq, payload));
		if ((await ack()) !== (seq + 1) % 8) throw new Error('the bootloader refused a packet');
	}

	await send([...le32(OP_START), ...le32(MODE_APP), ...le32(0), ...le32(0), ...le32(image.length)]);
	await sleep((Math.floor(image.length / PAGE) + 1) * ERASE_PAGE_MS);
	await send([...le32(OP_INIT), ...initPacket(image), 0, 0]);

	const op = le32(OP_DATA);
	const packet = new Uint8Array(4 + CHUNK);
	packet.set(op);
	for (let off = 0, n = 0; off < image.length; off += CHUNK, n++) {
		const part = image.subarray(off, off + CHUNK);
		packet.set(part, 4);
		await send(packet.subarray(0, 4 + part.length));
		if (n % 8 === 0) await sleep(WRITE_PAGE_MS);
		progress(Math.round(((off + part.length) / image.length) * 100));
	}
	await sleep(WRITE_PAGE_MS);
	await send(le32(OP_STOP));
}
