import { readFileSync } from 'node:fs';
import { describe, expect, it, vi } from 'vitest';
import { crc16, hciFrame, nrfDfu } from '../nrfdfu';
import { picobootFlash, type PicobootDevice } from '../picoboot';
import { imageStamp, uf2Image, versionState, type XsBoard, type XsBuilds } from '../xsflash';

const DIR = new URL('../../../../public/xs/', import.meta.url);
const builds = JSON.parse(readFileSync(new URL('builds.json', DIR), 'utf8')) as XsBuilds;
const image = (b: XsBoard) => new Uint8Array(readFileSync(new URL(builds[b].file, DIR))).buffer;

describe('published XS images', () => {
	it('are for the board they are offered for', () => {
		// Initial stack pointer of the application, in RAM.
		const nrf = uf2Image('nrf52840', image('nrf52840'));
		expect(new DataView(nrf.buffer).getUint32(0, true) >>> 24).toBe(0x20);
		expect(uf2Image('rp2040', image('rp2040')).length).toBeGreaterThan(4096);
	});

	it('carry the version that builds.json announces', () => {
		for (const b of ['nrf52840', 'rp2040'] as const) {
			const stamp = imageStamp(uf2Image(b, image(b)));
			expect(stamp).toEqual({ id: parseInt(builds[b].id, 16), time: builds[b].time });
			expect(versionState(stamp, builds[b])).toBe('current');
		}
	});

	it('are offered unless the board runs the same or something newer', () => {
		const offered = { id: '0000abcd', time: 1000 };
		expect(versionState(null, offered)).toBe('update');
		expect(versionState({ id: 1, time: 900 }, offered)).toBe('update');
		expect(versionState({ id: 1, time: 1100 }, offered)).toBe('newer');
		expect(versionState({ id: 0xabcd, time: 900 }, offered)).toBe('current');
	});

	it('are refused for the other board', () => {
		expect(() => uf2Image('rp2040', image('nrf52840'))).toThrow(/another chip/);
		expect(() => uf2Image('nrf52840', image('rp2040'))).toThrow(/another chip/);
	});

	it('are not mistaken for an error page', () => {
		expect(() => uf2Image('rp2040', new TextEncoder().encode('<!doctype html>').buffer as ArrayBuffer)).toThrow(
			/not a UF2/,
		);
	});
});

describe('serial DFU', () => {
	it('frames packets like nrfutil', () => {
		expect(crc16(new TextEncoder().encode('123456789'))).toBe(0x29b1);
		const f = hciFrame(1, [5, 0, 0, 0]);
		expect([...f.subarray(0, 9)]).toEqual([0xc0, 0xd1, 0x4e, 0x00, 0xe1, 5, 0, 0, 0]);
		// 0xC0 and 0xDB inside a frame are escaped.
		expect([...hciFrame(1, [0xc0, 0xdb]).subarray(5, 9)]).toEqual([0xdb, 0xdc, 0xdb, 0xdd]);
	});

	it('sends the whole image, also when acknowledgements arrive with a stray delimiter', async () => {
		vi.useFakeTimers();
		const img = new Uint8Array(1300).map((_, i) => i);
		const ops: number[] = [];
		const got: number[] = [];
		const answers: Uint8Array[] = [];
		const io = {
			async write(frame: Uint8Array) {
				const raw: number[] = [];
				for (let i = 1; i < frame.length - 1; i++)
					raw.push(frame[i] === 0xdb ? (frame[++i] === 0xdc ? 0xc0 : 0xdb) : frame[i]);
				ops.push(raw[4]);
				if (raw[4] === 4) got.push(...raw.slice(8, -2));
				const next = ((raw[0] & 7) + 1) % 8;
				answers.push(Uint8Array.of(0xc0, 0xc0, next << 3, 0, 0, 0, 0xc0));
			},
			read: async () => answers.shift() ?? null,
		};
		const run = nrfDfu(io, img, () => {});
		await vi.runAllTimersAsync();
		await run;
		vi.useRealTimers();
		expect(ops).toEqual([3, 1, 4, 4, 4, 5]);
		expect(got).toEqual([...img]);
	});

	it('stops when a packet is not acknowledged', async () => {
		const io = { write: async () => {}, read: async () => null };
		await expect(nrfDfu(io, new Uint8Array(16), () => {})).rejects.toThrow(/does not answer/);
	});
});

/** The boot ROM's side of PICOBOOT, as far as flashing goes. */
class FakeRp2040 {
	flash = new Uint8Array(65536);
	rebooted = false;
	corrupt = false;
	private cmd: DataView | null = null;
	private reply: Uint8Array = new Uint8Array(0);

	async controlTransferOut() {
		return { status: 'ok', bytesWritten: 0 };
	}
	async transferOut(_ep: number, data: Uint8Array) {
		const at = () => this.cmd!.getUint32(16, true) - 0x10000000;
		if (this.cmd && this.cmd.getUint8(8) === 0x05) {
			this.flash.set(data, at());
			if (this.corrupt) this.flash[at()] ^= 1;
			this.cmd = null;
		} else if (data.length === 32) {
			this.cmd = new DataView(data.slice().buffer);
			const id = this.cmd.getUint8(8);
			if (id === 0x03) this.flash.fill(0xff, at(), at() + this.cmd.getUint32(20, true));
			if (id === 0x84) this.reply = this.flash.slice(at(), at() + this.cmd.getUint32(20, true));
			if (id === 0x02) this.rebooted = true;
			if (id !== 0x05) this.cmd = null;
		}
		return { status: 'ok', bytesWritten: data.length };
	}
	async transferIn() {
		const data = new DataView(this.reply.slice().buffer);
		this.reply = new Uint8Array(0);
		return { status: 'ok', data };
	}
}

describe('PICOBOOT', () => {
	const port = { iface: 1, epIn: 4, epOut: 3 };
	const flash = (rp: FakeRp2040, img: Uint8Array) =>
		picobootFlash(rp as unknown as PicobootDevice, port, 0x10000000, img, () => {});

	it('writes the whole image and starts it', async () => {
		const rp = new FakeRp2040();
		const img = uf2Image('rp2040', image('rp2040'));
		await flash(rp, img);
		expect(rp.flash.subarray(0, img.length)).toEqual(img);
		expect(rp.rebooted).toBe(true);
	});

	it('does not start an image that reads back differently', async () => {
		const rp = new FakeRp2040();
		rp.corrupt = true;
		await expect(flash(rp, new Uint8Array(5000).fill(7))).rejects.toThrow(/does not match/);
		expect(rp.rebooted).toBe(false);
	});
});
