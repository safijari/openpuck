// The two boards of a SeriousPuck and the images for them.

import type { XsStamp } from './xs';
import { UF2_FAMILY, UF2_MAGIC0, UF2_MAGIC1, UF2_MAGIC_END } from './firmware';

export type XsBoard = 'nrf52840' | 'rp2040';

/** builds.json, written by tools/publish-xs.sh. `id` is hexadecimal. */
export type XsBuilds = Record<XsBoard, { file: string; id: string; time: number }>;

export type XsVersionState = 'current' | 'update' | 'newer';

/** Compares what a board reports with the image offered; null = a build from before the stamps. */
export function versionState(installed: XsStamp | null, offered: { id: string; time: number }): XsVersionState {
	if (!installed) return 'update';
	if (installed.id === parseInt(offered.id, 16)) return 'current';
	// A board flashed from a local build can be ahead of the published page.
	return installed.time > offered.time ? 'newer' : 'update';
}

/** The build stamp inside an image, or null. */
export function imageStamp(image: Uint8Array): XsStamp | null {
	const magic = new TextEncoder().encode('XSSTAMP1');
	for (let i = 0; i + 16 <= image.length; i++) {
		if (magic.some((b, k) => image[i + k] !== b)) continue;
		const v = new DataView(image.buffer, image.byteOffset + i + 8, 8);
		return { id: v.getUint32(0, true), time: v.getUint32(4, true) };
	}
	return null;
}

const FAMILY: Record<XsBoard, number> = { nrf52840: UF2_FAMILY, rp2040: 0xe48bff56 };
const UF2_FAMILY_FLAG = 0x2000;
const MAX_IMAGE = 0xc0000;

/** Where each image starts: behind the 7.x SoftDevice, and at the start of the RP2040's flash. */
export const FLASH_BASE: Record<XsBoard, number> = { nrf52840: 0x27000, rp2040: 0x10000000 };

/** The flash contents of a UF2 file. Throws unless every block of it is for this board. */
export function uf2Image(board: XsBoard, buf: ArrayBuffer): Uint8Array {
	const v = new DataView(buf);
	if (!buf.byteLength || buf.byteLength % 512) throw new Error('not a UF2 file');
	const blocks: { at: number; data: Uint8Array }[] = [];
	let size = 0;
	for (let o = 0; o < buf.byteLength; o += 512) {
		if (
			v.getUint32(o, true) !== UF2_MAGIC0 ||
			v.getUint32(o + 4, true) !== UF2_MAGIC1 ||
			v.getUint32(o + 508, true) !== UF2_MAGIC_END
		)
			throw new Error('not a UF2 file');
		if (!(v.getUint32(o + 8, true) & UF2_FAMILY_FLAG) || v.getUint32(o + 28, true) !== FAMILY[board])
			throw new Error('this file is for another chip');
		const at = v.getUint32(o + 12, true) - FLASH_BASE[board];
		const len = v.getUint32(o + 16, true);
		if (at < 0 || at + len > MAX_IMAGE || len > 476) throw new Error('this file is for another address');
		blocks.push({ at, data: new Uint8Array(buf, o + 32, len) });
		size = Math.max(size, at + len);
	}
	if (!blocks.some((b) => b.at === 0)) throw new Error('this file is for another address');
	const image = new Uint8Array(size).fill(0xff);
	for (const b of blocks) image.set(b.data, b.at);
	return image;
}
