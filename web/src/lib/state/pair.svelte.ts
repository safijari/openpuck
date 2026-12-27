// Pairing & controller management over WebHID, ported from the hand-written
// panel's #365 tab. Why WebHID instead of the panel's WebUSB channel: the
// official Valve puck has no WebUSB interface at all, and the command channel
// (feature reports on the vendor 0xFF00 collection) is byte-identical across
// Valve puck, OpenPuck and Steam Machine receiver -- so one engine pairs and
// manages all of them, plus a controller plugged in over USB, plus -- wirelessly
// -- a controller already connected to a puck, through that puck's feature-1
// relay. WebUSB cannot claim the HID interfaces, so this coexists with the
// WebUSB session.

import { device } from '$lib/state/device.svelte';
import { logs } from '$lib/state/log.svelte';
import { fwup } from '$lib/state/fwup.svelte';
import { hexDec, hexEnc } from '$lib/protocol/backup';
import {
	CTRL_HID_FILTERS,
	PAIR_BOND_NAMES,
	PAIR_OP,
	PUCK_HID_FILTERS,
	VALVE_PUCK_HID,
	WIRELESS_REBOOT_MAGIC,
	devKey,
	feBytes,
	feFind,
	feFrame,
	hasVendorCollection,
	pairText,
	randKey,
	recKeyHex,
	recName,
	sameBondKey,
	ser16,
	zstr,
} from '$lib/protocol/hid';

/** One granted HID interface of a puck, plus its last-read bond record. */
export interface PairIface {
	dev: HIDDevice;
	rec: number[] | null;
}

export interface PairPuck {
	id: number;
	serial: string;
	kind: string;
	ifaces: PairIface[];
	/** Indices into ifaces whose slot has a controller linked. */
	linked: number[];
}

export interface PairCtrl {
	id: number;
	serial: string;
	dev: HIDDevice | null;
	/** Set when the controller is wired through a puck's relay, not plugged in. */
	via: { puckId: number; slot: number } | null;
	/** esb/bond and esb/bond_2 records; null = empty or unread. */
	slots: (number[] | null)[];
	/** Which bond slot the controller is currently on (-1 = unknown). */
	active: number;
	/** Set after 0x95; suppresses "gone" verdicts while it re-links (~20s). */
	freshReboot: number;
	/** Last read got no usable answer; the row says so instead of "empty". */
	readFail: boolean;
}

/** Everything the pair confirm dialog needs, resolved before the write starts. */
export interface PairPlan {
	pk: PairPuck;
	slot: number;
	c: PairCtrl;
	cslot: number;
	key: number[];
	cname: string;
	pname: string;
	wireless: boolean;
	/**
	 * The puck side is written over the panel's own link (WebUSB or Bluetooth)
	 * instead of WebHID; `pk` is then a stand-in with no interfaces.
	 */
	viaPanel?: boolean;
}

/** Pair-form value for the puck the panel is connected to. */
export const PANEL_PUCK = 'panel';

export interface ClonePlan {
	todo: number[][];
	free: number[];
	serial: string;
}

const sleep = (ms: number) => new Promise((r) => setTimeout(r, ms));

/** localStorage key holding the clone records between the two steps (see CLONE below). */
const CLONE_KEY = 'opk-clone-recs';

class PairState {
	busy = $state(false);
	/** One-line status for the section footer, set by every action. */
	statusText = $state('');

	// The HIDDevice handles must not be deep-proxied by $state, so the lists
	// stay plain and `rev` is the only reactive surface; `model` re-evaluates
	// whenever an action bumps it.
	private pucks: PairPuck[] = [];
	private ctrls: PairCtrl[] = [];
	private rev = $state(0);
	private seq = 1;
	private removed = new Set<string>();

	cloneRecs = $state<number[][]>([]);

	// Pair-form selections: '' | numeric ids, or 'auto' for the slot selects.
	formPuck = $state('');
	formPuckSlot = $state('auto');
	formCtrl = $state('');
	formCtrlSlot = $state('auto');

	get model() {
		void this.rev;
		return { pucks: this.pucks, ctrls: this.ctrls };
	}

	private touch() {
		this.rev++;
	}

	private say(t: string) {
		this.statusText = t;
		this.touch();
	}

	puckById(id: number): PairPuck | undefined {
		return this.pucks.find((x) => x.id === id);
	}

	ctrlById(id: number): PairCtrl | undefined {
		return this.ctrls.find((x) => x.id === id);
	}

	/**
	 * Whether the pair form should offer the panel-connected puck as a target.
	 * Only over Bluetooth: that puck is plugged in elsewhere, so WebHID cannot
	 * see it and the panel link is the only way to write its side. On a cable
	 * the WebHID path is the better one, and it also works on firmware too old
	 * for the bond-import command this relies on.
	 */
	get panelPuckOffered(): boolean {
		return device.overBle;
	}

	get panelPuckLabel(): string {
		return `${device.serial || 'connected puck'} · over Bluetooth`;
	}

	/** The panel-connected puck's bond slots, for the slot picker; null until read. */
	panelSlots = $state<(number[] | null)[] | null>(null);

	async refreshPanelSlots() {
		try {
			this.panelSlots = await device.fetchBondSlots();
		} catch {
			this.panelSlots = null;
		}
	}

	puckLabel(pk: PairPuck | undefined): string {
		if (!pk) return 'puck';
		return (pk.kind && pk.kind !== 'puck' ? pk.kind : 'puck') + (pk.serial ? ` ${pk.serial}` : '');
	}

	ctrlLabel(c: PairCtrl): string {
		if (c.via) {
			const pk = this.puckById(c.via.puckId);
			return `wireless · via ${this.puckLabel(pk)} slot ${c.via.slot + 1} · ${c.serial || 'connected controller'}`;
		}
		return `USB · ${c.serial || '?'}`;
	}

	// ---- feature-report plumbing ----

	/**
	 * SET the report ONCE, then poll bare GETs until the budget expires. Why not
	 * re-send the SET on every retry: on rid 1 a relayed query arms the puck's
	 * pendingQueryCmd, and every GET stalls while it's armed (puck_hid.cpp
	 * handleGet wraps the transfer to zero length -> Chrome rejects) until the
	 * controller's tag-4 answer lands. Re-arming before each read guarantees the
	 * next GET stalls again, so the answer could never be collected; bare GETs
	 * between SETs are what let scpair.py harvest it. The SET is re-sent only
	 * when the transfer itself failed, or the reply was for ANOTHER command. A
	 * right-cmd reply that fails opts.check is terminal -- a link-down puck
	 * answers with a local echo of our payload, and no retry changes its shape.
	 *
	 * NotFoundError rethrows so callers can drop a device that went away.
	 * opts.timeout races each GET against a timer; opts.onFail reports why.
	 */
	private async feQuery(
		d: HIDDevice,
		rid: number,
		cmd: number,
		pl: number[] | null,
		opts: {
			delay?: number;
			budget?: number;
			timeout?: number;
			check?: (b: Uint8Array, o: number) => boolean;
			onFail?: (e: Error) => void;
		} = {},
	): Promise<{ b: Uint8Array; o: number } | null> {
		const delay = opts.delay ?? 40;
		const budget = opts.budget ?? (rid === 1 ? 2600 : 700);
		const data = feFrame(cmd, pl);
		let lastErr: Error | null = null;
		let sent = false;
		const t0 = Date.now();
		while (Date.now() - t0 < budget) {
			if (!sent) {
				try {
					if (!d.opened) await d.open();
					await d.sendFeatureReport(rid, data);
					sent = true;
				} catch (e) {
					lastErr = e as Error;
					if ((e as Error).name === 'NotFoundError') throw e;
					await sleep(delay);
					continue;
				}
			}
			try {
				const p = d.receiveFeatureReport(rid);
				// The timer may win the race; keep a late settle from warning as unhandled.
				p.catch(() => {});
				const v = await Promise.race([p, sleep(opts.timeout ?? 300).then(() => null)]);
				if (!v) lastErr = new Error('no reply');
				// Stall or silence: keep polling bare GETs, never re-SET.
				else {
					const b = feBytes(v);
					const o = feFind(b, cmd);
					if (o < 0) {
						lastErr = new Error('reply was for another command');
						sent = false;
					} else if (!opts.check || opts.check(b, o)) return { b, o };
					else {
						lastErr = new Error('reply had an unexpected shape');
						break;
					}
				}
			} catch (e) {
				lastErr = e as Error;
				if ((e as Error).name === 'NotFoundError') throw e;
			}
			await sleep(delay);
		}
		if (opts.onFail) opts.onFail(lastErr ?? new Error('no reply'));
		return null;
	}

	private async feSet(d: HIDDevice, rid: number, cmd: number, pl: number[] | null) {
		if (!d.opened) await d.open();
		await d.sendFeatureReport(rid, feFrame(cmd, pl));
	}

	private static dead(e: unknown): boolean {
		const m = (e as Error)?.message ?? '';
		return !!(e && ((e as Error).name === 'NotFoundError' || /disconnect/i.test(m)));
	}

	/** A controller that just got 0x95 is mid-reboot; don't treat that window as "gone". */
	private recentReboot(c: PairCtrl): boolean {
		return !!(c.freshReboot && Date.now() - c.freshReboot < 30_000);
	}

	private resyncTimers: Record<string, number> = {};

	/** Coalesce delayed re-syncs so a just-paired controller becomes visible without hunting for Refresh. */
	private resyncSoon(ms: number, tag: string) {
		clearTimeout(this.resyncTimers[tag]);
		this.resyncTimers[tag] = window.setTimeout(() => {
			this.resyncTimers[tag] = 0;
			if (!this.busy) void this.refreshAll().catch((e) => logs.error(`pair: re-sync failed — ${e?.message ?? e}`));
		}, ms);
	}

	private dropPuck(pk: PairPuck, why: string) {
		this.pucks = this.pucks.filter((x) => x !== pk);
		this.ctrls = this.ctrls.filter((c) => !(c.via && c.via.puckId === pk.id));
		logs.info(`pair: dropped ${this.puckLabel(pk)} — ${why}`);
		this.touch();
	}

	private dropCtrl(c: PairCtrl, why: string) {
		this.ctrls = this.ctrls.filter((x) => x !== c);
		logs.info(`pair: dropped controller ${this.ctrlLabel(c)} — ${why}`);
		this.touch();
	}

	private async readSlotRec(d: HIDDevice, onFail?: (e: Error) => void): Promise<number[] | null> {
		const r = await this.feQuery(d, 2, PAIR_OP.readSlot, null, {
			delay: 50,
			check: (b, o) => b[o + 1] === 0x18 && b.length >= o + 26,
			onFail,
		});
		return r ? Array.from(r.b.slice(r.o + 2, r.o + 26)) : null;
	}

	private async slotLinked(d: HIDDevice): Promise<boolean> {
		const r = await this.feQuery(d, 2, PAIR_OP.slotLinked, null, { check: (b, o) => b.length > o + 2 });
		return !!(r && r.b[r.o + 2] === 2);
	}

	// ---- puck adoption ----

	/**
	 * Fold granted interfaces into one puck with its bond slots. Shared by the
	 * picker and the re-attach of previously authorized devices (auto: quiet).
	 *
	 * Bond-slot interfaces answer 0xA3 and carry the vendor 0xFF00 collection.
	 * Prefer those that ALSO carry 0x0001 (mouse/keyboard): that is OpenPuck's
	 * full slot descriptor, and the preference keeps its wake-mouse interface
	 * out. When every interface is vendor-only (the official puck's) the
	 * preference cannot discriminate and keep-first-4 drops the extra the same
	 * way scpair.py treats each esb interface as one slot.
	 */
	private async adoptPucks(picked: HIDDevice[], auto: boolean): Promise<boolean> {
		const all = picked.filter((d) => hasVendorCollection(d.collections));
		if (all.length < picked.length) {
			logs.info(
				`pair: ${picked.length - all.length} of ${picked.length} granted interfaces have no vendor collection (wake/boot mouse — expected)`,
			);
		}
		let cand = all.filter((d) => d.collections.some((c) => c.usagePage === 0x0001));
		if (!cand.length) cand = all;
		const ifaces: PairIface[] = [];
		const skipped: string[] = [];
		for (const d of cand) {
			let rec: number[] | null = null;
			let why: string | null = null;
			try {
				rec = await this.readSlotRec(d, (e) => {
					why = e?.message ?? String(e);
				});
			} catch (e) {
				why = String((e as Error)?.message ?? e);
			}
			if (why === null && rec === null) why = 'no 0xA3 bond answer';
			if (why !== null) {
				skipped.push(why);
				logs.info(`pair: interface skipped — ${why}`);
				continue;
			}
			ifaces.push({ dev: d, rec });
		}
		if (!ifaces.length) {
			const detail = skipped.length
				? `every interface was skipped: ${skipped.join(' · ')}`
				: 'none of the granted interfaces carried the vendor 0xFF00 collection';
			if (!auto) {
				this.say(
					`no bond slot answered — ${detail}. Is the puck really in Steam mode (back-4 + A)?` +
						(device.connected && !device.isDongle
							? ' The panel is also connected to a puck over WebUSB — try Disconnecting it first, then re-add.'
							: ''),
				);
			}
			logs.error(`pair: add failed — ${detail}`);
			return false;
		}
		if (ifaces.length > 4) {
			logs.info(`pair: heads-up — ${ifaces.length} slot-like interfaces answered; keeping the first 4`);
			ifaces.length = 4;
		}
		const pk: PairPuck = { id: this.seq++, serial: '', kind: 'puck', ifaces, linked: [] };
		// identity: idx 1 = the serial sticker; idx 3 = "OpenPuck <ver>" vs a bare git hash.
		const s = await this.feQuery(ifaces[0].dev, 2, PAIR_OP.identity, [1], { check: (b, o) => b.length > o + 3 });
		if (s) pk.serial = pairText(Array.from(s.b.slice(s.o + 3)));
		const k = await this.feQuery(ifaces[0].dev, 2, PAIR_OP.identity, [3], { check: (b, o) => b.length > o + 3 });
		const ks = k ? pairText(Array.from(k.b.slice(k.o + 3))) : '';
		pk.kind = /OpenPuck/i.test(ks) ? 'OpenPuck' : ifaces[0].dev.productId === 0x1305 ? 'Steam Machine' : 'Valve puck';
		// The picker can't tell two identical pucks apart: re-adding the same serial refreshes instead of duping.
		const dup = pk.serial ? this.pucks.find((x) => x.serial === pk.serial) : undefined;
		const target = dup ?? pk;
		if (dup) {
			for (const f of ifaces) {
				try {
					await f.dev.close();
				} catch {
					/* already gone */
				}
			}
			logs.info(`pair: ${this.puckLabel(dup)} was already added — refreshed it`);
		} else {
			this.pucks.push(pk);
			logs.info(
				`pair: added ${this.puckLabel(pk)} — ${ifaces.length} bond slot(s)` + (pk.serial ? '' : ' (serial unreadable)'),
			);
		}
		if (!auto) this.say(`added ${this.puckLabel(target)} — reading slots…`);
		// linked[] is what syncAllWireless keys off; probe it NOW so a freshly
		// added puck surfaces its live controllers without a manual Refresh.
		await this.refreshPuck(target);
		await this.crossCheck(target);
		if (!auto) {
			this.say(
				`added ${this.puckLabel(target)} — ${target.ifaces.length} slot(s)` +
					(target.linked.length ? `, ${target.linked.length} live` : ''),
			);
		}
		this.touch();
		return true;
	}

	async addPuck() {
		if (this.busy) return;
		if (!navigator.hid) {
			this.say('this browser has no WebHID — use Chrome or Edge');
			logs.error('pair: this browser has no WebHID — use Chrome or Edge');
			return;
		}
		let picked: HIDDevice[];
		try {
			picked = await navigator.hid.requestDevice({ filters: PUCK_HID_FILTERS });
		} catch (e) {
			this.say(`picker failed: ${(e as Error)?.message ?? e}`);
			logs.error(`pair: puck picker failed — ${(e as Error)?.message ?? e}`);
			return;
		}
		if (!picked?.length) {
			this.say('nothing was picked — the dialog closed without a selection');
			logs.info('pair: puck picker returned no devices');
			return;
		}
		this.busy = true;
		this.say(`picked ${picked.length} interface(s) — probing bond slots…`);
		try {
			await this.adoptPucks(picked, false);
		} catch (e) {
			logs.error(`pair: ${(e as Error)?.message ?? e}`);
			this.say(`failed — ${(e as Error)?.message ?? e}`);
		} finally {
			this.busy = false;
			try {
				await this.syncAllWireless();
			} catch (e) {
				logs.error(`pair: wireless sync failed — ${(e as Error)?.message ?? e}`);
			}
			this.touch();
		}
	}

	private async refreshPuck(pk: PairPuck) {
		pk.linked = [];
		for (let i = 0; i < pk.ifaces.length; i++) {
			const f = pk.ifaces[i];
			try {
				const rec = await this.readSlotRec(f.dev);
				if (rec !== null) f.rec = rec;
				if (await this.slotLinked(f.dev)) pk.linked.push(i);
			} catch (e) {
				if (PairState.dead(e)) {
					this.dropPuck(pk, 'went away');
					return;
				}
				logs.info(`pair: ${this.puckLabel(pk)} slot ${i} read failed — ${(e as Error)?.message ?? e}`);
			}
		}
		this.touch();
	}

	/** Row-level Refresh button. */
	async refreshPuckRow(id: number) {
		if (this.busy) return;
		const pk = this.puckById(id);
		if (!pk) return;
		this.busy = true;
		try {
			await this.refreshPuck(pk);
			await this.syncAllWireless();
		} finally {
			this.busy = false;
			this.touch();
		}
	}

	/**
	 * A controller connected to this puck is manageable THROUGH it: feature-1
	 * writes on the puck's slot interface are relayed over RF and 0xED reads come
	 * back via the tag-4 answer -- the wireless path scpair.py uses. Mirror one
	 * controller entry per linked slot; drop the ones whose link went down.
	 */
	private async syncAllWireless() {
		for (const c of this.ctrls.slice()) {
			if (!c.via) continue;
			const pk = this.puckById(c.via.puckId);
			if (!pk || (!pk.linked.includes(c.via.slot) && !this.recentReboot(c))) {
				this.dropCtrl(c, 'its puck link went down');
				continue;
			}
			const ifc = pk.ifaces[c.via.slot];
			if (!ifc) {
				this.dropCtrl(c, 'its puck slot went away');
				continue;
			}
			c.dev = ifc.dev;
			if (!this.recentReboot(c)) await this.readCtrl(c);
		}
		for (const pk of this.pucks) {
			for (const s of pk.linked) {
				let c = this.ctrls.find((x) => x.via && x.via.puckId === pk.id && x.via.slot === s);
				if (!c) {
					c = {
						id: this.seq++,
						serial: '',
						dev: pk.ifaces[s].dev,
						via: { puckId: pk.id, slot: s },
						slots: [null, null],
						active: -1,
						freshReboot: 0,
						readFail: false,
					};
					this.ctrls.push(c);
					logs.info(
						`pair: controller connected wirelessly to ${this.puckLabel(pk)} slot ${s} — added as a wireless source`,
					);
					await this.readCtrl(c);
				}
				c.dev = pk.ifaces[s].dev;
			}
		}
		this.touch();
	}

	private async readCtrl(c: PairCtrl): Promise<boolean> {
		// Wireless reads ride the RF relay + the rid-1 stall/poll dance -- be
		// patient (scpair retries the same way); a pad straight off USB answers
		// in milliseconds.
		const delay = c.via ? 60 : 40;
		const budget = c.via ? 1500 : 1000;
		c.readFail = false;
		try {
			const s = await this.feQuery(c.dev!, 1, PAIR_OP.identity, [1], {
				delay,
				budget,
				check: (b, o) => b.length > o + 3,
			});
			if (s) c.serial = pairText(Array.from(s.b.slice(s.o + 3)));
			// Which of the controller's two bond slots is selected (user/wireless_transport: 2/3).
			const t = await this.feQuery(c.dev!, 1, PAIR_OP.readSetting, zstr('user/wireless_transport'), {
				delay,
				budget,
				check: (b, o) => b[o + 1] === 1,
			});
			c.active = -1;
			if (t) {
				const v = t.b[t.o + 2];
				c.active = v === 2 ? 0 : v === 3 ? 1 : -1;
			}
			let answered = 0;
			for (let i = 0; i < 2; i++) {
				// An esb/bond read answers len 24 (record) or 0 (empty). A different
				// length means the relay link was down and the puck echoed our
				// settings name back -- that echo would decode as a garbage
				// "record", so reject it and let the row say the read failed.
				const r = await this.feQuery(c.dev!, 1, PAIR_OP.readSetting, zstr(PAIR_BOND_NAMES[i]), {
					delay,
					budget,
					check: (b, o) => (b[o + 1] === 0 || b[o + 1] === 24) && b.length > o + 1,
				});
				c.slots[i] = null;
				if (!r) continue;
				answered++;
				if (r.b[r.o + 1] > 0) {
					const rec = Array.from(r.b.slice(r.o + 2, r.o + 2 + Math.min(r.b[r.o + 1], 24)));
					while (rec.length < 24) rec.push(0);
					if (rec.some((x) => x)) c.slots[i] = rec; // all-zero record = empty slot
				}
			}
			// Neither bond read got ANY reply: say so in the row instead of
			// pretending both slots are empty.
			if (!answered) c.readFail = true;
			this.touch();
			return true;
		} catch (e) {
			c.readFail = true;
			if (PairState.dead(e)) {
				this.dropCtrl(c, c.via ? 'its puck went away' : 'was unplugged');
				return false;
			}
			logs.info(`pair: controller read failed — ${(e as Error)?.message ?? e}`);
			this.touch();
			return false;
		}
	}

	/** Row-level Refresh button. */
	async refreshCtrlRow(id: number) {
		if (this.busy) return;
		const c = this.ctrlById(id);
		if (!c?.dev) return;
		this.busy = true;
		try {
			await this.readCtrl(c);
		} finally {
			this.busy = false;
			this.touch();
		}
	}

	/** Fold granted interfaces in as USB controllers. Shared by picker + re-attach (auto: quiet). */
	private async adoptCtrls(picked: HIDDevice[], auto: boolean): Promise<number> {
		// A pad exposes several HID interfaces; only the vendor one speaks the
		// rid-1 command channel (the 0xAE serial read doubles as the probe).
		let added = 0;
		let unreadable = 0;
		const skipped: string[] = [];
		for (const d of picked) {
			if (!hasVendorCollection(d.collections)) continue;
			let s: { b: Uint8Array; o: number } | null = null;
			try {
				s = await this.feQuery(d, 1, PAIR_OP.identity, [1], { budget: 800, check: (b, o) => b.length > o + 3 });
			} catch (e) {
				skipped.push(String((e as Error)?.message ?? e));
				continue;
			}
			if (!s) {
				skipped.push('no 0xAE answer');
				continue;
			}
			const serial = pairText(Array.from(s.b.slice(s.o + 3)));
			if (serial && this.ctrls.some((x) => !x.via && x.serial === serial)) {
				logs.info(`pair: controller ${serial} was already added`);
				try {
					await d.close();
				} catch {
					/* already gone */
				}
				continue;
			}
			const c: PairCtrl = {
				id: this.seq++,
				serial,
				dev: d,
				via: null,
				slots: [null, null],
				active: -1,
				freshReboot: 0,
				readFail: false,
			};
			this.ctrls.push(c);
			added++;
			await this.readCtrl(c);
			if (c.readFail) unreadable++;
			logs.info(
				`pair: added USB controller ${serial || '?'}${c.readFail ? ' — bond read failed (re-seat it, then Refresh)' : ''}`,
			);
		}
		if (!added) {
			if (!auto) {
				this.say(
					'no controller command interface answered' +
						(skipped.length ? ` (${skipped.join(' · ')})` : '') +
						' — plug the controller in over USB and retry',
				);
			}
			logs.error('pair: no controller command interface answered — plug the controller in over USB');
		} else if (!auto) {
			this.say(
				`added ${added} controller(s)` +
					(unreadable ? ` — ${unreadable} unreadable, hit Refresh once it answers` : '') +
					(skipped.length ? `; ${skipped.length} interface(s) skipped` : ''),
			);
		}
		this.touch();
		return added;
	}

	async addCtrl() {
		if (this.busy) return;
		if (!navigator.hid) {
			this.say('this browser has no WebHID — use Chrome or Edge');
			logs.error('pair: this browser has no WebHID — use Chrome or Edge');
			return;
		}
		let picked: HIDDevice[];
		try {
			picked = await navigator.hid.requestDevice({ filters: CTRL_HID_FILTERS });
		} catch (e) {
			this.say(`picker failed: ${(e as Error)?.message ?? e}`);
			logs.error(`pair: controller picker failed — ${(e as Error)?.message ?? e}`);
			return;
		}
		if (!picked?.length) {
			this.say('nothing was picked — the dialog closed without a selection');
			return;
		}
		this.busy = true;
		this.say(`picked ${picked.length} interface(s) — probing…`);
		try {
			await this.adoptCtrls(picked, false);
		} catch (e) {
			logs.error(`pair: ${(e as Error)?.message ?? e}`);
			this.say(`failed — ${(e as Error)?.message ?? e}`);
		} finally {
			this.busy = false;
			this.touch();
		}
	}

	// ---- auto attach ----

	/**
	 * The browser remembers picker authorizations, so previously added
	 * pucks/controllers re-attach WITHOUT the dialog: on page load, refresh and
	 * hot-plug. Chrome hands out one HIDDevice per interface, so group by
	 * (VID,PID,serial). Explicitly removed devices are never re-added.
	 */
	async autoScan(reentrant = false) {
		if (!navigator.hid || (this.busy && !reentrant)) return;
		let ds: HIDDevice[];
		try {
			ds = await navigator.hid.getDevices();
		} catch {
			return;
		}
		const byId = (d: HIDDevice, f: { vendorId: number; productId: number }) =>
			f.vendorId === d.vendorId && f.productId === d.productId;
		const groups: { key: string; puck: boolean; devs: HIDDevice[] }[] = [];
		for (const d of ds) {
			if (!hasVendorCollection(d.collections)) continue; // wake/boot mouse
			const puck = PUCK_HID_FILTERS.some((f) => byId(d, f));
			const ctrl = !puck && CTRL_HID_FILTERS.some((f) => byId(d, f));
			if (!puck && !ctrl) continue;
			const key = devKey(d);
			if (this.removed.has(key)) continue;
			let g = groups.find((x) => x.key === key);
			if (!g) groups.push((g = { key, puck, devs: [] }));
			g.devs.push(d);
		}
		if (!groups.length) return;
		if (!reentrant) this.busy = true;
		let pucks = 0;
		let ctrls = 0;
		let silent = 0;
		try {
			for (const g of groups) {
				let ok = false;
				try {
					if (g.puck) ok = await this.adoptPucks(g.devs, true);
					else {
						let s: { b: Uint8Array; o: number } | null = null;
						let sd: HIDDevice | null = null;
						for (const d of g.devs) {
							try {
								s = await this.feQuery(d, 1, PAIR_OP.identity, [1], { budget: 800, check: (b, o) => b.length > o + 3 });
							} catch {
								/* keep probing the group's other interfaces */
							}
							if (s) {
								sd = d;
								break;
							}
						}
						// 28DE:1302 is shared by a real Steam Controller and the
						// ReversePuck dongle. A 0xED settings read tells them apart:
						// a real pad answers esb/bond with its VALUE length (0 empty /
						// 24 record), the dongle answers with a [cmd][declared len]
						// echo. No value-length answer -> not a pad; the dongle is
						// managed in the Paired pucks card, so skip it.
						if (s && sd?.productId === 0x1302) {
							let real: { b: Uint8Array; o: number } | null = null;
							try {
								real = await this.feQuery(sd, 1, PAIR_OP.readSetting, zstr(PAIR_BOND_NAMES[0]), {
									budget: 900,
									check: (b, o) => (b[o + 1] === 0 || b[o + 1] === 24) && b.length > o + 1,
								});
							} catch {
								/* treat as not-a-pad */
							}
							if (!real) {
								logs.info(
									'pair: auto-scan skipped 28DE:1302 — no bond value (ReversePuck dongle? managed in the Paired pucks card)',
								);
								continue;
							}
						}
						if (s) ok = (await this.adoptCtrls(g.devs, true)) > 0;
					}
				} catch (e) {
					if (!PairState.dead(e))
						logs.error(`pair: auto-scan ${g.puck ? 'puck' : 'controller'} failed — ${(e as Error)?.message ?? e}`);
				}
				if (ok) {
					if (g.puck) pucks++;
					else ctrls++;
				} else silent++;
			}
		} finally {
			if (!reentrant) this.busy = false;
			if (pucks || ctrls) {
				this.say(`re-attached from browser memory: ${pucks} puck(s), ${ctrls} controller(s)`);
				logs.info(`pair: auto-scan re-attached ${pucks} puck(s), ${ctrls} controller(s)`);
				try {
					await this.syncAllWireless();
				} catch {
					/* status already set */
				}
			} else if (silent) {
				this.say(
					`${silent} previously authorized device(s) didn't answer — plug them in (puck: Steam mode) and hit Refresh all`,
				);
			}
			this.touch();
		}
	}

	/** Page-load bootstrap: re-attach remembered devices and watch for hot-plug. */
	init() {
		if (typeof navigator === 'undefined' || !navigator.hid) return;
		void this.autoScan();
		// Hot-plug: plugging in a previously authorized device fires "connect"
		// (once per interface), so debounce into a re-scan; a scan that lands
		// while another action holds the bus retries once after it frees up.
		let t = 0;
		navigator.hid.addEventListener('connect', () => {
			clearTimeout(t);
			t = window.setTimeout(() => {
				const run = () => this.autoScan().catch((e) => logs.error(`pair: auto-scan failed — ${e?.message ?? e}`));
				if (this.busy) setTimeout(run, 2000);
				else run();
			}, 600);
		});
	}

	// ---- pairing ----

	/**
	 * Resolve the form selections into a concrete plan (slots, fresh random key,
	 * names). The UI confirms the plan, then calls doPair() -- the key it shows
	 * in the dialog is the one that gets written.
	 */
	async planPair(): Promise<{ error: string } | { plan: PairPlan }> {
		const viaPanel = this.formPuck === PANEL_PUCK;
		let pk: PairPuck | undefined;
		let used: boolean[];
		if (viaPanel) {
			if (!this.panelPuckOffered) return { error: 'the puck is no longer connected' };
			await this.refreshPanelSlots();
			if (!this.panelSlots) return { error: "this puck's firmware is too old to take a pairing over the panel link" };
			used = this.panelSlots.map((r) => !!r);
			// Only the advertised name is known here; it stands in for the serial.
			pk = { id: 0, serial: device.serial || '', kind: '', ifaces: [], linked: [] };
		} else {
			pk = this.puckById(+this.formPuck);
			if (!pk) return { error: 'add a puck first' };
			used = pk.ifaces.map((f) => !!f.rec);
		}
		let slot = this.formPuckSlot === 'auto' ? used.findIndex((u) => !u) : +this.formPuckSlot;
		if (slot < 0 || slot >= used.length) {
			return {
				error:
					this.formPuckSlot === 'auto'
						? 'all four puck slots are used — unpair one, or pick a slot to overwrite'
						: `puck slot ${slot} is not available`,
			};
		}
		const c = this.ctrlById(+this.formCtrl);
		if (!c) return { error: 'add or pick a controller first' };
		let cslot = this.formCtrlSlot === 'auto' ? c.slots.findIndex((r) => !r) : +this.formCtrlSlot;
		if (cslot < 0) {
			return {
				error:
					this.formCtrlSlot === 'auto'
						? 'both controller slots are used — unpair one side, or pick a slot to overwrite'
						: `controller slot ${cslot + 1} is not available`,
			};
		}
		return {
			plan: {
				pk,
				slot,
				c,
				cslot,
				// A fresh random key every time; names default to each device's serial.
				key: randKey(),
				cname: c.serial || '',
				pname: pk.serial || '',
				wireless: !!c.via,
				viaPanel,
			},
		};
	}

	async doPair(plan: PairPlan) {
		if (this.busy) return;
		const { pk, slot, c, cslot, key, cname, pname } = plan;
		this.busy = true;
		this.say('pairing…');
		// Panel-link pairing only: the slot's previous record until the puck
		// has persisted the new one, so a failure can put it back.
		let undo: { rec: number[] | null } | null = null;
		try {
			// 1) puck side: 0xA2 writes the slot's record (Steam's own pairing
			//    write), verified by reading it back. Over the panel link the
			//    same record goes in through the bond-import command instead.
			const rec = [...key, ...ser16(cname)];
			let back: number[] | null | undefined;
			if (plan.viaPanel) {
				undo = { rec: this.panelSlots?.[slot] ?? null };
				await device.writeBondSlot(slot, rec);
				back = (await device.fetchBondSlots())?.[slot];
			} else {
				await this.feSet(pk.ifaces[slot].dev, 2, PAIR_OP.writeSlot, rec);
				await sleep(80);
				back = await this.readSlotRec(pk.ifaces[slot].dev);
			}
			const ok = back && rec.every((x, i) => x === back[i]);
			logs.info(
				`pair: ${this.puckLabel(pk)} slot ${slot} <- controller ${cname || c.serial || '?'} key ${hexOf(key)}${
					ok ? ' (verified)' : ' (readback MISMATCH — re-read to confirm)'
				}`,
			);
			// 2) controller side: 0xEE stages the bond under esb/bond[_2], 0xEF
			//    commits. Direct over USB, or wirelessly through the relay.
			const nm = zstr(PAIR_BOND_NAMES[cslot]);
			await this.feSet(c.dev!, 1, PAIR_OP.stageBond, [...nm, ...key, ...ser16(pname)]);
			await sleep(80);
			await this.feSet(c.dev!, 1, PAIR_OP.commitBond, nm);
			await sleep(150);
			if (plan.viaPanel) {
				// The puck keeps the record in RAM until told to persist it, and
				// reboots to do so; the panel link drops and reconnects.
				await device.commitBonds();
				undo = null;
				logs.info('pair: puck is saving the pairing and rebooting — the panel reconnects on its own');
			}
			// 3) reboot into wireless so it picks up the new bond -- same tail as scpair/pairtui.
			await this.feSet(c.dev!, 1, PAIR_OP.reboot, WIRELESS_REBOOT_MAGIC);
			c.freshReboot = Date.now();
			this.say('paired — controller rebooting into wireless');
			logs.info(`pair: done — ${this.puckLabel(pk)} slot ${slot} <-> controller slot ${cslot + 1} (key ${hexOf(key)})`);
			if (plan.wireless) {
				logs.info(
					`pair: to join the NEW puck first, power-cycle the controller holding RB (slot 1) or LB (slot 2) + A + Steam`,
				);
			} else {
				logs.info('pair: the controller is rebooting into wireless — it may drop off USB');
			}
		} catch (e) {
			logs.error(`pair FAILED — ${(e as Error)?.message ?? e}`);
			this.say(`failed — ${(e as Error)?.message ?? e}`);
			if (undo) {
				await device
					.writeBondSlot(slot, undo.rec)
					.then(() => logs.info(`pair: puck slot ${slot} put back as it was`))
					.catch(() => logs.warn(`pair: could not restore puck slot ${slot}; replug the puck to discard the change`));
			}
			if (PairState.dead(e)) {
				if (c.via) {
					const pk2 = this.puckById(c.via.puckId);
					if (pk2) this.dropPuck(pk2, 'went away');
				} else this.dropCtrl(c, 'was unplugged');
			}
		} finally {
			this.busy = false;
			await this.refreshAll().catch((e) =>
				logs.error(`pair: post-pair refresh failed — ${(e as Error)?.message ?? e}`),
			);
			this.say(
				plan.wireless
					? 'paired — the controller is rebooting into wireless'
					: 'paired — the controller is rebooting; it may drop off USB',
			);
			// Reboot + re-link takes ~10-25s; one late re-sync turns "paired"
			// into a visible wireless row without hunting for Refresh.
			this.resyncSoon(15_000, 'pair');
		}
	}

	async renamePuckSlot(puckId: number, slot: number, name: string) {
		if (this.busy) return;
		const pk = this.puckById(puckId);
		const rec = pk?.ifaces[slot]?.rec;
		if (!pk || !rec) {
			this.say(`slot ${slot} is empty`);
			return;
		}
		this.busy = true;
		try {
			await this.feSet(pk.ifaces[slot].dev, 2, PAIR_OP.writeSlot, [...rec.slice(0, 8), ...ser16(name)]);
			logs.info(`pair: renamed ${this.puckLabel(pk)} slot ${slot} -> ${name || '(none)'}`);
			await this.refreshPuck(pk);
		} catch (e) {
			logs.error(`pair: rename failed — ${(e as Error)?.message ?? e}`);
			if (PairState.dead(e)) this.dropPuck(pk, 'went away');
		} finally {
			this.busy = false;
			this.touch();
		}
	}

	async unpairPuckSlot(puckId: number, slot: number) {
		if (this.busy) return;
		const pk = this.puckById(puckId);
		if (!pk) return;
		this.busy = true;
		try {
			await this.feSet(pk.ifaces[slot].dev, 2, PAIR_OP.writeSlot, new Array(24).fill(0)); // 24 zeros = clear
			logs.info(`pair: cleared ${this.puckLabel(pk)} slot ${slot}`);
			await this.refreshPuck(pk);
			await this.syncAllWireless();
		} catch (e) {
			logs.error(`pair: unpair failed — ${(e as Error)?.message ?? e}`);
			if (PairState.dead(e)) this.dropPuck(pk, 'went away');
		} finally {
			this.busy = false;
			this.touch();
		}
	}

	async renameCtrlSlot(ctrlId: number, slot: number, name: string) {
		if (this.busy) return;
		const c = this.ctrlById(ctrlId);
		const rec = c?.slots[slot];
		if (!c || !c.dev || !rec) {
			this.say(`controller slot ${slot + 1} is empty`);
			return;
		}
		this.busy = true;
		try {
			const nm = zstr(PAIR_BOND_NAMES[slot]);
			await this.feSet(c.dev, 1, PAIR_OP.stageBond, [...nm, ...rec.slice(0, 8), ...ser16(name)]);
			await sleep(60);
			await this.feSet(c.dev, 1, PAIR_OP.commitBond, nm);
			logs.info(`pair: renamed controller slot ${slot + 1} puck -> ${name || '(none)'}`);
			if (!this.recentReboot(c)) await this.readCtrl(c);
		} catch (e) {
			logs.error(`pair: rename failed — ${(e as Error)?.message ?? e}`);
			if (PairState.dead(e)) this.dropCtrl(c, 'went away');
		} finally {
			this.busy = false;
			this.touch();
		}
	}

	async unpairCtrlSlot(ctrlId: number, slot: number) {
		if (this.busy) return;
		const c = this.ctrlById(ctrlId);
		if (!c?.dev) return;
		this.busy = true;
		try {
			const nm = zstr(PAIR_BOND_NAMES[slot]);
			await this.feSet(c.dev, 1, PAIR_OP.stageBond, [...nm, ...new Array(24).fill(0)]); // 24 zeros = wipe
			await sleep(60);
			await this.feSet(c.dev, 1, PAIR_OP.commitBond, nm);
			logs.info(`pair: cleared controller slot ${slot + 1}`);
			if (!this.recentReboot(c)) await this.readCtrl(c);
		} catch (e) {
			logs.error(`pair: unpair failed — ${(e as Error)?.message ?? e}`);
			if (PairState.dead(e)) this.dropCtrl(c, 'went away');
		} finally {
			this.busy = false;
			this.touch();
		}
	}

	/**
	 * Swap the two esb/bond records so the puck in slot 1 becomes slot 2 and
	 * vice versa. An empty partner is written as 24 zero bytes (= wipe), so this
	 * also moves an empty slot out of the way. The controller applies it on its
	 * next connection; Reboot (or a power cycle) makes it immediate.
	 */
	async swapCtrlSlots(ctrlId: number, from: number) {
		if (this.busy) return;
		const c = this.ctrlById(ctrlId);
		if (!c?.dev) return;
		const to = 1 - from;
		const a = c.slots[from];
		const b = c.slots[to];
		if (!a && !b) {
			this.say('both controller slots are empty');
			return;
		}
		this.busy = true;
		try {
			for (const [dst, rec] of [
				[to, a],
				[from, b],
			] as const) {
				const nm = zstr(PAIR_BOND_NAMES[dst]);
				await this.feSet(c.dev, 1, PAIR_OP.stageBond, [...nm, ...(rec ?? new Array(24).fill(0))]);
				await sleep(60);
				await this.feSet(c.dev, 1, PAIR_OP.commitBond, nm);
				await sleep(60);
			}
			logs.info(
				`pair: swapped controller slots — ${recName(a) || 'empty'} (slot ${from + 1}) <-> ${recName(b) || 'empty'} (slot ${to + 1}); reboot the controller to apply`,
			);
			if (!this.recentReboot(c)) await this.readCtrl(c);
		} catch (e) {
			logs.error(`pair: swap failed — ${(e as Error)?.message ?? e}`);
			if (PairState.dead(e)) this.dropCtrl(c, 'went away');
		} finally {
			this.busy = false;
			this.touch();
		}
	}

	async rebootCtrl(ctrlId: number) {
		if (this.busy) return;
		const c = this.ctrlById(ctrlId);
		if (!c?.dev) return;
		const wireless = !!c.via;
		this.busy = true;
		try {
			await this.feSet(c.dev, 1, PAIR_OP.reboot, wireless ? WIRELESS_REBOOT_MAGIC : []);
			c.freshReboot = Date.now();
			logs.info(`pair: reboot sent to controller ${c.serial || '?'}${wireless ? ' (into wireless)' : ''}`);
			this.say('controller rebooting…');
			this.resyncSoon(20_000, 'reboot');
		} catch (e) {
			logs.error(`pair: reboot failed — ${(e as Error)?.message ?? e}`);
			if (PairState.dead(e)) this.dropCtrl(c, 'went away');
		} finally {
			this.busy = false;
			this.touch();
		}
	}

	removePuck(pkId: number) {
		const pk = this.puckById(pkId);
		if (!pk) return;
		for (const f of pk.ifaces) {
			this.removed.add(devKey(f.dev));
			void f.dev.close().catch(() => {});
		}
		this.dropPuck(pk, 'removed by user');
	}

	removeCtrl(ctrlId: number) {
		const c = this.ctrlById(ctrlId);
		if (!c) return;
		// Wireless rows are synthesized from the puck's linked slots -- only a
		// genuinely USB-added controller may keep its device key out of autoScan.
		if (!c.via && c.dev) this.removed.add(devKey(c.dev));
		void c.dev?.close().catch(() => {});
		this.dropCtrl(c, 'removed by user');
	}

	async refreshAll() {
		if (this.busy) return;
		this.busy = true;
		this.say('refreshing…');
		try {
			for (const pk of this.pucks.slice()) await this.refreshPuck(pk);
			await this.syncAllWireless();
			for (const c of this.ctrls.slice()) {
				if (!c.via && !this.recentReboot(c) && c.dev) await this.readCtrl(c);
			}
			this.say('');
			await this.autoScan(true); // also picks up devices authorized since the page loaded
		} finally {
			this.busy = false;
			this.touch();
		}
	}

	/**
	 * If this puck IS the one the panel is connected to over WebUSB, its 0x09
	 * bond export is ground truth for slot order. Best effort: silently skips on
	 * firmware too old for 0x09, a serial mismatch, or a puck that isn't the
	 * connected one.
	 */
	private async crossCheck(pk: PairPuck) {
		if (!device.connected || device.isDongle || !pk.serial) return;
		// Debug-CDC / lizard boots suffix the USB serial.
		const usb = (device.serial || '').replace(/[CL]$/, '');
		if (usb !== pk.serial) return;
		let slots: (number[] | null)[] | null = null;
		try {
			slots = await device.fetchBondSlots();
		} catch {
			/* too old or busy */
		}
		if (!slots) return;
		const keyOf = (r: number[] | null) => (r ? hexOf(r.slice(0, 8)) : null);
		const hk = pk.ifaces.map((f) => keyOf(f.rec));
		const wk = slots.map(keyOf);
		const sorted = (a: (string | null)[]) => a.filter(Boolean).sort().join(',');
		if (sorted(hk) !== sorted(wk)) {
			logs.warn(
				"pair: warning — the WebUSB bond export of the connected OpenPuck doesn't match this puck's WebHID view; re-add it (did the picker grab the other puck?)",
			);
			return;
		}
		if (hk.join() === wk.join()) return; // already in order
		const used = [false, false, false, false];
		const nf: (PairIface | null)[] = [null, null, null, null];
		for (let i = 0; i < 4; i++) {
			if (!wk[i]) continue;
			const j = hk.findIndex((k, jj) => k === wk[i] && !used[jj]);
			if (j >= 0) {
				used[j] = true;
				nf[i] = pk.ifaces[j];
			}
		}
		let cur = 0;
		for (let i = 0; i < 4; i++) {
			if (!nf[i]) {
				while (cur < 4 && used[cur]) cur++;
				if (cur < 4) {
					nf[i] = pk.ifaces[cur];
					used[cur] = true;
				}
			}
		}
		// A puck that probed fewer interfaces than the export has slots leaves
		// trailing nulls -- drop them.
		pk.ifaces = nf.filter((x): x is PairIface => !!x);
		// Wireless entries reference their puck slot by index -- the reshuffle
		// moved it; repoint by device identity or their relay writes would land
		// on the wrong interface (and the wrong controller).
		for (const c of this.ctrls) {
			if (!c.via || c.via.puckId !== pk.id) continue;
			const j = pk.ifaces.findIndex((f) => f.dev === c.dev);
			if (j >= 0) c.via.slot = j;
			else this.dropCtrl(c, 'its puck slot went away');
		}
		// Link state is indexed by iface position -- re-probe after the reshuffle.
		pk.linked = [];
		for (let i = 0; i < pk.ifaces.length; i++) {
			try {
				if (await this.slotLinked(pk.ifaces[i].dev)) pk.linked.push(i);
			} catch {
				/* interface gone */
			}
		}
		logs.info('pair: reconciled slot order with the WebUSB bond export (interface order differed)');
	}

	// ---- clone from an official puck ----

	/**
	 * Step 1: read the official puck's bond records over WebHID and stash them in
	 * localStorage -- with one USB port the official puck is unplugged before the
	 * OpenPuck goes in, and a reload in between must not lose them.
	 */
	async cloneRead() {
		if (!navigator.hid) {
			logs.error('clone: this browser has no WebHID — use Chrome or Edge');
			return;
		}
		let picked: HIDDevice[];
		try {
			picked = await navigator.hid.requestDevice({
				filters: [{ vendorId: VALVE_PUCK_HID.vendorId, productId: VALVE_PUCK_HID.productId }],
			});
		} catch (e) {
			logs.error(`clone: picker failed — ${(e as Error)?.message ?? e}`);
			return;
		}
		if (!picked?.length) return;
		const recs: number[][] = [];
		for (const d of picked) {
			if (!hasVendorCollection(d.collections)) continue;
			try {
				const r = await this.feQuery(d, 2, PAIR_OP.readSlot, null, {
					check: (b, o) => b[o + 1] === 0x18 && b.length >= o + 26,
				});
				if (!r) continue;
				const rec = Array.from(r.b.slice(r.o + 2, r.o + 26));
				if (rec.slice(0, 8).every((x) => x === 0)) continue; // non-slot interface reads empty
				if (!recs.some((x) => sameBondKey(x, rec))) recs.push(rec);
			} catch {
				/* an interface without the bond command; the slot interfaces still answer */
			} finally {
				try {
					if (d.opened) await d.close();
				} catch {
					/* already gone */
				}
			}
		}
		const hint =
			' — with both pucks plugged in the picker lists two identical "Steam Controller Puck" entries; read again and pick the other one.';
		if (!recs.length) {
			logs.info(
				'clone: no controller pairings found on the selected puck' + (device.connected && !device.isDongle ? hint : ''),
			);
			this.say('no controller pairings found on the selected puck');
			return;
		}
		// Both pucks share VID/PID and name, so the picker can't tell them
		// apart: catch reading this OpenPuck's own bonds back.
		if (device.connected && !device.isDongle) {
			let slots: (number[] | null)[] | null = null;
			try {
				slots = await device.fetchBondSlots();
			} catch {
				/* firmware too old */
			}
			if (slots && recs.every((r) => slots!.some((x) => x && sameBondKey(x, r)))) {
				logs.warn(`clone: those are this OpenPuck's own pairings (or they're already cloned)${hint}`);
				this.say("those are this OpenPuck's own pairings — pick the official puck in the dialog");
				return;
			}
		}
		this.cloneRecs = recs;
		try {
			localStorage.setItem(CLONE_KEY, JSON.stringify(recs.map(hexOf)));
		} catch {
			/* storage full/blocked: the records still live in memory for this session */
		}
		logs.info(`clone: read ${recs.length} pairing(s) from the official puck`);
		this.say(
			`holding ${recs.length} pairing(s)` +
				(device.connected && !device.isDongle
					? ` — ready to write to OpenPuck ${device.serial || '?'}`
					: '. Unplug the official puck, plug in the OpenPuck, Connect, then write.'),
		);
	}

	/** Re-hydrate the stashed clone records (called once from the section). */
	loadCloneRecs() {
		try {
			const a = JSON.parse(localStorage.getItem(CLONE_KEY) ?? '[]') as string[];
			this.cloneRecs = a.map((h: string) => hexDec(h)).filter((r) => r.length === 24);
		} catch {
			this.cloneRecs = [];
		}
	}

	forgetCloneRecs() {
		this.cloneRecs = [];
		try {
			localStorage.removeItem(CLONE_KEY);
		} catch {
			/* ignore */
		}
		this.say('');
	}

	/**
	 * Step 2 plan: what would be written, where. null + reason when the write is
	 * impossible or a no-op (the UI shows the reason and skips the dialog).
	 */
	async planCloneWrite(): Promise<{ ok: true; plan: ClonePlan } | { ok: false; reason: string }> {
		if (!device.connected || device.isDongle || !this.cloneRecs.length) {
			return {
				ok: false,
				reason: device.isDongle
					? 'connect an OpenPuck (not a ReversePuck dongle) to write them'
					: 'connect an OpenPuck first',
			};
		}
		// The 0x09 bond dump doubles as the capability probe: firmware that can't
		// export can't import (0x0D) either.
		let slots: (number[] | null)[] | null = null;
		try {
			slots = await device.fetchBondSlots();
		} catch (e) {
			return { ok: false, reason: (e as Error)?.message ?? String(e) };
		}
		if (!slots) return { ok: false, reason: "this OpenPuck's firmware is too old for bond import; update it first" };
		const todo = this.cloneRecs.filter((r) => !slots!.some((x) => x && sameBondKey(x, r)));
		if (!todo.length) {
			this.forgetCloneRecs();
			return { ok: false, reason: 'those pairings are already on this OpenPuck — nothing to do' };
		}
		const free = [0, 1, 2, 3].filter((s) => !slots![s]);
		if (todo.length > free.length) {
			return {
				ok: false,
				reason: `needs ${todo.length} free slot(s) but this OpenPuck has ${free.length} — remove a pairing first`,
			};
		}
		return { ok: true, plan: { todo, free, serial: device.serial || '?' } };
	}

	async doCloneWrite(plan: ClonePlan) {
		fwup.open('Clone from official puck');
		try {
			fwup.stage(`Writing ${plan.todo.length} pairing(s)`, 10);
			// One call: each record is acked, then a single 0x0E commit + reboot.
			await device.cloneBonds(plan.free, plan.todo);
			this.forgetCloneRecs();
			logs.info(
				`cloned ${plan.todo.length} pairing(s) into slot(s) ${plan.free.slice(0, plan.todo.length).join(',')} — rebooting`,
			);
			fwup.finish(true, 'Pairings copied — the OpenPuck is rebooting. Turn the controller on and it connects here.');
		} catch (e) {
			logs.error(`clone FAILED — ${(e as Error)?.message ?? e}`);
			fwup.finish(false, `${(e as Error)?.message ?? e} — reconnect and retry.`, 'Clone failed');
		}
	}
}

const hexOf = (b: number[]) => hexEnc(b);

/** WebHID pairing engine + the clone-from-official-puck flow. */
export const pair = new PairState();
