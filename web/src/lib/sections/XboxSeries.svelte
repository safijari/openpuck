<script lang="ts">
	import { onDestroy } from 'svelte';
	import { device } from '$lib/state/device.svelte';
	import { xs } from '$lib/state/xs.svelte';
	import { XS_ACTIONS, XS_CMD, XS_FIELD, XS_GYRO_AXES, XS_GYRO_MODES, shapeGyro } from '$lib/protocol/xs';
	import Panel from '$lib/components/Panel.svelte';
	import Stat from '$lib/components/Stat.svelte';
	import Toggle from '$lib/components/Toggle.svelte';
	import InfoPopover from '$lib/components/InfoPopover.svelte';
	import ConfirmDialog, { type ConfirmSpec } from '$lib/components/ConfirmDialog.svelte';

	let confirming = $state<ConfirmSpec | null>(null);

	const r = $derived(xs.reply);
	const v = $derived(xs.values);
	const g = $derived(xs.gyro);
	const hex = (x: number) => x.toString(16).padStart(4, '0');

	const bridgeText = $derived.by(() => {
		if (!r) return null;
		if (!r.bridgeAlive) return 'no answer';
		const rev = r.linkRevision;
		if (rev && rev.bridge !== rev.nrf)
			return `update the ${rev.bridge < rev.nrf ? 'RP2040' : 'nRF'} (link rev ${rev.bridge} vs ${rev.nrf})`;
		return 'connected';
	});
	const padText = $derived(
		!r || !r.bridgeAlive
			? null
			: r.padMounted
				? `${hex(r.padVid)}:${hex(r.padPid)} ${r.padReady ? 'ready' : 'starting'}`
				: 'none',
	);

	const SLIDERS = [
		{
			f: XS_FIELD.gyroSensitivity,
			label: 'Sensitivity',
			min: 1,
			max: 100,
			fmt: (x: number) => `${Math.round(3600 / x)}°/s`,
		},
		{ f: XS_FIELD.gyroCurve, label: 'Curve', min: 20, max: 200, fmt: (x: number) => `${x}%` },
		{ f: XS_FIELD.gyroDeadzone, label: 'Dead-zone offset', min: 0, max: 60, fmt: (x: number) => `${x}%` },
		{ f: XS_FIELD.gyroSmoothing, label: 'Smoothing', min: 0, max: 100, fmt: (x: number) => `${x}%` },
	];
	const PADDLES = [
		{ f: XS_FIELD.paddleL4, label: 'Paddle L4' },
		{ f: XS_FIELD.paddleL5, label: 'Paddle L5' },
		{ f: XS_FIELD.paddleR4, label: 'Paddle R4' },
		{ f: XS_FIELD.paddleR5, label: 'Paddle R5' },
	];

	function setBit(field: number, bit: number, on: boolean) {
		if (!v) return;
		void xs.set(field, on ? v[field] | bit : v[field] & ~bit);
	}

	// Refresh on open, then keep the bridge state fresh while the page shows.
	$effect(() => {
		if (!xs.capable) return;
		void xs.load(true);
		const id = setInterval(() => xs.maybeRefresh(), 1000);
		return () => clearInterval(id);
	});
	onDestroy(() => xs.stopTest());

	// ---- gyro tester drawing ----
	let lookSpeed = $state(240);
	let stickCv = $state<HTMLCanvasElement>();
	let curveCv = $state<HTMLCanvasElement>();
	let camCv = $state<HTMLCanvasElement>();
	let yaw = 0;
	let pitch = 0;
	let lastFrame = 0;
	let raf = 0;

	function css(name: string, fallback: string) {
		const val = getComputedStyle(document.documentElement).getPropertyValue(name).trim();
		return val || fallback;
	}

	function draw(now: number) {
		raf = requestAnimationFrame(draw);
		if (!g || !stickCv || !curveCv || !camCv) return;
		const dt = lastFrame ? Math.min(0.1, (now - lastFrame) / 1000) : 0;
		lastFrame = now;
		const sim = xs.sim;
		const mag = Math.min(1, Math.hypot(sim.rx, sim.ry));
		yaw = (yaw + sim.rx * lookSpeed * dt) % 360;
		pitch = Math.max(-60, Math.min(60, pitch + sim.ry * lookSpeed * dt));
		const acc = css('--color-primary-500', '#5bd6a0');
		const warn = css('--color-warning-500', '#e3b341');
		const bad = css('--color-error-500', '#d65b6e');
		const mut = '#8a93a6';
		const grid = 'rgba(138,147,166,0.25)';

		{
			const c = stickCv.getContext('2d')!;
			const W = stickCv.width,
				H = stickCv.height,
				R = 70,
				cx = W / 2,
				cy = H / 2;
			c.clearRect(0, 0, W, H);
			c.strokeStyle = mut;
			c.beginPath();
			c.arc(cx, cy, R, 0, Math.PI * 2);
			c.stroke();
			c.setLineDash([3, 3]);
			c.beginPath();
			c.arc(cx, cy, R * g.deadzone, 0, Math.PI * 2);
			c.stroke();
			c.setLineDash([]);
			c.strokeStyle = grid;
			c.beginPath();
			c.moveTo(cx - R, cy);
			c.lineTo(cx + R, cy);
			c.moveTo(cx, cy - R);
			c.lineTo(cx, cy + R);
			c.stroke();
			c.fillStyle = sim.active ? acc : mut;
			c.beginPath();
			c.arc(cx + sim.rx * R, cy - sim.ry * R, 7, 0, Math.PI * 2);
			c.fill();
		}
		{
			const c = curveCv.getContext('2d')!;
			const W = curveCv.width,
				H = curveCv.height,
				L = 30,
				B = H - 22,
				T = 10,
				Rr = W - 10;
			const maxDps = Math.max(60, Math.ceil((g.fullScaleDps * 1.2) / 60) * 60);
			c.clearRect(0, 0, W, H);
			c.strokeStyle = mut;
			c.beginPath();
			c.moveTo(L, T);
			c.lineTo(L, B);
			c.lineTo(Rr, B);
			c.stroke();
			c.strokeStyle = acc;
			c.beginPath();
			for (let i = 0; i <= 100; i++) {
				const val = i ? shapeGyro((maxDps * i) / 100, g) : 0;
				const X = L + ((Rr - L) * i) / 100,
					Y = B - (B - T) * val;
				if (i) c.lineTo(X, Y);
				else c.moveTo(X, Y);
			}
			c.stroke();
			c.fillStyle = sim.active ? warn : mut;
			c.beginPath();
			c.arc(L + (Rr - L) * Math.min(1, sim.speed / maxDps), B - (B - T) * mag, 5, 0, Math.PI * 2);
			c.fill();
			c.fillStyle = mut;
			c.font = '11px system-ui';
			c.fillText('100%', 2, T + 4);
			c.fillText(`${maxDps}°/s`, Rr - 44, B + 15);
			c.fillText('rotation →', L + 4, B + 15);
		}
		{
			const c = camCv.getContext('2d')!;
			const W = camCv.width,
				H = camCv.height,
				PPD = 4;
			c.clearRect(0, 0, W, H);
			c.strokeStyle = grid;
			c.fillStyle = mut;
			c.font = '10px system-ui';
			const left = yaw - W / 2 / PPD;
			for (let d = Math.ceil(left / 15) * 15; d < left + W / PPD; d += 15) {
				const X = (d - left) * PPD;
				c.beginPath();
				c.moveTo(X, 0);
				c.lineTo(X, H);
				c.stroke();
				if (d % 45 === 0) c.fillText(`${(((d % 360) + 360) % 360).toFixed(0)}°`, X + 2, H - 4);
			}
			const top = pitch + H / 2 / PPD;
			for (let d = Math.floor(top / 15) * 15; d > top - H / PPD; d -= 15) {
				const Y = (top - d) * PPD;
				c.beginPath();
				c.moveTo(0, Y);
				c.lineTo(W, Y);
				c.stroke();
			}
			c.strokeStyle = bad;
			c.beginPath();
			c.moveTo(W / 2 - 10, H / 2);
			c.lineTo(W / 2 + 10, H / 2);
			c.moveTo(W / 2, H / 2 - 10);
			c.lineTo(W / 2, H / 2 + 10);
			c.stroke();
		}
	}

	$effect(() => {
		if (!xs.testing) return;
		yaw = pitch = lastFrame = 0;
		raf = requestAnimationFrame(draw);
		return () => cancelAnimationFrame(raf);
	});

	const testLine = $derived.by(() => {
		void xs.tick;
		if (!xs.testing) return 'Stopped.';
		if (!g) return 'Settings unavailable.';
		if (!xs.sim.calibrated) return 'Calibrating — lay the controller still…';
		const gate = ['gyro is Off in the settings', 'always on', 'hold a thumb on the right pad', 'hold LT'][g.mode] ?? '';
		const mag = Math.min(1, Math.hypot(xs.sim.rx, xs.sim.ry));
		return `${xs.sim.active ? 'ACTIVE' : `inactive (${gate})`} · rotation ${xs.sim.speed.toFixed(0)}°/s · stick ${(mag * 100).toFixed(0)}% · full stick at ${g.fullScaleDps.toFixed(0)}°/s`;
	});
</script>

{#if !xs.capable}
	<p class="text-app-muted p-6 text-sm">
		{device.overBle
			? 'SeriousPuck XS settings need a USB connection.'
			: 'This puck is not running the SeriousPuck XS firmware.'}
	</p>
{:else}
	<div class="grid gap-4 autofit-[380px]">
		<Panel title="Bridge">
			{#snippet info()}
				<InfoPopover title="SeriousPuck XS bridge">
					Settings of mode 15. The panel can't reach the puck while it is in that mode, so edit them here in Steam mode;
					they are saved on the puck and applied the next time it enters Xbox Series mode.
				</InfoPopover>
			{/snippet}
			{#snippet actions()}
				<button type="button" class="btn preset-tonal-surface btn-sm" disabled={xs.busy} onclick={() => xs.load(true)}>
					Refresh
				</button>
			{/snippet}
			<div class="grid grid-cols-2 gap-2 sm:grid-cols-3">
				<Stat label="RP2040 bridge" value={bridgeText} tone={!r ? 'none' : r.bridgeAlive ? 'up' : 'down'} />
				<Stat label="Xbox controller" value={padText} />
				<Stat label="UART bad / lost" value={r?.uart ? `${r.badFrames} / ${r.uart.lost}` : r?.badFrames} />
			</div>
			{#if r?.uart}
				<p class="text-app-muted mt-3 text-xs tabular-nums">
					{#if r.probe}Wire test: {r.probe} ·{/if}
					{r.uart.rxBytes} bytes received · {r.uart.lineErrors} line errors{r.uart.errorNames.length
						? ` (${r.uart.errorNames.join(', ')})`
						: ''} · {r.uart.decoderBad} bad frames · {r.uart.ringOverruns} ring overruns
				</p>
			{/if}
			<div class="mt-3 flex flex-wrap gap-2">
				<button type="button" class="btn preset-tonal-surface btn-sm" onclick={() => xs.command(XS_CMD.restartPad)}>
					Restart controller
				</button>
				<button type="button" class="btn preset-tonal-surface btn-sm" onclick={() => xs.command(XS_CMD.probe)}>
					Test RX wire
				</button>
				<button
					type="button"
					class="btn preset-tonal-warning btn-sm"
					onclick={() =>
						(confirming = {
							title: 'RP2040 → bootloader',
							body: [
								'Reboots the bridge into its USB drive (RPI-RP2) so a new seriouspuck-rp2040-bridge.uf2 can be copied onto it.',
								"Unplug the nRF52840 and plug the RP2040's USB-C into the PC first: the two USB ports must not be powered at the same time.",
							],
							confirmLabel: 'Reboot bridge',
							onConfirm: () => xs.command(XS_CMD.bootsel),
						})}
				>
					RP2040 → bootloader
				</button>
			</div>
		</Panel>

		<Panel title="Gyro → right stick" disabled={!v}>
			{#if v}
				<label class="mb-3 block">
					<div class="mb-1 text-sm">Active</div>
					<select
						class="select"
						value={v[XS_FIELD.gyroMode]}
						onchange={(e) => xs.set(XS_FIELD.gyroMode, +e.currentTarget.value)}
					>
						{#each XS_GYRO_MODES as name, i (i)}<option value={i}>{name}</option>{/each}
					</select>
				</label>
				<label class="mb-3 block">
					<div class="mb-1 text-sm">Horizontal axis</div>
					<select
						class="select"
						value={v[XS_FIELD.gyroAxis]}
						onchange={(e) => xs.set(XS_FIELD.gyroAxis, +e.currentTarget.value)}
					>
						{#each XS_GYRO_AXES as name, i (i)}<option value={i}>{name}</option>{/each}
					</select>
				</label>
				{#each SLIDERS as s (s.f)}
					<label class="mb-3 block">
						<div class="mb-1 flex items-center justify-between text-sm">
							<span>{s.label}</span>
							<span class="text-secondary-700-300 tabular-nums">{s.fmt(v[s.f])}</span>
						</div>
						<input
							type="range"
							class="w-full"
							min={s.min}
							max={s.max}
							step="1"
							value={v[s.f]}
							oninput={(e) => xs.preview(s.f, +e.currentTarget.value)}
							onchange={(e) => xs.set(s.f, +e.currentTarget.value)}
						/>
					</label>
				{/each}
				<div class="flex flex-col gap-2">
					<Toggle
						label="Invert horizontal"
						checked={!!(v[XS_FIELD.gyroInvert] & 1)}
						onChange={(on) => setBit(XS_FIELD.gyroInvert, 1, on)}
					/>
					<Toggle
						label="Invert vertical"
						checked={!!(v[XS_FIELD.gyroInvert] & 2)}
						onChange={(on) => setBit(XS_FIELD.gyroInvert, 2, on)}
					/>
				</div>
			{:else}
				<p class="text-app-muted text-sm">
					{r ? `The puck has settings table v${r.version}; update the nRF firmware.` : 'Loading…'}
				</p>
			{/if}
		</Panel>

		<Panel title="Steam Controller" disabled={!v}>
			{#if v}
				<div class="mb-3 flex flex-col gap-2">
					<Toggle
						label="Left pad as left stick"
						checked={!!(v[XS_FIELD.padSticks] & 1)}
						onChange={(on) => setBit(XS_FIELD.padSticks, 1, on)}
					/>
					<Toggle
						label="Right pad as right stick"
						checked={!!(v[XS_FIELD.padSticks] & 2)}
						onChange={(on) => setBit(XS_FIELD.padSticks, 2, on)}
					/>
					<Toggle
						label="Console rumble also on the Xbox controller"
						checked={!!(v[XS_FIELD.rumbleToPad] & 1)}
						onChange={(on) => setBit(XS_FIELD.rumbleToPad, 1, on)}
					/>
				</div>
				<div class="grid grid-cols-2 gap-3">
					{#each PADDLES as pd (pd.f)}
						<label class="block">
							<div class="mb-1 text-sm">{pd.label}</div>
							<select class="select" value={v[pd.f]} onchange={(e) => xs.set(pd.f, +e.currentTarget.value)}>
								{#each XS_ACTIONS as name, i (i)}<option value={i}>{name}</option>{/each}
							</select>
						</label>
					{/each}
				</div>
				<button
					type="button"
					class="btn preset-tonal-surface btn-sm mt-4"
					onclick={() =>
						(confirming = {
							title: 'Restore defaults',
							body: ['Every SeriousPuck XS setting goes back to its default.'],
							confirmLabel: 'Restore',
							onConfirm: () => xs.restoreDefaults(),
						})}
				>
					Restore defaults
				</button>
			{/if}
		</Panel>

		<Panel title="Gyro tester" class="col-span-full" disabled={!v || !r?.gyro}>
			{#snippet info()}
				<InfoPopover title="Gyro tester">
					Replays mode 15's gyro mapping on the live controller with the settings above (sliders apply while dragging).
					Lay the controller still for a second first so it finds its zero point. The camera view turns at Game look
					speed at full stick — set it close to your game's camera speed; it is only for this preview.
				</InfoPopover>
			{/snippet}
			{#snippet actions()}
				<button
					type="button"
					class="btn btn-sm {xs.testing ? 'preset-filled-warning-500' : 'preset-filled-primary-500'}"
					onclick={() => (xs.testing ? xs.stopTest() : xs.startTest())}
				>
					{xs.testing ? 'Stop test' : 'Start test'}
				</button>
			{/snippet}
			{#if r && !r.gyro}
				<p class="text-app-muted text-sm">This nRF firmware does not report the gyro yet; update it.</p>
			{:else}
				<label class="mb-3 flex max-w-md items-center gap-3 text-sm">
					<span class="shrink-0">Game look speed</span>
					<input type="range" class="w-full" min="60" max="540" step="10" bind:value={lookSpeed} />
					<span class="text-secondary-700-300 w-16 text-right tabular-nums">{lookSpeed}°/s</span>
				</label>
				<div class="flex flex-wrap gap-3">
					<canvas bind:this={stickCv} width="170" height="170" class="bg-app-well border-app-line rounded-base border"
					></canvas>
					<canvas bind:this={curveCv} width="240" height="170" class="bg-app-well border-app-line rounded-base border"
					></canvas>
					<canvas bind:this={camCv} width="300" height="170" class="bg-app-well border-app-line rounded-base border"
					></canvas>
				</div>
				<p class="text-app-muted mt-2 text-xs tabular-nums">{testLine}</p>
			{/if}
		</Panel>
	</div>
{/if}

<ConfirmDialog spec={confirming} onCancel={() => (confirming = null)} />
