import { describe, expect, it } from 'vitest';
import {
	MARK_RF,
	RF_FLAG_AMBIENT,
	RF_FLAG_HANDOFF,
	RF_FLAG_LIVE,
	RF_FLAG_PENDING,
	RF_FLAG_RUNNING,
	builderActive,
	builderStatusText,
	builderWorkflowBlocked,
	hopStatusText,
	hopWorkflowBlocked,
	parseRfStatus,
	rfChLabel,
	rfElapsedLabel,
	surveyStateText,
	type RfStatus,
} from '../rf';

/** A minimal v1 status frame with `count` channel rows. */
function frame(count: number, opts: { flags?: number; tail?: number[]; version?: number } = {}): Uint8Array {
	const p = new Uint8Array(13 + count * 9 + 28);
	p[0] = opts.version ?? 1;
	p[1] = opts.flags ?? 0;
	p[2] = 5; // current
	p[3] = 0; // target
	p[4] = 18; // startup
	p[5] = count;
	for (let i = 0; i < count; i++) {
		const q = 13 + i * 9;
		p[q] = 2 + i; // channel
		p[q + 6] = 3; // trials
	}
	if (opts.tail) opts.tail.forEach((v, i) => (p[13 + count * 9 + i] = v));
	return p;
}

describe('parseRfStatus', () => {
	it('rejects junk, short frames and wrong versions', () => {
		expect(parseRfStatus(null)).toBeNull();
		expect(parseRfStatus(new Uint8Array(12))).toBeNull();
		expect(parseRfStatus(frame(0, { version: 2 }))).toBeNull();
	});

	it('reads the header', () => {
		const s = parseRfStatus(frame(2));
		expect(s).not.toBeNull();
		expect(s!.current).toBe(5);
		expect(s!.startup).toBe(18);
		expect(s!.channelCount).toBe(2);
		expect(s!.channels.map((c) => c.channel)).toEqual([2, 3]);
	});

	it('parses the append-only trailers at the right offsets', () => {
		// handoff(4) builder(7) survey(1) auto(5) surveyDiag(3) elapsed(8)
		const tail: number[] = [];
		tail[0] = 3; // hop phase
		tail[1] = 0x34; // elapsed16 lo
		tail[2] = 0x12; // elapsed16 hi
		tail[3] = 7; // old channel
		tail[4] = 2; // builder phase
		tail[5] = 9; // builder index
		tail[6] = 11; // builder channel
		tail[7] = 40; // progress
		tail[8] = 0b101; // mask
		tail[9] = 12; // best
		tail[10] = 0; // failure
		tail[11] = 10; // survey channel
		tail[12] = 2; // wait reason
		tail[13] = 0x10; // neutralMs lo = 16
		tail[14] = 0; // neutralMs hi
		tail[15] = 30; // cooldown
		tail[16] = 4; // failed target
		tail[17] = 2; // survey retry
		tail[18] = 0; // survey failure
		tail[19] = 0; // survey failure channel
		// full elapsed: 250_000 ms
		const full = 250_000;
		for (let i = 0; i < 4; i++) tail[20 + i] = (full >>> (8 * i)) & 0xff;
		for (let i = 0; i < 4; i++) tail[24 + i] = 0;
		const s = parseRfStatus(frame(1, { tail }));
		expect(s!.hop).toEqual({ phase: 3, elapsed: 250_000, oldChannel: 7 });
		expect(s!.builder).toEqual({ phase: 2, index: 9, channel: 11, progress: 40, mask: 0b101, best: 12, failure: 0 });
		expect(s!.surveyChannel).toBe(10);
		expect(s!.auto).toEqual({ waitReason: 2, neutralMs: 16, cooldown: 30, failedTarget: 4 });
		expect(s!.surveyDiag).toEqual({ retry: 2, failure: 0, failureChannel: 0 });
	});

	it('falls back to the 16-bit elapsed when the frame stops short', () => {
		const p = frame(1);
		const tail = 13 + 9;
		p[tail] = 4; // phase
		p[tail + 1] = 0xff;
		p[tail + 2] = 0x7f; // 32767
		// Truncate before the 8-byte full-width trailer.
		const s = parseRfStatus(p.slice(0, tail + 12));
		expect(s!.hop.elapsed).toBe(0x7fff);
	});
});

describe('derived text', () => {
	const base = parseRfStatus(frame(2))!;

	it('labels channels', () => {
		expect(rfChLabel(5)).toBe('Ch 5 · 2405 MHz');
		expect(rfChLabel(0)).toBe('—');
	});

	it('formats elapsed durations', () => {
		expect(rfElapsedLabel(250)).toBe('250 ms');
		expect(rfElapsedLabel(1500)).toBe('1.5 s');
		expect(rfElapsedLabel(65_000)).toBe('1m 05s');
		expect(rfElapsedLabel(3_725_000)).toBe('1h 02m');
	});

	it('describes handoff phases with wait reasons and cooldowns', () => {
		expect(hopStatusText(base)).toBe('Idle');
		const waiting = { ...base, hop: { phase: 1, elapsed: 0, oldChannel: 0 }, auto: { ...base.auto, waitReason: 2 } };
		// Any non-idle phase appends its elapsed time, even at 0 ms.
		expect(hopStatusText(waiting)).toBe('Input detected · waiting for neutral · 0 ms');
		const switching = { ...base, target: 9, hop: { phase: 3, elapsed: 2000, oldChannel: 0 } };
		expect(hopStatusText(switching)).toBe('Switching Ch 9 · 2.0 s');
		const cooling = { ...base, auto: { ...base.auto, cooldown: 45, failedTarget: 6 } };
		expect(hopStatusText(cooling)).toBe('Recovery cooldown · 45s · Ch 6 excluded');
	});

	it('describes builder phases', () => {
		expect(builderStatusText(base)).toBe('Idle');
		const testing = {
			...base,
			builder: { phase: 4, index: 2, channel: 8, progress: 30, mask: 0, best: 0, failure: 0 },
			channelCount: 14,
		};
		expect(builderStatusText(testing)).toBe('Testing 3/14 · Ch 8 · 30/60 s');
		const failed = { ...base, builder: { phase: 12, index: 0, channel: 0, progress: 0, mask: 0, best: 0, failure: 3 } };
		expect(builderStatusText(failed)).toBe('Failed · journal storage full');
	});

	it('knows which builder phases count as active', () => {
		expect(builderActive(base)).toBe(false);
		expect(builderActive({ ...base, builder: { ...base.builder, phase: 9 } })).toBe(true);
		expect(builderActive({ ...base, builder: { ...base.builder, phase: 10 } })).toBe(false);
	});

	it('describes survey states', () => {
		expect(surveyStateText(base)).toBe('not sampled');
		const running = { ...base, flags: RF_FLAG_RUNNING, surveyChannel: 7, surveyDiag: { ...base.surveyDiag, retry: 2 } };
		expect(surveyStateText(running)).toBe('retrying Ch 7 · 2/5');
		const queued = { ...base, flags: RF_FLAG_PENDING | RF_FLAG_HANDOFF };
		expect(surveyStateText(queued)).toBe('queued for handoff');
		const failed = { ...base, surveyDiag: { retry: 0, failure: 1, failureChannel: 4 } };
		expect(surveyStateText(failed)).toBe('failed · Ch 4 · sample timeout');
		const cached = { ...base, flags: RF_FLAG_AMBIENT, ambientGeneration: 3 };
		expect(surveyStateText(cached)).toBe('cached #3');
	});
});

describe('workflow interlocks', () => {
	const base = parseRfStatus(frame(2))!;
	const handoff = { ...base, flags: base.flags | RF_FLAG_HANDOFF | RF_FLAG_LIVE };
	const neutralWait = { ...handoff, hop: { phase: 1, elapsed: 0, oldChannel: 0 } };

	it('hop is blocked by any live handoff', () => {
		expect(hopWorkflowBlocked(base)).toBe(false);
		expect(hopWorkflowBlocked(handoff)).toBe(true);
	});

	it('builder may preempt only the waiting-for-neutral phase', () => {
		expect(builderWorkflowBlocked(base, false)).toBe(false);
		expect(builderWorkflowBlocked(base, true)).toBe(true); // local hop latch
		expect(builderWorkflowBlocked(handoff, false)).toBe(true);
		expect(builderWorkflowBlocked(neutralWait, false)).toBe(false);
	});
});

describe('frame marker', () => {
	it('is the dedicated 0xAD reply', () => {
		expect(MARK_RF).toBe(0xad);
		expect(RF_FLAG_RUNNING).toBe(1);
		expect(RF_FLAG_PENDING).toBe(2);
		expect(RF_FLAG_AMBIENT).toBe(4);
		expect(RF_FLAG_LIVE).toBe(8);
		expect(RF_FLAG_HANDOFF).toBe(16);
	});
});
