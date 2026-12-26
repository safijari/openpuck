// RF channel recovery & journal transport. The v22 firmware answers RF status
// requests (field 97) with a dedicated 0xAD frame instead of the config blob,
// because the channel table is far too big for the blob's spare bytes.
//
// Frame body (after the [0xAD][len] header, which readFrame strips):
//   13-byte header: version, flags, current, target, startup, channelCount,
//     journalWrites, ambientGeneration u16, journalSequence u32
//   channelCount x 9-byte rows: channel, ambientRssi, designation, worstPct,
//     meanPct, confidence, trials, penalty, recentOrder
//   append-only trailers, in this order:
//     handoff:   phase u8, elapsed u16 (legacy clamp), oldChannel u8      (4)
//     builder:   phase, index, channel, progress, mask, best, failure     (7)
//     survey:    ambientSurveyChannel u8                                  (1)
//     auto-ho:   waitReason, neutralMs u16, cooldown, failedTarget        (5)
//     surveyDiag: retry, failure, failureChannel                          (3)
//     handoffElapsed: full 64-bit ms                                     (8)
// The trailers are append-only: offsets of the header and rows never move,
// and every read is length-guarded so an older frame just yields zeros.

/** Frame marker of the RF status reply. */
export const MARK_RF = 0xad;

/** Smallest viable body: the 13-byte header. */
export const RF_STATUS_MIN = 13;

/** Firmware channel pool size (RF_RECOVERY_STATUS_CHANNELS). */
export const RF_CHANNELS = 14;

/** Status frame flags (firmware rf_link.h). */
export const RF_FLAG_RUNNING = 1;
export const RF_FLAG_PENDING = 2;
export const RF_FLAG_AMBIENT = 4;
export const RF_FLAG_LIVE = 8;
export const RF_FLAG_HANDOFF = 16;

export interface RfChannel {
	channel: number;
	/** Peak ambient RSSI magnitude in dBm; 0 = never sampled. */
	ambientRssi: number;
	/** Journal designation index into RF_DESIG. */
	designation: number;
	worstPct: number;
	meanPct: number;
	confidence: number;
	trials: number;
	penalty: number;
	recentOrder: number;
}

export interface RfStatus {
	version: number;
	flags: number;
	current: number;
	target: number;
	startup: number;
	channelCount: number;
	journalWrites: number;
	ambientGeneration: number;
	journalSequence: number;
	channels: RfChannel[];
	hop: { phase: number; elapsed: number; oldChannel: number };
	builder: {
		phase: number;
		index: number;
		channel: number;
		progress: number;
		mask: number;
		best: number;
		failure: number;
	};
	surveyChannel: number;
	auto: { waitReason: number; neutralMs: number; cooldown: number; failedTarget: number };
	surveyDiag: { retry: number; failure: number; failureChannel: number };
}

const u16 = (p: Uint8Array, o: number) => p[o] | (p[o + 1] << 8);

/** u32 LE, wrapped -- used for the journal sequence, which is only compared/diffed. */
const u32 = (p: Uint8Array, o: number) => (p[o] | (p[o + 1] << 8) | (p[o + 2] << 16) | (p[o + 3] << 24)) >>> 0;

/** Full-width handoff elapsed: two u32 halves, kept as a Number (ms, max ~136 years). */
function u64ms(p: Uint8Array, o: number): number {
	const lo = u32(p, o);
	const hi = u32(p, o + 4);
	return hi * 4294967296 + lo;
}

export function parseRfStatus(p: Uint8Array | null): RfStatus | null {
	if (!p || p.length < RF_STATUS_MIN || p[0] !== 1) return null;
	const count = p[5];
	const channels: RfChannel[] = [];
	for (let i = 0; i < count; i++) {
		const q = 13 + i * 9;
		if (q + 9 > p.length) break;
		channels.push({
			channel: p[q],
			ambientRssi: p[q + 1],
			designation: p[q + 2],
			worstPct: p[q + 3],
			meanPct: p[q + 4],
			confidence: p[q + 5],
			trials: p[q + 6],
			penalty: p[q + 7],
			recentOrder: p[q + 8],
		});
	}
	const tail = 13 + count * 9;
	// Guarded single-byte read; every trailer is append-only, so a shorter
	// frame just yields zeros instead of undefined.
	const at = (o: number) => (o >= 0 && o < p.length ? p[o] : 0);
	// The full-width elapsed rides last; the 16-bit one saturates at 65535, so
	// prefer it whenever the frame carries the 8-byte trailer.
	const elapsed = p.length >= tail + 28 ? u64ms(p, tail + 20) : at(tail + 1) | (at(tail + 2) << 8);
	return {
		version: p[0],
		flags: p[1],
		current: p[2],
		target: p[3],
		startup: p[4],
		channelCount: count,
		journalWrites: p[6],
		ambientGeneration: u16(p, 7),
		journalSequence: u32(p, 9),
		channels,
		hop: {
			phase: at(tail),
			elapsed,
			oldChannel: at(tail + 3),
		},
		builder: {
			phase: at(tail + 4),
			index: at(tail + 5),
			channel: at(tail + 6),
			progress: at(tail + 7),
			mask: at(tail + 8),
			best: at(tail + 9),
			failure: at(tail + 10),
		},
		surveyChannel: at(tail + 11),
		auto: {
			waitReason: at(tail + 12),
			neutralMs: u16(p, tail + 13),
			cooldown: at(tail + 15),
			failedTarget: at(tail + 16),
		},
		surveyDiag: {
			retry: at(tail + 17),
			failure: at(tail + 18),
			failureChannel: at(tail + 19),
		},
	};
}

// ---- labels and derived text ----

export const RF_DESIG = ['unexplored', 'good', 'poor', 'mixed'] as const;

export function rfChLabel(ch: number): string {
	return ch ? `Ch ${ch} · ${2400 + ch} MHz` : '—';
}

export function rfElapsedLabel(ms: number): string {
	if (ms < 1000) return `${ms} ms`;
	const s = Math.floor(ms / 1000);
	if (s < 60) return `${(ms / 1000).toFixed(1)} s`;
	const m = Math.floor(s / 60);
	if (m < 60) return `${m}m ${String(s % 60).padStart(2, '0')}s`;
	const h = Math.floor(m / 60);
	if (h < 24) return `${h}h ${String(m % 60).padStart(2, '0')}m`;
	const d = Math.floor(h / 24);
	return `${d}d ${String(h % 24).padStart(2, '0')}h`;
}

const HOP_PHASES = [
	'Idle',
	'Waiting for neutral',
	'Authorizing',
	'Switching',
	'Acquiring',
	'Reconciling',
	'Rolling back',
	'Reacquiring',
] as const;

export const BUILDER_FAILURES = [
	'',
	'no live controller',
	'RF workflow busy',
	'journal storage full',
	'no valid channel',
	'final hop failed',
	'journal save failed',
	'journal write could not be completed',
	'could not read controller idle timeout',
	'startup save failed',
	'ambient survey failed',
] as const;

const SURVEY_FAILURES = ['', 'sample timeout', 'incomplete scan'] as const;

/** The handoff status line: phase text, wait-reason detail, channel, elapsed. */
export function hopStatusText(s: RfStatus): string {
	const { phase, elapsed, oldChannel } = s.hop;
	const { waitReason, neutralMs, cooldown, failedTarget } = s.auto;
	const target = s.target;
	let text: string = HOP_PHASES[phase] ?? `Phase ${phase}`;
	if (phase === 1) {
		if (waitReason === 1) text = 'Starting hop · awaiting fresh controller reports';
		else if (waitReason === 2) text = 'Input detected · waiting for neutral';
		else if (waitReason === 3) text = `Neutral · ${Math.min(neutralMs, 250)}/250 ms`;
	}
	if (phase === 2 || phase === 3 || phase === 4) text += target ? ` Ch ${target}` : '';
	else if (phase >= 5) text += oldChannel ? ` Ch ${oldChannel}` : '';
	if (phase) text += ` · ${rfElapsedLabel(elapsed)}`;
	else if (cooldown) text = `Recovery cooldown · ${cooldown}s${failedTarget ? ` · Ch ${failedTarget} excluded` : ''}`;
	return text;
}

/** The journal-builder status line, phase by phase. */
export function builderStatusText(s: RfStatus): string {
	const b = s.builder;
	const n = Math.min(b.index + 1, s.channelCount);
	switch (b.phase) {
		case 0:
			return 'Idle';
		case 1:
			return 'Preparing controllers / ambient survey';
		case 2:
			return `Testing ${n}/${s.channelCount} · hopping to Ch ${b.channel}`;
		case 3:
			return `Testing ${n}/${s.channelCount} · settling Ch ${b.channel}`;
		case 4:
			return `Testing ${n}/${s.channelCount} · Ch ${b.channel} · ${b.progress}/60 s`;
		case 5:
			return `Testing ${n}/${s.channelCount} · between channels`;
		case 6:
			return 'Selecting best channel';
		case 7:
			return `Final hop · Ch ${b.best || b.channel}`;
		case 8:
			return `Saving journal${b.best ? ` · Ch ${b.best}` : ''}`;
		case 9:
			return `Paused · waiting for controller cohort 0x${b.mask.toString(16).toUpperCase()}`;
		case 10:
			return `Complete${b.best ? ` · Ch ${b.best} selected` : ''}`;
		case 11:
			return 'Canceled';
		case 12:
			return `Failed · ${BUILDER_FAILURES[b.failure] ?? `code ${b.failure}`}`;
		default:
			return `Phase ${b.phase}`;
	}
}

/** Builder phases 1-9 are "a build is running" (9 = paused for a cohort). */
export function builderActive(s: RfStatus): boolean {
	return s.builder.phase >= 1 && s.builder.phase <= 9;
}

/** The ambient-survey state line, including retry and failure detail. */
export function surveyStateText(s: RfStatus): string {
	const running = !!(s.flags & RF_FLAG_RUNNING);
	const pending = !!(s.flags & RF_FLAG_PENDING);
	const ambient = !!(s.flags & RF_FLAG_AMBIENT);
	const { retry, failure, failureChannel } = s.surveyDiag;
	if (running) {
		if (retry && s.surveyChannel) return `retrying Ch ${s.surveyChannel} · ${retry}/5`;
		return s.surveyChannel ? `surveying Ch ${s.surveyChannel}` : 'surveying';
	}
	if (pending) return s.flags & RF_FLAG_HANDOFF ? 'queued for handoff' : 'starting survey';
	if (failure)
		return `failed${failureChannel ? ` · Ch ${failureChannel}` : ''} · ${SURVEY_FAILURES[failure] ?? `code ${failure}`}`;
	return ambient ? `cached #${s.ambientGeneration}` : 'not sampled';
}

/**
 * Whether an explicit Builder request may preempt the live handoff. Waiting
 * for neutral (phase 1) is the automatic, pre-E4 admission phase and firmware
 * can safely yield it; every other live handoff phase is non-preemptible.
 */
export function builderWorkflowBlocked(s: RfStatus | null, hopPending: boolean): boolean {
	if (!s) return false;
	const handoffActive = !!(s.flags & RF_FLAG_HANDOFF);
	return (handoffActive || hopPending) && !(handoffActive && s.hop.phase === 1);
}

/** Hop uses the production neutral-gated path, so any live handoff wins. */
export function hopWorkflowBlocked(s: RfStatus | null): boolean {
	return !!(s && s.flags & RF_FLAG_HANDOFF);
}
