import { describe, expect, it } from 'vitest';
import { parseBlob } from '../blob';
import { buildBlob, buildXboxBlob } from '../fixtures';
import firmware from '../../../../../OpenPuck/webusb_config.cpp?raw';
import { NO_XBOX, XBT_END, XBT_OFFSET, XBT_PADS } from '../xbox';

describe('Xbox controllers in the status blob', () => {
	it('lists the pads in player order, keeping the firmware index', () => {
		const s = parseBlob(buildXboxBlob());
		expect(s.caps.xboxBle).toBe(true);
		expect(s.xbox.auto).toBe(true);
		expect(s.xbox.blocked).toBe(false);
		expect(s.xbox.pads).toMatchObject([
			{ index: 1, slot: 1, state: 'searching', battery: 0, intervalMs: 0, model: 'Xbox controller' },
			{
				index: 0,
				slot: 2,
				state: 'ready',
				battery: 87,
				intervalMs: 10,
				error: null,
				address: '0C:35:26:F1:9A:44',
				model: 'Xbox Series X|S controller',
			},
		]);
		expect(s.xbox.pads[0].error).toMatch(/no longer remembers/);
	});

	it('reports the pairing scan and its failure', () => {
		const p = buildXboxBlob();
		p[201] = 1;
		p[203] = 42;
		expect(parseBlob(p).xbox.pair).toEqual({ state: 'scanning', error: null, secondsLeft: 42 });
		p[201] = 4;
		p[202] = 2;
		expect(parseBlob(p).xbox.pair.error).toMatch(/already paired/);
		p[202] = 77;
		expect(parseBlob(p).xbox.pair.error).toMatch(/77/);
	});

	it('leaves out an unpaired pad whose link is still closing, and shows a pad without a slot', () => {
		const p = buildXboxBlob();
		p[204] = 6;
		p.fill(0, 209, 215);
		p[220] = 0xff;
		const { pads } = parseBlob(p).xbox;
		expect(pads).toHaveLength(1);
		expect(pads[0]).toMatchObject({ index: 1, slot: null });
	});

	it('is off below v26 and on a truncated payload', () => {
		const p = buildXboxBlob();
		expect(parseBlob(p.slice(0, 231)).caps.xboxBle).toBe(false);
		p[0] = 25;
		expect(parseBlob(p).caps.xboxBle).toBe(false);
		expect(parseBlob(p).xbox).toEqual(NO_XBOX);
		expect(parseBlob(buildBlob()).xbox).toEqual(NO_XBOX);
	});

	// The fixture above follows the parser, so it cannot catch a shift between
	// the two. The firmware indexes the frame, header included.
	it('uses the offsets the firmware writes', () => {
		const at = (re: RegExp) => Number(firmware.match(re)?.[1]);
		expect(at(/p\[(\d+)\] = \(uint8_t\)\(\(xi\.autoconn/) - 2).toBe(XBT_OFFSET);
		expect(at(/&p\[(\d+) \+ i \* WB_XBT_PAD\]/) - 2).toBe(XBT_OFFSET + 4);
		expect(at(/#define WB_PAYLEN \((\d+) \+/) + XBT_PADS * at(/#define WB_XBT_PAD (\d+)/)).toBe(XBT_END);
	});
});
