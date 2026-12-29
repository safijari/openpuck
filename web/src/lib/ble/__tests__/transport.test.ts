import { afterEach, beforeEach, describe, expect, it, vi } from 'vitest';
import type { BleTransport as BleTransportT } from '../transport';

// A stand-in for the puck's GATT server, as Web Bluetooth presents it: writes
// land on one characteristic, replies come back as notifications cut to `mtu`
// payload bytes -- 20 is a link with no data-length extension.
class FakePuck {
	mtu = 20;
	writes: number[][] = [];
	connects = 0;
	inRange = true;
	scanning = false;
	/** Whether a scan was still running at any connect(). */
	scannedIntoConnect = false;
	connected = false;
	/** Reply to each complete command; return the frame bytes to send back. */
	onCommand: (cmd: number[]) => number[] | null = () => null;

	private notifyListeners = new Set<(ev: Event) => void>();
	private goneListeners = new Set<(ev: Event) => void>();
	private advListeners = new Set<(ev: Event) => void>();
	private pending: number[] = [];
	/** Chromium keeps believing in a subscription whose link has dropped. */
	private subscribed = false;
	private delivering = false;

	private listeners(type: string) {
		return type === 'gattserverdisconnected' ? this.goneListeners : this.advListeners;
	}
	advertise() {
		for (const l of [...this.advListeners]) l({} as Event);
	}

	tx = {
		value: null as DataView | null,
		startNotifications: async () => {
			if (!this.subscribed) this.subscribed = this.delivering = true;
			return this.tx;
		},
		stopNotifications: async () => {
			this.subscribed = this.delivering = false;
			return this.tx;
		},
		addEventListener: (_t: string, l: (ev: Event) => void) => void this.notifyListeners.add(l),
		removeEventListener: (_t: string, l: (ev: Event) => void) => void this.notifyListeners.delete(l),
	};
	rx = {
		writeValueWithResponse: async (v: Uint8Array) => {
			if (!this.connected) throw new Error('GATT Server is disconnected');
			this.writes.push(Array.from(v));
			this.pending.push(...v);
			const reply = this.onCommand(this.pending);
			if (reply) {
				this.pending = [];
				this.notify(reply);
			}
		},
	};
	device = {
		name: 'OpenPuck 1A2B',
		id: 'x',
		gatt: {
			connect: async () => {
				this.scannedIntoConnect ||= this.scanning;
				if (!this.inRange) throw new Error('Connection attempt failed');
				this.connects++;
				this.connected = true;
				return this.device.gatt;
			},
			disconnect: () => this.drop(),
			getPrimaryService: async () => ({
				getCharacteristic: async (uuid: string) => (uuid.startsWith('b6f40002') ? this.tx : this.rx),
			}),
		},
		watchAdvertisements: async (o?: { signal?: AbortSignal }) => {
			this.scanning = true;
			o?.signal?.addEventListener('abort', () => (this.scanning = false));
		},
		addEventListener: (t: string, l: (ev: Event) => void) => void this.listeners(t).add(l),
		removeEventListener: (t: string, l: (ev: Event) => void) => void this.listeners(t).delete(l),
	};

	notify(bytes: number[]) {
		if (!this.delivering) return;
		for (let i = 0; i < bytes.length; i += this.mtu) {
			const part = Uint8Array.from(bytes.slice(i, i + this.mtu));
			queueMicrotask(() => {
				this.tx.value = new DataView(part.buffer);
				for (const l of this.notifyListeners) l({ target: this.tx } as unknown as Event);
			});
		}
	}

	drop() {
		if (!this.connected) return;
		this.connected = this.delivering = false;
		for (const l of [...this.goneListeners]) l({} as Event);
	}
}

const blobFrame = (len = 200) => [0xa5, len, ...Array.from({ length: len }, (_, i) => (i * 7) & 0xff)];

describe('BleTransport', () => {
	let puck: FakePuck;
	let t: BleTransportT;
	let opened: string[];
	let gone: number;
	let errors: string[];
	/** What the browser's getDevices() returns. */
	let listed: FakePuck['device'][];

	beforeEach(async () => {
		puck = new FakePuck();
		listed = [puck.device];
		opened = [];
		gone = 0;
		errors = [];
		vi.stubGlobal('navigator', {
			bluetooth: { requestDevice: async () => puck.device, getDevices: async () => listed },
		});
		vi.resetModules();
		const { BleTransport } = await import('../transport');
		t = new BleTransport(
			{ onOpen: (i) => void opened.push(i.serial), onGone: () => void gone++, onWedge: () => {} },
			{ info: () => {}, ok: () => {}, error: (m) => void errors.push(m) },
		);
	});

	afterEach(() => {
		t.close();
		vi.useRealTimers();
		vi.unstubAllGlobals();
	});

	it('connects and reports the advertised name', async () => {
		expect(await t.connect()).toBe(true);
		expect(t.connected).toBe(true);
		expect(opened).toEqual(['OpenPuck 1A2B']);
	});

	it('reassembles a status blob delivered 20 bytes at a time', async () => {
		const frame = blobFrame();
		puck.onCommand = (c) => (c[0] === 0x01 ? frame : null);
		await t.connect();
		await t.send([0x01]);
		const p = await t.readBlob();
		expect(p && Array.from(p)).toEqual(frame.slice(2));
	});

	it('reads the right frame when a status blob and an RF frame share the stream', async () => {
		// The blob's payload contains 0xAD bytes; only a head-first walk keeps
		// the RF reader off them.
		const blob = [0xa5, 6, 0xad, 2, 0xad, 2, 1, 1];
		const rf = [0xad, 13, ...Array.from({ length: 13 }, (_, i) => i)];
		puck.onCommand = () => [...blob, ...rf];
		await t.connect();
		await t.send([0x02, 97, 1]);
		const p = await t.readFrame(0xad, 13);
		expect(p && Array.from(p)).toEqual(rf.slice(2));
	});

	it('splits a long command into 20-byte writes, in order', async () => {
		await t.connect();
		const cmd = [0x0d, 0, 1, ...Array.from({ length: 24 }, (_, i) => i + 1)];
		// Fired together: the second must not interleave with the first.
		await Promise.all([t.send(cmd), t.send([0x01])]);
		expect(puck.writes.map((w) => w.length)).toEqual([20, 7, 1]);
		expect(puck.writes.flat()).toEqual([...cmd, 0x01]);
	});

	it('returns a lizard dump sized by the record size asked for', async () => {
		const map = [0xaa, 3, ...Array.from({ length: 72 }, (_, i) => i)];
		puck.onCommand = () => map;
		puck.mtu = 244;
		await t.connect();
		await t.send([0x17]);
		const r = await t.readLizardFrame(24);
		expect(r?.count).toBe(3);
		expect(r && Array.from(r.acc)).toEqual(map);
	});

	it('hands raw stream bytes to the capture and flight readers', async () => {
		const frames = [0xa8, 9, 1, 0, 0, 0, 0, 5, 4, 0, 0, 0xa8, 1, 0];
		puck.onCommand = () => frames;
		puck.mtu = 244;
		await t.connect();
		await t.send([0x10, 1]);
		const d = await t.readRaw(192);
		expect(d && Array.from(d)).toEqual(frames);
	});

	it('gives up on a reply that never completes, and recovers', async () => {
		vi.useFakeTimers();
		await t.connect();
		// Half a frame, then silence.
		puck.notify([0xa5, 200, 1, 2, 3]);
		const first = t.readBlob();
		await vi.advanceTimersByTimeAsync(3100);
		expect(await first).toBeNull();

		// The stale half must not poison the next exchange.
		const frame = blobFrame();
		puck.onCommand = () => frame;
		await t.send([0x01]);
		const next = t.readBlob();
		await vi.advanceTimersByTimeAsync(10);
		expect(Array.from((await next)!)).toEqual(frame.slice(2));
	});

	it('fails a pending read at once when the link drops', async () => {
		await t.connect();
		const read = t.readBlob();
		puck.drop();
		expect(await read).toBeNull();
		expect(gone).toBe(1);
		expect(t.connected).toBe(false);
	});

	it('reconnects by itself after the puck reboots', async () => {
		vi.useFakeTimers();
		await t.connect();
		puck.inRange = false;
		puck.drop();
		expect(gone).toBe(1);

		// Still booting: attempts fail quietly.
		await vi.advanceTimersByTimeAsync(3200);
		expect(t.connected).toBe(false);
		expect(errors).toEqual([]);

		puck.inRange = true;
		await vi.advanceTimersByTimeAsync(1600);
		expect(t.connected).toBe(true);
		expect(opened).toEqual(['OpenPuck 1A2B', 'OpenPuck 1A2B']);
	});

	it('resumes a remembered puck with no picker, however long it takes', async () => {
		vi.useFakeTimers();
		puck.inRange = false;
		await t.resume('x', () => {});
		await vi.advanceTimersByTimeAsync(300_000);
		expect(t.connected).toBe(false);
		expect(errors).toEqual([]);

		puck.inRange = true;
		await vi.advanceTimersByTimeAsync(1600);
		expect(t.connected).toBe(true);
	});

	it('keeps looking past the reconnect deadline after resume()', async () => {
		vi.useFakeTimers();
		await t.resume('x', () => {});
		await vi.advanceTimersByTimeAsync(10);
		expect(t.connected).toBe(true);
		puck.inRange = false;
		puck.drop();
		await vi.advanceTimersByTimeAsync(300_000);
		puck.inRange = true;
		await vi.advanceTimersByTimeAsync(1600);
		expect(t.connected).toBe(true);
	});

	it('connects as soon as the puck is heard', async () => {
		vi.useFakeTimers();
		puck.inRange = false;
		await t.resume('x', () => {});
		await vi.advanceTimersByTimeAsync(100);
		puck.inRange = true;
		puck.advertise();
		await vi.advanceTimersByTimeAsync(10);
		expect(t.connected).toBe(true);
	});

	it('never scans while connecting, nor once connected', async () => {
		vi.useFakeTimers();
		puck.inRange = false;
		await t.resume('x', () => {});
		await vi.advanceTimersByTimeAsync(5000);
		puck.inRange = true;
		await vi.advanceTimersByTimeAsync(1600);
		expect(t.connected).toBe(true);
		expect(puck.scannedIntoConnect).toBe(false);
		expect(puck.scanning).toBe(false);
	});

	it('waits for a puck the browser does not list yet', async () => {
		vi.useFakeTimers();
		listed = [];
		const seen: boolean[] = [];
		void t.resume('x', (l) => void seen.push(l));
		await vi.advanceTimersByTimeAsync(3100);
		expect(seen).toEqual([false, false]);
		listed = [puck.device];
		await vi.advanceTimersByTimeAsync(3100);
		expect(seen.at(-1)).toBe(true);
		expect(t.connected).toBe(true);
	});

	it('needs no listing for a puck picked on this page', async () => {
		listed = [];
		await t.connect();
		t.close();
		await t.resume('x', () => {});
		await vi.waitFor(() => expect(t.connected).toBe(true));
	});

	it('stops looking on close()', async () => {
		vi.useFakeTimers();
		puck.inRange = false;
		await t.resume('x', () => {});
		t.close();
		puck.inRange = true;
		await vi.advanceTimersByTimeAsync(10_000);
		expect(puck.connects).toBe(0);
	});

	it('still gets replies after the link dropped and came back', async () => {
		vi.useFakeTimers();
		puck.onCommand = () => blobFrame();
		await t.connect();
		puck.drop();
		await vi.advanceTimersByTimeAsync(5000);
		expect(t.connected).toBe(true);
		const blob = t.readBlob();
		await t.send([0x01]);
		await vi.advanceTimersByTimeAsync(4000);
		expect(await blob).toHaveLength(200);
	});

	it('stays down after close()', async () => {
		vi.useFakeTimers();
		await t.connect();
		t.close();
		expect(t.connected).toBe(false);
		// close() is the panel's own doing, not a lost device.
		expect(gone).toBe(0);
		await vi.advanceTimersByTimeAsync(10_000);
		expect(puck.connects).toBe(1);
	});
});
