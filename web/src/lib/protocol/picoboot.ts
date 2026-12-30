// PICOBOOT, the vendor interface of the RP2040's boot ROM (datasheet 2.8.5).

/** The part of a WebUSB device this needs. */
export type PicobootDevice = Pick<USBDevice, 'transferIn' | 'transferOut' | 'controlTransferOut'>;

const MAGIC = 0x431fd10b;
const EXCLUSIVE = 0x01;
const REBOOT = 0x02;
const ERASE = 0x03;
const READ = 0x84;
const WRITE = 0x05;
const EXIT_XIP = 0x06;
const INTERFACE_RESET = 0x41;

const SECTOR = 4096;

const words = (...v: number[]) => new Uint8Array(new Uint32Array(v).buffer);

/** Writes the image to flash, reads it back, and starts it. */
export async function picobootFlash(
	usb: PicobootDevice,
	port: { iface: number; epIn: number; epOut: number },
	base: number,
	image: Uint8Array,
	progress: (pct: number) => void,
): Promise<void> {
	let token = 1;

	async function command(id: number, args: Uint8Array, length = 0, data?: Uint8Array): Promise<Uint8Array | null> {
		const cmd = new Uint8Array(32);
		const v = new DataView(cmd.buffer);
		v.setUint32(0, MAGIC, true);
		v.setUint32(4, token++, true);
		v.setUint8(8, id);
		v.setUint8(9, args.length);
		v.setUint32(12, length, true);
		cmd.set(args, 16);
		const sent = await usb.transferOut(port.epOut, cmd);
		if (sent.status !== 'ok') throw new Error(`the RP2040 refused command ${id}`);
		if (id & 0x80) {
			const r = await usb.transferIn(port.epIn, length);
			if (r.status !== 'ok' || !r.data) throw new Error(`the RP2040 refused command ${id}`);
			await usb.transferOut(port.epOut, new Uint8Array(0));
			return new Uint8Array(r.data.buffer, r.data.byteOffset, r.data.byteLength);
		}
		if (data) {
			const r = await usb.transferOut(port.epOut, data as Uint8Array<ArrayBuffer>);
			if (r.status !== 'ok') throw new Error(`the RP2040 refused the data of command ${id}`);
		}
		// An empty packet the other way acknowledges the command.
		const done = await usb.transferIn(port.epIn, 64);
		if (done.status !== 'ok') throw new Error(`the RP2040 refused command ${id}`);
		return null;
	}

	await usb.controlTransferOut({
		requestType: 'vendor',
		recipient: 'interface',
		request: INTERFACE_RESET,
		value: 0,
		index: port.iface,
	});
	// Keeps the system from writing to the drive meanwhile.
	await command(EXCLUSIVE, Uint8Array.of(1));
	await command(EXIT_XIP, new Uint8Array(0));
	for (let off = 0; off < image.length; off += SECTOR) {
		// Flash is written in whole pages of 256 bytes.
		const page = new Uint8Array(Math.ceil(Math.min(SECTOR, image.length - off) / 256) * 256).fill(0xff);
		page.set(image.subarray(off, off + SECTOR));
		await command(ERASE, words(base + off, SECTOR));
		await command(WRITE, words(base + off, page.length), page.length, page);
		const back = await command(READ, words(base + off, page.length), page.length);
		if (!back || back.length !== page.length || back.some((b, i) => b !== page[i]))
			throw new Error(`the flash does not match at offset ${off}`);
		progress(Math.round((Math.min(off + SECTOR, image.length) / image.length) * 100));
	}
	await command(REBOOT, words(0, 0, 500));
}
