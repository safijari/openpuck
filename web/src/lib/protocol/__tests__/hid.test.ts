import { describe, expect, it } from 'vitest';
import {
	PAIR_BOND_NAMES,
	devKey,
	feBytes,
	feFind,
	feFrame,
	hasVendorCollection,
	pairText,
	recKeyHex,
	recName,
	sameBondKey,
	ser16,
	zstr,
} from '../hid';

describe('ser16', () => {
	it('NUL-pads a name to exactly 16 bytes', () => {
		const a = ser16('Deck');
		expect(a).toHaveLength(16);
		expect(a.slice(0, 4)).toEqual([68, 101, 99, 107]);
		expect(a.slice(4)).toEqual(new Array(12).fill(0));
	});

	it('keeps printable ASCII only and truncates at 15 chars', () => {
		const a = ser16('a\u0000b\u00e9é1234567890123456');
		// NB: keep the arrow -- bare String.fromCharCode in map() receives the
		// index as a second code unit.
		expect(
			a
				.filter((x) => x !== 0)
				.map((x) => String.fromCharCode(x))
				.join(''),
		).toBe('ab1234567890123');
	});

	it('treats null/undefined as empty', () => {
		expect(ser16(null)).toEqual(new Array(16).fill(0));
		expect(ser16(undefined)).toEqual(new Array(16).fill(0));
	});
});

describe('zstr', () => {
	it('appends the terminator', () => {
		expect(zstr('esb/bond')).toEqual([...PAIR_BOND_NAMES[0]].map((c) => c.charCodeAt(0)).concat(0));
	});
});

describe('pairText', () => {
	it('stops at the first NUL and strips non-printables', () => {
		const bytes = [...'abc\u0000trailing'].map((c) => c.charCodeAt(0));
		expect(pairText(bytes)).toBe('abc');
		const dirty = [...'a\u0001b\u007fc'].map((c) => c.charCodeAt(0));
		expect(pairText(dirty)).toBe('abc');
	});
});

describe('feFind', () => {
	it('handles Chrome keeping or dropping the report-id byte', () => {
		const noRid = new Uint8Array([0xa3, 0x18, 1, 2]);
		const withRid = new Uint8Array([0x02, 0xa3, 0x18, 1, 2]);
		expect(feFind(noRid, 0xa3)).toBe(0);
		expect(feFind(withRid, 0xa3)).toBe(1);
	});

	it('rejects a reply to another command', () => {
		expect(feFind(new Uint8Array([0x02, 0x18]), 0xa3)).toBe(-1);
	});
});

describe('feFrame', () => {
	it('frames [cmd][len][payload] into a 63-byte report', () => {
		const f = feFrame(0xee, [1, 2, 3]);
		expect(f).toHaveLength(63);
		expect(f[0]).toBe(0xee);
		expect(f[1]).toBe(3);
		expect(Array.from(f.slice(2, 5))).toEqual([1, 2, 3]);
	});

	it('an empty payload still sets len 0', () => {
		const f = feFrame(0x95, null);
		expect(f[1]).toBe(0);
	});
});

describe('feBytes', () => {
	it('wraps a DataView without copying the backing store', () => {
		const buf = new Uint8Array([0xa3, 0x18]);
		const v = feBytes(new DataView(buf.buffer));
		expect(Array.from(v)).toEqual([0xa3, 0x18]);
	});
});

describe('records and keys', () => {
	it('recName reads the name field, recKeyHex the UUID half', () => {
		const rec = new Uint8Array(24);
		rec.set([1, 2, 3, 4, 5, 6, 7, 8], 0);
		rec.set(
			[...'Pad'].map((c) => c.charCodeAt(0)),
			8,
		);
		expect(recName(rec)).toBe('Pad');
		expect(recKeyHex(rec)).toBe('0102030405060708');
		expect(recName(null)).toBe('');
		expect(recKeyHex(null)).toBe('');
	});
});

describe('sameBondKey', () => {
	it('compares only the 8 UUID bytes', () => {
		const a = [1, 2, 3, 4, 5, 6, 7, 8, 9];
		const b = [1, 2, 3, 4, 5, 6, 7, 8, 42];
		expect(sameBondKey(a, b)).toBe(true);
		expect(sameBondKey(a, [1, 2, 3, 4, 5, 6, 7, 9, 0])).toBe(false);
	});
});

describe('devKey', () => {
	it('groups one physical device across its interfaces', () => {
		const a = { vendorId: 0x28de, productId: 0x1304, serialNumber: 'AB12' };
		const b = { vendorId: 0x28de, productId: 0x1304, serialNumber: 'AB12' };
		expect(devKey(a)).toBe(devKey(b));
		expect(devKey({ ...a, serialNumber: '' })).not.toBe(devKey(a));
	});
});

describe('hasVendorCollection', () => {
	it('only the 0xFF00 collection speaks the command channel', () => {
		expect(hasVendorCollection([{ usagePage: 0xff00 }])).toBe(true);
		expect(hasVendorCollection([{ usagePage: 0x0001 }, { usagePage: 0x000c }])).toBe(false);
	});
});
