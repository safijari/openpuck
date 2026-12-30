// SeriousPuck XS settings, bridge state and the gyro tester. Each exchange
// takes the endpoint the way the RF card does: busy.xs suspends the status
// poll, which is then let settle before the request goes out, so the 0xAE
// reply is never swallowed by a concurrent blob read.

import { device } from '$lib/state/device.svelte';
import { logs } from '$lib/state/log.svelte';
import {
	GyroSim,
	MARK_XS,
	XS_CMD,
	XS_OP,
	XS_RESTORE_DEFAULTS,
	XS_SELECT_PROFILE,
	XS_VERSION,
	gyroConfig,
	parseXsReply,
	type XsGyroConfig,
	type XsReply,
} from '$lib/protocol/xs';

const sleep = (ms: number) => new Promise((r) => setTimeout(r, ms));

export type XsGroup = 'buttons' | 'pads' | 'sticks' | 'gyro' | 'behaviour' | 'bridge' | 'firmware';

class XsState {
	reply = $state<XsReply | null>(null);
	/** Local copy of the settings, edited live by the sliders before they are saved. */
	values = $state<number[] | null>(null);
	busy = $state(false);

	/** The settings group a phone shows; wider screens show them all. */
	group = $state<XsGroup>('buttons');

	testing = $state(false);
	/** Bumped on every tester sample so the canvases redraw. */
	tick = $state(0);
	readonly sim = new GyroSim();

	private lastLoad = 0;
	private versionWarned = false;

	get capable() {
		return device.connected && !device.isDongle && !!device.caps?.xs;
	}

	get gyro(): XsGyroConfig | null {
		return this.values ? gyroConfig(this.values) : null;
	}

	private apply(p: Uint8Array | null) {
		const r = parseXsReply(p);
		if (!r) return;
		this.reply = r;
		if (r.values) {
			// Keep the slider being dragged; everything else follows the puck.
			this.values = r.values;
			this.versionWarned = false;
		} else {
			this.values = null;
			if (!this.versionWarned)
				logs.warn(`SeriousPuck XS settings v${r.version} on the puck, this panel edits v${XS_VERSION}: update the nRF`);
			this.versionWarned = true;
		}
		if (this.testing && r.gyro && this.values && this.sim.push(r.gyro, gyroConfig(this.values))) this.tick++;
	}

	/** Shows a canned reply; edits then change only the local copy. */
	loadFixture(reply: Uint8Array) {
		this.apply(reply);
	}

	private demoSet(field: number, value: number) {
		if (field === XS_SELECT_PROFILE && this.reply?.profile) this.reply.profile.active = value;
		else if (this.values && field < this.values.length) this.values[field] = value;
	}

	private async exchange(bytes: number[]) {
		if (!this.capable) return;
		if (device.demo) {
			if (bytes[0] === XS_OP.set) this.demoSet(bytes[1], bytes[2]);
			return;
		}
		for (let i = 0; i < 100 && (this.busy || device.anyBusy) && device.connected; i++) await sleep(10);
		if (this.busy || device.anyBusy) return;
		this.busy = true;
		device.busy.xs = true;
		try {
			await device.waitPollIdle();
			if (!device.connected) return;
			await device.transportRef.send(bytes);
			this.apply(await device.transportRef.readFrame(MARK_XS, 2, 256));
		} catch (e) {
			logs.error(`XS err: ${(e as Error).message}`);
		} finally {
			device.busy.xs = false;
			this.busy = false;
		}
	}

	/**
	 * Refresh; with hello, ask the bridge for a fresh HostStatus first. The puck
	 * refuses bridge commands over Bluetooth and would never answer; the bridge
	 * reports once a second by itself, which is what the page shows then.
	 */
	async load(hello = false) {
		this.lastLoad = Date.now();
		if (hello && !device.overBle) {
			await this.exchange([XS_OP.command, XS_CMD.hello]);
			await sleep(150);
		}
		await this.exchange([XS_OP.read]);
	}

	/** Periodic refresh while the page is open (the bridge state changes on its own). */
	maybeRefresh() {
		if (!this.testing && Date.now() - this.lastLoad > 3000) void this.load(true);
	}

	/** Live preview while a slider moves; nothing is sent until set(). */
	preview(field: number, value: number) {
		if (this.values) this.values[field] = value;
	}

	set(field: number, value: number) {
		if (!this.values) return;
		return this.exchange([XS_OP.set, field, value]);
	}

	restoreDefaults() {
		return this.exchange([XS_OP.set, XS_RESTORE_DEFAULTS, 0]);
	}

	selectProfile(profile: number) {
		return this.exchange([XS_OP.set, XS_SELECT_PROFILE, profile]);
	}

	command(cmd: number) {
		if (device.overBle) return;
		return this.exchange([XS_OP.command, cmd]);
	}

	async startTest() {
		if (this.testing || !this.capable) return;
		this.sim.reset();
		this.testing = true;
		while (this.testing && this.capable) {
			await this.exchange([XS_OP.read]);
			await sleep(20);
		}
		this.testing = false;
	}

	stopTest() {
		this.testing = false;
	}
}

/** SeriousPuck XS (mode 15) settings and bridge, XS firmware only. */
export const xs = new XsState();
