// WebHID pairing wire logic: the byte framing the Valve puck, OpenPuck and
// Steam Machine receiver all answer identically on their vendor 0xFF00 feature
// channel. Pure helpers only -- the query/retry engine lives in the pair store
// because it needs the live HIDDevice handles.

import { hexEnc } from './backup';

/**
 * Puck-like devices: official Valve puck, OpenPuck, Steam Machine receiver
 * (28DE:1305). The browser picker lists them indistinguishably by name.
 */
export const PUCK_HID_FILTERS: { vendorId: number; productId: number }[] = [
	{ vendorId: 0x28de, productId: 0x1304 },
	{ vendorId: 0x28de, productId: 0x1305 },
];

/**
 * Controllers reachable over USB. 0x1302 is shared with the ReversePuck dongle,
 * which answers the write commands but not the bond reads -- autoScan probes
 * one bond setting to tell a real pad from the dongle and skips it.
 */
export const CTRL_HID_FILTERS: { vendorId: number; productId: number }[] = [
	{ vendorId: 0x28de, productId: 0x1302 },
	{ vendorId: 0x28de, productId: 0x1301 },
	{ vendorId: 0x28de, productId: 0x1303 },
	{ vendorId: 0x28de, productId: 0x1205 },
];

/** The clone card's step-1 reader only ever wants an official puck. */
export const VALVE_PUCK_HID = { vendorId: 0x28de, productId: 0x1304, usagePage: 0xff00 };

/**
 * The controller keeps its two puck bonds as settings "esb/bond" /
 * "esb/bond_2". UI shows them 1-based: Slot 1 = RB, Slot 2 = LB at power-on.
 */
export const PAIR_BOND_NAMES = ['esb/bond', 'esb/bond_2'];

/** Feature-report commands, identical across puck / OpenPuck / Steam Machine receiver. */
export const PAIR_OP = {
	/** rid 2: write a puck slot's 24-byte record [key 8 + name 16]; 24 zeros clear it. */
	writeSlot: 0xa2,
	/** rid 2: read a puck slot's record; answers [..][0x18][24 bytes]. */
	readSlot: 0xa3,
	/** rid 2: is a controller linked to this slot (answer byte 2)? */
	slotLinked: 0xb4,
	/** rid 2: identity -- idx 1 = serial sticker, idx 3 = "OpenPuck <ver>" vs bare git hash. */
	identity: 0xae,
	/** rid 1 (relayed to the controller): read a zstring setting; 0xAE idx 1 = serial. */
	readSetting: 0xed,
	/** rid 1: stage a bond [name\0][key 8][serial 16], then 0xEF commits, 24 zeros wipe. */
	stageBond: 0xee,
	commitBond: 0xef,
	/** rid 1: reboot; [0x52 0xAF 0x27 0xA4] reboot into wireless, empty = stay on USB. */
	reboot: 0x95,
} as const;

/** Magic tail of the wireless-reboot command; same constant scpair.py uses. */
export const WIRELESS_REBOOT_MAGIC = [0x52, 0xaf, 0x27, 0xa4];

/** The bond record's 16-byte "serial" field carries a user-facing name: the scpair.py convention. */
export function ser16(name: string | null | undefined): number[] {
	const s = String(name ?? '')
		.replace(/[^\x20-\x7e]/g, '')
		.slice(0, 15);
	const a: number[] = [];
	for (let i = 0; i < s.length; i++) a.push(s.charCodeAt(i));
	while (a.length < 16) a.push(0);
	return a;
}

export function zstr(s: string): number[] {
	const a: number[] = [];
	for (let i = 0; i < s.length; i++) a.push(s.charCodeAt(i));
	a.push(0);
	return a;
}

export function randKey(): number[] {
	const a = new Uint8Array(8);
	crypto.getRandomValues(a);
	return Array.from(a);
}

/** NUL-terminated latin1 text, printable-ASCII-only and trimmed: names and serials decode this way. */
export function pairText(bytes: ArrayLike<number>): string {
	const s = new TextDecoder('latin1').decode(Uint8Array.from(bytes));
	const z = s.indexOf('\0');
	return (z >= 0 ? s.slice(0, z) : s).replace(/[^\x20-\x7e]/g, '').trim();
}

/** A 24-byte record's name field. */
export function recName(rec: ArrayLike<number> | null): string {
	return rec ? pairText(Array.from(rec).slice(8, 24)) : '';
}

export function recKeyHex(rec: ArrayLike<number> | null): string {
	return rec ? hexEnc(Array.from(rec).slice(0, 8)) : '';
}

export function feBytes(v: DataView | ArrayBuffer | Uint8Array): Uint8Array {
	if (v instanceof DataView) return new Uint8Array(v.buffer, v.byteOffset, v.byteLength);
	if (v instanceof ArrayBuffer) return new Uint8Array(v);
	return v;
}

/**
 * Chrome may or may not keep the report-id byte at the front of a received
 * feature report (it varies with the report id); -1 means this reply is for
 * somebody else's command -- Steam polls the same interfaces concurrently.
 */
export function feFind(b: Uint8Array, cmd: number): number {
	return b[0] === cmd ? 0 : b[1] === cmd ? 1 : -1;
}

/** SET payload: [cmd][len][payload...], padded to the 63-byte report size. */
export function feFrame(cmd: number, pl: number[] | null): Uint8Array {
	const a = new Uint8Array(63);
	a[0] = cmd;
	a[1] = pl ? pl.length : 0;
	if (pl) a.set(pl, 2);
	return a;
}

/** One physical puck answers with one HIDDevice per interface; group by this. */
export function devKey(d: { vendorId: number; productId: number; serialNumber: string }): string {
	return `${d.vendorId}:${d.productId}:${d.serialNumber || ''}`;
}

/** Only the vendor 0xFF00 collection speaks the command channel; wake/boot mice carry neither. */
export function hasVendorCollection(collections: readonly { usagePage: number }[]): boolean {
	return collections.some((c) => c.usagePage === 0xff00);
}

/** Two records are the same bond when their UUID halves match, whatever the name field says. */
export function sameBondKey(a: ArrayLike<number>, b: ArrayLike<number>): boolean {
	for (let i = 0; i < 8; i++) if (a[i] !== b[i]) return false;
	return true;
}
