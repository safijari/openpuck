// RF channel recovery state and workflows (#273), ported from the hand-written
// panel. The card rides the config-blob poll: every fresh blob may trigger one
// 0xAD status request (budget-gated, faster while a handoff/survey runs), and
// the explicit actions -- Survey, Build, Hop, Startup -- are field writes 97..101
// whose progress is read back from the same 0xAD frames.
//
// The interlocks matter: Hop, Survey and the Journal Builder all drive the same
// firmware RF workflow, and firing two at once corrupts the state machine. The
// rules below are the panel's, kept verbatim from the legacy implementation.

import { device } from '$lib/state/device.svelte';
import { logs } from '$lib/state/log.svelte';
import { FIELD } from '$lib/protocol/fields';
import {
	MARK_RF,
	RF_STATUS_MIN,
	builderActive as builderPhaseActive,
	builderWorkflowBlocked as wbBlocked,
	hopWorkflowBlocked as hopBlocked,
	parseRfStatus,
	type RfStatus,
} from '$lib/protocol/rf';

const sleep = (ms: number) => new Promise((r) => setTimeout(r, ms));

class RfState {
	status = $state<RfStatus | null>(null);
	busy = $state(false);
	/** Local latch: a Hop request is in flight even before firmware agrees. */
	hopPending = $state(false);
	/** Channel a Hop was requested for, for the status line; 0 = none. */
	hopTarget = $state(0);
	/** Outcome line for the last Hop (Complete / Rolled back / not started...). */
	hopNote = $state('');
	/** Manual override line for the survey state (errors, "not started"...). */
	surveyNote = $state('');
	/** A survey was requested and we are waiting for its terminal state. */
	surveyLockActive = $state(false);
	/** Guards against starting a second survey workflow. */
	surveyWatchActive = $state(false);
	/** Builder Start pressed; latched until firmware reports a phase or failure. */
	builderStartPending = $state(false);

	private lastRefresh = 0;
	private surveyGeneration = 0;
	private surveyLockGeneration = 0;
	private attached = false;

	get surveyRunning() {
		return !!((this.status?.flags ?? 0) & 1);
	}

	get surveyPending() {
		return !!((this.status?.flags ?? 0) & 2);
	}

	get handoffActive() {
		return !!((this.status?.flags ?? 0) & 16);
	}

	get builderActive() {
		return !!this.status && builderPhaseActive(this.status);
	}

	get builderSaving() {
		return this.status?.builder.phase === 8;
	}

	/** Button interlocks, as booleans the UI can bind directly. */
	get canSurvey() {
		return !this.surveyWatchActive && !this.surveyLockActive && !this.builderActive && !this.busy;
	}

	get canBuilder() {
		return (
			!this.surveyLockActive &&
			!this.builderSaving &&
			!this.builderStartPending &&
			(this.builderActive || !wbBlocked(this.status, this.hopPending)) &&
			!this.busy
		);
	}

	/** Whether a given channel's Hop/Startup buttons should be inert. */
	hopDisabledFor(ch: number): boolean {
		return (
			ch === this.status?.current ||
			this.surveyLockActive ||
			this.hopPending ||
			this.builderActive ||
			hopBlocked(this.status) ||
			this.busy
		);
	}

	startupDisabledFor(ch: number): boolean {
		return this.surveyLockActive || ch === this.status?.startup || this.busy;
	}

	/** Hook the status-blob poll once from the app bootstrap. */
	attach() {
		if (this.attached) return;
		this.attached = true;
		device.onStatus = (s) => {
			if (!s.caps.rf || device.busy.rf || this.busy || device.isDongle) return;
			// While a workflow runs the card needs faster feedback; otherwise a
			// slow trickle keeps the table honest without stealing endpoint time.
			const budget =
				this.handoffActive || this.hopPending || this.surveyRunning || this.surveyPending
					? 100
					: this.builderActive
						? 500
						: 2000;
			if (Date.now() - this.lastRefresh > budget) void this.refresh();
		};
	}

	private apply(p: Uint8Array | null) {
		const s = parseRfStatus(p);
		if (!s) return;
		this.status = s;
		this.surveyGeneration = s.ambientGeneration;
		// A survey lock is released by a terminal failure, or by the survey going
		// idle on a different generation than the one it locked on.
		if (
			this.surveyLockActive &&
			(s.surveyDiag.failure ||
				(!this.surveyRunning && !this.surveyPending && s.ambientGeneration !== this.surveyLockGeneration))
		) {
			this.surveyLockActive = false;
		}
		if (this.hopPending && s.flags & 16) this.hopSawHandoff = true;
		if (this.hopPending && !this.hopRequestedCh && !(s.flags & 16)) this.hopPending = false;
		if (this.builderStartPending && s.builder.phase !== 0) this.builderStartPending = false;
	}

	private hopSawHandoff = false;
	private hopRequestedCh = 0;

	/** One status refresh: field 97 (+1), read the 0xAD reply. */
	async refresh(survey = false) {
		if (!device.connected || device.isDongle || !device.status?.caps.rf || this.busy) return;
		this.busy = true;
		device.busy.rf = true;
		try {
			await device.waitPollIdle();
			await device.transportRef.send([0x02, survey ? FIELD.rf.survey : FIELD.rf.status, 1]);
			this.apply(await device.transportRef.readFrame(MARK_RF, RF_STATUS_MIN, 256));
			this.lastRefresh = Date.now();
		} catch (e) {
			logs.error(`RF status err: ${(e as Error).message}`);
		} finally {
			device.busy.rf = false;
			this.busy = false;
		}
	}

	/** Wait for another busy path to release the endpoint before acting. */
	private async waitIdle(): Promise<boolean> {
		for (let i = 0; i < 100 && this.busy && device.connected; i++) await sleep(50);
		return device.connected && !this.busy;
	}

	/**
	 * Hop to a channel: field 99, then poll the status until the handoff is
	 * terminal (current == ch), it rolled back, or ~2 min pass without one.
	 */
	async hop(ch: number) {
		if (!device.connected || device.isDongle || !device.status?.caps.rf) return;
		if (this.surveyLockActive || this.hopPending || this.builderActive || hopBlocked(this.status)) return;
		this.hopPending = true;
		this.hopRequestedCh = ch;
		this.hopSawHandoff = false;
		this.hopTarget = ch;
		this.hopNote = `Requesting Ch ${ch}`;
		if (!(await this.waitIdle())) {
			this.hopNote = `Hop not started · Ch ${ch}`;
			this.hopRequestedCh = 0;
			this.hopPending = false;
			return;
		}
		this.busy = true;
		device.busy.rf = true;
		let terminal = false;
		let sawStatus = false;
		try {
			await device.waitPollIdle();
			if (!device.connected) return;
			await device.transportRef.send([0x02, FIELD.rf.hop, ch]);
			let p = await device.transportRef.readFrame(MARK_RF, RF_STATUS_MIN, 256);
			for (let i = 0; i < 1200 && device.connected; i++) {
				if (p) {
					sawStatus = true;
					this.apply(p);
					const active = !!(p[1] & 16);
					const current = p[2];
					if (active) this.hopSawHandoff = true;
					if (!active && current === ch) {
						this.hopNote = `Complete · Ch ${ch}`;
						terminal = true;
						break;
					}
					if (!active && this.hopSawHandoff) {
						this.hopNote = `Rolled back · Ch ${current}`;
						terminal = true;
						break;
					}
					if (!active && !this.hopSawHandoff && i >= 6) {
						this.hopNote = `Hop not started · stayed Ch ${current}`;
						terminal = true;
						break;
					}
				}
				await sleep(100);
				await device.transportRef.send([0x02, FIELD.rf.status, 1]);
				p = await device.transportRef.readFrame(MARK_RF, RF_STATUS_MIN, 256);
			}
			if (!terminal && device.connected) {
				this.hopNote = sawStatus ? `Handoff still pending · Ch ${ch}` : 'Hop status unavailable';
			}
			if (sawStatus) this.lastRefresh = Date.now();
		} catch (e) {
			this.hopNote = `Hop error · Ch ${ch}`;
			logs.error(`RF hop err: ${(e as Error).message}`);
		} finally {
			device.busy.rf = false;
			this.busy = false;
			this.hopPending = false;
			this.hopRequestedCh = 0;
			this.hopTarget = 0;
		}
	}

	/** Save a channel as the boot-startup channel (field 100). Does not mark it good. */
	async startup(ch: number) {
		if (!device.connected || device.isDongle || !device.status?.caps.rf) return;
		if (this.surveyLockActive) return;
		if (!(await this.waitIdle())) return;
		this.busy = true;
		device.busy.rf = true;
		try {
			await device.waitPollIdle();
			if (!device.connected) return;
			await device.transportRef.send([0x02, FIELD.rf.bootChannel, ch]);
			this.apply(await device.transportRef.readFrame(MARK_RF, RF_STATUS_MIN, 256));
			this.lastRefresh = Date.now();
		} catch (e) {
			logs.error(`RF startup err: ${(e as Error).message}`);
		} finally {
			device.busy.rf = false;
			this.busy = false;
		}
	}

	/**
	 * Journal Builder: start (field 101 = 1) with a latched Start button until
	 * firmware positively reports a phase or a terminal failure -- that closes
	 * the duplicate-Start window while the first status is still propagating.
	 * The UI confirms before calling; cancel passes false.
	 */
	async builder(start: boolean) {
		if (!device.connected || device.isDongle || !device.status?.caps.rf) return;
		if (this.surveyLockActive || this.builderSaving || this.builderStartPending) return;
		if (!start && this.builderActive) {
			if (!(await this.waitIdle())) return;
			this.busy = true;
			device.busy.rf = true;
			try {
				await device.waitPollIdle();
				if (!device.connected) return;
				await device.transportRef.send([0x02, FIELD.rf.builder, 0]);
				this.apply(await device.transportRef.readFrame(MARK_RF, RF_STATUS_MIN, 256));
				this.lastRefresh = Date.now();
			} catch (e) {
				logs.error(`RF journal builder cancel err: ${(e as Error).message}`);
			} finally {
				device.busy.rf = false;
				this.busy = false;
			}
			return;
		}
		if (!start) return;
		this.builderStartPending = true;
		this.surveyNote = '';
		if (!(await this.waitIdle())) {
			this.builderStartPending = false;
			return;
		}
		this.busy = true;
		device.busy.rf = true;
		let sawStatus = false;
		try {
			await device.waitPollIdle();
			if (!device.connected) return;
			await device.transportRef.send([0x02, FIELD.rf.builder, 1]);
			for (let i = 0; i < 20 && device.connected && this.builderStartPending; i++) {
				const p = await device.transportRef.readFrame(MARK_RF, RF_STATUS_MIN, 256);
				if (p) {
					sawStatus = true;
					this.apply(p);
				}
				if (!this.builderStartPending) break;
				await sleep(100);
				await device.transportRef.send([0x02, FIELD.rf.status, 1]);
			}
			if (this.builderStartPending) {
				this.builderStartPending = false;
				sawStatus
					? logs.info('Start outcome unknown · waiting for RF status')
					: logs.error('RF builder: Start status unavailable');
			}
			if (sawStatus) this.lastRefresh = Date.now();
		} catch (e) {
			this.builderStartPending = false;
			logs.error(`RF journal builder err: ${(e as Error).message}`);
		} finally {
			device.busy.rf = false;
			this.busy = false;
		}
	}

	/**
	 * Ambient survey (field 98): poll faster than the scanner's 100 ms step so
	 * per-channel progress and retries stay visible, until a generation change,
	 * a reported failure, or ~20 s of nothing.
	 */
	async survey() {
		if (!device.connected || device.isDongle || !device.status?.caps.rf) return;
		if (this.surveyWatchActive || this.surveyLockActive) return;
		this.surveyLockGeneration = this.surveyGeneration;
		this.surveyLockActive = true;
		this.surveyWatchActive = true;
		this.surveyNote = 'requesting…';
		if (!(await this.waitIdle())) {
			this.surveyWatchActive = false;
			this.surveyLockActive = false;
			return;
		}
		this.busy = true;
		device.busy.rf = true;
		const startGeneration = this.surveyLockGeneration;
		let sawSurvey = false;
		let sawStatus = false;
		let terminal = false;
		try {
			await device.waitPollIdle();
			if (!device.connected) return;
			await device.transportRef.send([0x02, FIELD.rf.survey, 1]);
			for (let i = 0; i < 400 && device.connected; i++) {
				const p = await device.transportRef.readFrame(MARK_RF, RF_STATUS_MIN, 256);
				if (p) {
					sawStatus = true;
					const running = !!(p[1] & 1);
					const pending = !!(p[1] & 2);
					const generation = p[7] | (p[8] << 8);
					this.apply(p);
					if (running || pending) sawSurvey = true;
					if (this.status?.surveyDiag.failure) {
						terminal = true;
						break;
					}
					if (!running && !pending && generation !== startGeneration) {
						terminal = true;
						break;
					}
					if (!running && !pending && !sawSurvey && i >= 2) {
						this.surveyLockActive = false;
						this.surveyNote = 'Survey not started · RF workflow busy';
						terminal = true;
						break;
					}
				}
				await sleep(50);
				await device.transportRef.send([0x02, FIELD.rf.status, 1]);
			}
			if (!terminal) {
				if (this.surveyRunning || this.surveyPending) {
					this.surveyNote = this.surveyRunning ? 'Survey still active' : 'Survey queued';
				} else if (!sawStatus) {
					this.surveyLockActive = false;
					this.surveyNote = 'Survey status unavailable';
				}
			}
			if (sawStatus) this.lastRefresh = Date.now();
		} catch (e) {
			this.surveyLockActive = false;
			this.surveyNote = 'Survey error';
			logs.error(`RF survey err: ${(e as Error).message}`);
		} finally {
			device.busy.rf = false;
			this.busy = false;
			this.surveyWatchActive = false;
		}
	}
}

/** RF recovery card state: status frame cache plus the four workflows. */
export const rf = new RfState();
