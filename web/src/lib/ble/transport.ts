// Web Bluetooth transport for the puck's BLE config console.
//
// Same wire protocol as the WebUSB transport in ../usb/transport.ts -- identical
// command opcodes, identical [marker][len][payload] reply frames -- carried by
// one GATT service (firmware: OpenPuck/ble_console_gatt.cpp) instead of a bulk
// endpoint pair: commands are written to one characteristic, replies arrive as
// notifications on another.
//
// The two carriers differ in shape, not content. WebUSB is pull: nothing
// arrives until a transferIn asks. Here notifications land whenever the puck
// sends them, cut to the link's MTU, so they accumulate in a buffer and the
// readers de-frame from its head (see $lib/protocol/stream).

import { chunkWrites, takeFrame } from '$lib/protocol/stream';
import {
	MARK_LIZARD,
	MARK_STATUS,
	type PuckTransport,
	type TransportEvents,
	type TransportLogger,
} from '$lib/usb/transport';

/** Vendor service the firmware advertises. */
export const BLE_SERVICE = 'b6f40001-9c8e-4f2a-a1d3-0b7e5c9a2f10';
/** Notify: device -> host byte stream. */
const CHAR_TX = 'b6f40002-9c8e-4f2a-a1d3-0b7e5c9a2f10';
/** Write: host -> device byte stream. */
const CHAR_RX = 'b6f40003-9c8e-4f2a-a1d3-0b7e5c9a2f10';

/**
 * A status blob over a link that never negotiated data-length extension is 11
 * notifications, one per connection event; at a 45 ms interval with a retry or
 * two that is over half a second. 3 s covers it with room, while staying under
 * the point where a dead link should just be reported.
 */
const FRAME_TIMEOUT_MS = 3000;
/** The lizard map is up to 770 bytes: ~40 notifications on a short-MTU link. */
const LIZARD_TIMEOUT_MS = 8000;
/** Runaway guard for the reassembly buffer; nothing legitimate queues this much. */
const ACC_MAX = 8192;

/**
 * How long to keep trying to get back to a puck whose link dropped. A mode
 * switch or settings reboot has it advertising again in about three seconds;
 * the rest is margin for walking back into range.
 */
const RECONNECT_FOR_MS = 60_000;
/** Pause between connection attempts; an advertisement cuts it short. */
const RETRY_MS = 1500;
/** Pause between looks at the browser's list of granted devices. */
const LIST_RETRY_MS = 3000;

export const bleSupported = typeof navigator !== 'undefined' && !!navigator.bluetooth;
/** Whether the browser can hand back a puck picked earlier, without the picker. */
export const bleCanRemember = bleSupported && !!navigator.bluetooth!.getDevices;

export class BleTransport implements PuckTransport {
	private dev: BTDevice | null = null;
	private rx: BTCharacteristic | null = null;
	private tx: BTCharacteristic | null = null;
	private events: TransportEvents;
	private log: TransportLogger;

	private acc = new Uint8Array(0);
	private wake: (() => void) | null = null;
	/** Record size of the lizard dump last asked for; the frame does not carry it. */
	private lizardRec = 24;
	/** GATT allows one operation at a time, so writes queue behind each other. */
	private writing: Promise<void> = Promise.resolve();
	/** Bumped by close() so a reconnect loop from an older session stops. */
	private session = 0;
	/** Look for the puck until close(), not just for RECONNECT_FOR_MS. */
	keepTrying = false;
	/** Devices from the picker; these stay usable for the life of the page. */
	private picked = new Map<string, BTDevice>();

	constructor(events: TransportEvents, log: TransportLogger) {
		this.events = events;
		this.log = log;
	}

	get connected() {
		return this.rx !== null;
	}

	/** The puck this transport is on, or is looking for. */
	get device(): BTDevice | null {
		return this.dev;
	}

	/** Show the browser's Bluetooth picker, filtered to pucks with the console on. */
	async choose(): Promise<BTDevice | null> {
		if (!bleSupported) {
			this.log.error('this browser has no Web Bluetooth — use Chrome or Edge');
			return null;
		}
		try {
			const d = await navigator.bluetooth!.requestDevice({ filters: [{ services: [BLE_SERVICE] }] });
			this.picked.set(d.id, d);
			return d;
		} catch (e) {
			// Dismissing the picker rejects too; that is not worth an error line.
			if ((e as Error).name !== 'NotFoundError') this.log.error(`bluetooth: ${(e as Error).message}`);
			return null;
		}
	}

	async connect(): Promise<boolean> {
		const d = await this.choose();
		if (!d) return false;
		this.close();
		this.adopt(d);
		const ok = await this.open();
		if (!ok) this.close();
		return ok;
	}

	/**
	 * Go after a puck picked earlier, with no picker, until it answers or
	 * close() is called. `onListed(false)` means the browser does not list it:
	 * either the grant is gone, or Chromium runs without its "new permissions
	 * backend" flag and lists only what the system's Bluetooth sees right now.
	 * The two look the same from here, so keep asking.
	 */
	async resume(id: string, onListed: (listed: boolean) => void) {
		this.close();
		const session = this.session;
		for (;;) {
			const listed = this.picked.has(id) ? [] : await navigator.bluetooth?.getDevices?.().catch(() => []);
			const d = this.picked.get(id) ?? listed?.find((x) => x.id === id);
			if (this.session !== session) return;
			onListed(!!d);
			if (d) {
				this.keepTrying = true;
				this.adopt(d);
				void this.reconnect(session, 0);
				return;
			}
			await new Promise((r) => setTimeout(r, LIST_RETRY_MS));
			if (this.session !== session) return;
		}
	}

	private adopt(d: BTDevice) {
		this.dev = d;
		d.addEventListener('gattserverdisconnected', this.onDisconnect);
	}

	/** Drop the link and forget the device; no reconnect follows. */
	close() {
		this.session++;
		this.keepTrying = false;
		const d = this.dev;
		this.dev = null;
		this.unlink();
		if (d) {
			d.removeEventListener('gattserverdisconnected', this.onDisconnect);
			try {
				d.gatt?.disconnect();
			} catch {
				// Already gone.
			}
		}
	}

	private async open(): Promise<boolean> {
		const d = this.dev;
		if (!d?.gatt) return false;
		try {
			const server = await d.gatt.connect();
			const svc = await server.getPrimaryService(BLE_SERVICE);
			const tx = await svc.getCharacteristic(CHAR_TX);
			const rx = await svc.getCharacteristic(CHAR_RX);
			this.acc = new Uint8Array(0);
			tx.addEventListener('characteristicvaluechanged', this.onNotify);
			// After a dropped link Chromium on Linux still counts the old
			// subscription as active: start alone succeeds, yet no notification
			// ever arrives. Stopping first makes it subscribe on the new link.
			await tx.startNotifications();
			await tx.stopNotifications();
			await tx.startNotifications();
			if (this.dev !== d) return false;
			this.tx = tx;
			this.rx = rx;
			this.writing = Promise.resolve();
		} catch (e) {
			this.log.error(`bluetooth connect failed: ${(e as Error).message}`);
			this.unlink();
			return false;
		}
		const name = d.name ?? 'puck';
		this.log.ok(`connected over Bluetooth — ${name}`);
		// The advertised name ends in the last four characters of the USB serial.
		this.events.onOpen({ isDongle: false, serial: name, vendorId: 0, productId: 0 });
		return true;
	}

	private unlink() {
		this.tx?.removeEventListener('characteristicvaluechanged', this.onNotify);
		this.tx = null;
		this.rx = null;
		this.acc = new Uint8Array(0);
		this.signal();
	}

	private signal() {
		const w = this.wake;
		this.wake = null;
		w?.();
	}

	private onNotify = (ev: Event) => {
		const v = (ev.target as unknown as BTCharacteristic).value;
		if (!v) return;
		const m = new Uint8Array(this.acc.length + v.byteLength);
		m.set(this.acc);
		m.set(new Uint8Array(v.buffer, v.byteOffset, v.byteLength), this.acc.length);
		this.acc = m.length > ACC_MAX ? m.slice(m.length - ACC_MAX) : m;
		this.signal();
	};

	private onDisconnect = () => {
		if (!this.rx) return;
		this.unlink();
		this.events.onGone();
		void this.reconnect(this.session);
	};

	/**
	 * A reboot (mode switch, settings import) drops the link and the puck is
	 * advertising again a few seconds later. The granted device object stays
	 * valid for the life of the page, so no picker is needed to get back.
	 */
	private async reconnect(session: number, firstWait = RETRY_MS) {
		const deadline = Date.now() + RECONNECT_FOR_MS;
		const live = () => this.session === session && !!this.dev && !this.rx;
		for (let wait = firstWait; live() && (this.keepTrying || Date.now() < deadline); wait = RETRY_MS) {
			if (wait) await this.nextAttempt(this.dev!, wait);
			if (!live()) return;
			const d = this.dev!;
			try {
				// Quiet probe: open() logs its own failures, which would fill the
				// log with one line per attempt while the puck is still booting.
				await d.gatt?.connect();
			} catch {
				continue;
			}
			// Closed mid-attempt: the link would stay up with nobody using it,
			// and a connected puck is invisible to everyone else.
			if (this.dev?.id !== d.id) d.gatt?.disconnect();
			if (live() && (await this.open())) return;
		}
	}

	/**
	 * Wait for the next try, or less if the puck is heard. Listening is not just
	 * for speed: BlueZ forgets an unpaired device soon after it goes quiet, and
	 * connect() then fails at once however close the puck is, until a scan has
	 * seen it again.
	 *
	 * The scan ends with every wait. It should not run into connect(), where a new
	 * link was seen dropping, and it must not run on: the adapter reports each
	 * device once per scan, so an endless one hides the puck from everything on
	 * the computer, the browser's own picker included.
	 */
	private async nextAttempt(d: BTDevice, ms: number) {
		const scan = new AbortController();
		// Not awaited: it settles only once the scan is up, or never does.
		d.watchAdvertisements?.({ signal: scan.signal }).catch(() => {});
		await new Promise<void>((resolve) => {
			const done = () => {
				clearTimeout(t);
				d.removeEventListener('advertisementreceived', done);
				resolve();
			};
			const t = setTimeout(done, ms);
			d.addEventListener('advertisementreceived', done);
		});
		scan.abort();
	}

	async send(bytes: number[]): Promise<void> {
		const rx = this.rx;
		if (!rx) return;
		const job = this.writing.then(async () => {
			for (const part of chunkWrites(bytes)) await rx.writeValueWithResponse(part);
		});
		// The queue must survive a failed write, or every later one is skipped.
		this.writing = job.catch(() => {});
		try {
			await job;
		} catch (e) {
			if (this.rx) this.log.error(`bluetooth write err: ${(e as Error).message}`);
		}
	}

	/** Resolves when more bytes arrive, the link drops, or the deadline passes. */
	private waitMore(deadline: number): Promise<void> {
		return new Promise((resolve) => {
			const t = setTimeout(
				() => {
					if (this.wake === done) this.wake = null;
					resolve();
				},
				Math.max(1, deadline - Date.now()),
			);
			const done = () => {
				clearTimeout(t);
				resolve();
			};
			this.wake = done;
		});
	}

	private async take(marker: number, timeoutMs: number): Promise<Uint8Array | null> {
		const deadline = Date.now() + timeoutMs;
		for (;;) {
			const r = takeFrame(this.acc, marker, this.lizardRec);
			if (r.consumed) this.acc = this.acc.slice(r.consumed);
			if (r.frame) return r.frame;
			if (!this.rx) return null;
			if (Date.now() >= deadline) {
				// A frame that never completed would hold up every frame queued
				// behind it; start clean for the next exchange.
				this.acc = new Uint8Array(0);
				return null;
			}
			await this.waitMore(deadline);
		}
	}

	/** readLen is a WebUSB transfer size and means nothing on a notify stream. */
	async readFrame(marker: number, minLen = 0, _readLen = 256): Promise<Uint8Array | null> {
		const f = await this.take(marker, FRAME_TIMEOUT_MS);
		if (!f) return null;
		const p = f.slice(2);
		return p.length >= minLen ? p : null;
	}

	readBlob() {
		return this.readFrame(MARK_STATUS, 12);
	}

	/**
	 * Whatever has arrived, waiting for the first byte. The capture and flight
	 * readers run their own frame decoders over what this returns, and the
	 * status poll is suspended while they do, so the stream is theirs alone.
	 */
	async readRaw(_len: number): Promise<Uint8Array | null> {
		const deadline = Date.now() + FRAME_TIMEOUT_MS;
		while (this.acc.length === 0) {
			if (!this.rx || Date.now() >= deadline) return null;
			await this.waitMore(deadline);
		}
		const out = this.acc;
		this.acc = new Uint8Array(0);
		return out;
	}

	async readLizardFrame(recSize = 16): Promise<{ acc: Uint8Array; count: number } | null> {
		this.lizardRec = recSize;
		const f = await this.take(MARK_LIZARD, LIZARD_TIMEOUT_MS);
		return f ? { acc: f, count: f[1] } : null;
	}
}
