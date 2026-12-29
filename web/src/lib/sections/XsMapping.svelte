<script lang="ts">
	import { bleCanRemember, bleSupported, device } from '$lib/state/device.svelte';
	import { xs } from '$lib/state/xs.svelte';
	import { BACK_LABELS, PAD_STICK_LABELS, PAD_STICK_OPTS } from '$lib/protocol/types';
	import {
		XS_ACTIONS,
		XS_DPAD_OPTS,
		XS_FIELD,
		XS_GYRO_AXES,
		XS_GYRO_MODES,
		XS_MOUSE_CHOICE,
		XS_OLD_ACTIONS,
		XS_OLD_GYRO_MODES,
		XS_QAM_ACTIONS,
		xsHasExtras,
		xsHasMouse,
		xsPadChoice,
		xsWithPadChoice,
	} from '$lib/protocol/xs';
	import InfoPopover from '$lib/components/InfoPopover.svelte';
	import Toggle from '$lib/components/Toggle.svelte';
	import ConfirmDialog, { type ConfirmSpec } from '$lib/components/ConfirmDialog.svelte';

	let confirming = $state<ConfirmSpec | null>(null);

	const r = $derived(xs.reply);
	const v = $derived(xs.values);
	const extras = $derived(!!v && xsHasExtras(v));
	const hasMouse = $derived(!!v && xsHasMouse(v));
	const actions = $derived(extras ? XS_ACTIONS : XS_ACTIONS.slice(0, XS_OLD_ACTIONS));
	const gyroModes = $derived(extras ? XS_GYRO_MODES : XS_GYRO_MODES.slice(0, XS_OLD_GYRO_MODES));
	const padBits = $derived(v?.[XS_FIELD.padSticks] ?? 0);

	// In BACK_LABELS order; the settings table keeps both left paddles first.
	const PADDLE_FIELDS = [XS_FIELD.paddleL4, XS_FIELD.paddleR4, XS_FIELD.paddleL5, XS_FIELD.paddleR5];
	interface Slider {
		f: number;
		label: string;
		min: number;
		max: number;
		fmt: (x: number) => string;
	}
	const MOUSE_SLIDERS: Slider[] = [
		{ f: XS_FIELD.padMouseSpeed, label: 'Swipe sensitivity', min: 10, max: 200, fmt: (x) => `${x}%` },
		{ f: XS_FIELD.padMouseDeadzone, label: 'Dead-zone offset', min: 0, max: 60, fmt: (x) => `${x}%` },
	];
	const SLIDERS: Slider[] = [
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

	function setBit(field: number, bit: number, on: boolean) {
		if (!v) return;
		void xs.set(field, on ? v[field] | bit : v[field] & ~bit);
	}
</script>

{#snippet heading(text: string)}
	<div class="text-app-muted pt-1 text-[11px] font-semibold tracking-wider uppercase">{text}</div>
{/snippet}

{#snippet picker(label: string, field: number, options: readonly string[])}
	<label class="flex items-center gap-3">
		<span class="w-44 shrink-0 text-sm">{label}</span>
		<select class="select flex-1 text-sm" value={v?.[field]} onchange={(e) => xs.set(field, +e.currentTarget.value)}>
			{#each options as name, i (i)}<option value={i}>{name}</option>{/each}
		</select>
	</label>
{/snippet}

{#snippet slider(s: Slider)}
	<label class="flex items-center gap-3">
		<span class="w-44 shrink-0 text-sm">{s.label}</span>
		<input
			type="range"
			class="min-w-0 flex-1"
			min={s.min}
			max={s.max}
			step="1"
			value={v?.[s.f]}
			oninput={(e) => xs.preview(s.f, +e.currentTarget.value)}
			onchange={(e) => xs.set(s.f, +e.currentTarget.value)}
		/>
		<span class="text-secondary-700-300 w-16 shrink-0 text-right text-sm tabular-nums">{s.fmt(v?.[s.f] ?? 0)}</span>
	</label>
{/snippet}

{#if bleSupported}
	<div class="border-app-line mb-4 space-y-1 border-b pb-3">
		<Toggle
			label="Always connect over Bluetooth"
			checked={!!device.autoBle}
			disabled={!bleCanRemember}
			onChange={(on) => device.setAutoBle(on)}
		/>
		<p class="text-app-muted text-xs">
			{#if !bleCanRemember}
				This browser cannot remember a Bluetooth device. Turn on “Experimental Web Platform features” in chrome://flags.
			{:else if device.autoBle}
				The panel connects to {device.autoBle.name} by itself whenever the puck is not on USB.
			{:else}
				Pick the puck once; after that the panel connects by itself whenever it is not on USB. Needs Bluetooth access
				turned on in Overview.
			{/if}
		</p>
	</div>
{/if}

{#if !v}
	<p class="text-app-muted text-sm">
		{r ? `The puck has settings table v${r.version}; update the nRF firmware.` : 'Loading…'}
	</p>
{:else}
	<div class="grid gap-x-8 gap-y-3 autofit-[320px]">
		<div class="space-y-3">
			{@render heading('Back paddles')}
			{#each BACK_LABELS as label, i (label)}
				{@render picker(label, PADDLE_FIELDS[i], actions)}
			{/each}
			{#if extras}
				{@render picker('QAM (3 dots)', XS_FIELD.qam, XS_QAM_ACTIONS)}
			{:else}
				<p class="text-app-muted text-xs">
					Update the nRF firmware for QAM, Share, LT/RT, A/B swap, LED, haptics, D-pad and grip options.
				</p>
			{/if}
		</div>

		<div class="space-y-3">
			{@render heading('Behaviour')}
			{#if extras}
				{#each [['A/B + X/Y swap', XS_FIELD.swapAbXy], ['Trackpad haptics', XS_FIELD.padHaptics], ['Rumble', XS_FIELD.steamRumble]] as [label, field] (label)}
					<Toggle
						label={label as string}
						checked={!!v[field as number]}
						onChange={(on) => xs.set(field as number, on ? 1 : 0)}
					/>
				{/each}
			{/if}
			<Toggle
				label="Console rumble also on the Xbox controller"
				checked={!!(v[XS_FIELD.rumbleToPad] & 1)}
				onChange={(on) => setBit(XS_FIELD.rumbleToPad, 1, on)}
			/>

			{#if extras}
				<label class="flex items-center gap-3">
					<span class="w-44 shrink-0 text-sm">LED brightness</span>
					<input
						type="range"
						class="min-w-0 flex-1"
						min="0"
						max="100"
						step="5"
						value={v[XS_FIELD.ledBright]}
						oninput={(e) => xs.preview(XS_FIELD.ledBright, +e.currentTarget.value)}
						onchange={(e) => xs.set(XS_FIELD.ledBright, +e.currentTarget.value)}
					/>
					<span class="text-secondary-700-300 w-16 shrink-0 text-right text-sm tabular-nums">
						{v[XS_FIELD.ledBright] ? `${v[XS_FIELD.ledBright]}%` : 'Auto'}
					</span>
				</label>
			{/if}

			{@render heading('Trackpad → stick')}
			{#each PAD_STICK_LABELS as label, pad (label)}
				<!-- Not a <label>: the "?" inside it would open the list too. -->
				<div class="flex items-center gap-3">
					<span class="flex w-44 shrink-0 items-center gap-1.5 text-sm">
						{label}
						{#if hasMouse && pad === 1}
							<InfoPopover title="Mouse-like" question>
								<p>
									The right stick follows how fast the finger moves, not where it is. A quick swipe turns the camera
									quickly, and a resting finger holds it still. Lift the finger and swipe again to keep turning.
								</p>
								<p class="mt-2">
									The game still sees a stick, so there is no cursor and the camera turns no faster than the game's own
									limit. Raise the look sensitivity in the game first, then adjust <strong>Swipe sensitivity</strong> here.
								</p>
								<p class="mt-2">
									<strong>Dead-zone offset</strong>: raise it until slow swipes move the camera. Lower it if they start
									with a jump.
								</p>
							</InfoPopover>
						{/if}
					</span>
					<select
						class="select flex-1 text-sm"
						aria-label={label}
						value={xsPadChoice(padBits, pad as 0 | 1)}
						onchange={(e) => xs.set(XS_FIELD.padSticks, xsWithPadChoice(padBits, pad as 0 | 1, +e.currentTarget.value))}
					>
						{#each PAD_STICK_OPTS as [value, name] (value)}<option {value}>{name}</option>{/each}
						{#if extras && pad === 0}
							{#each XS_DPAD_OPTS as [value, name] (value)}<option {value}>{name}</option>{/each}
						{/if}
						{#if hasMouse && pad === 1}<option value={XS_MOUSE_CHOICE}>Right stick (mouse-like)</option>{/if}
					</select>
				</div>
			{/each}
			{#if hasMouse && xsPadChoice(padBits, 1) === XS_MOUSE_CHOICE}
				{#each MOUSE_SLIDERS as s (s.f)}{@render slider(s)}{/each}
			{/if}

			{@render heading('Gyro → right stick')}
			{@render picker('Active', XS_FIELD.gyroMode, gyroModes)}
			{@render picker('Horizontal axis', XS_FIELD.gyroAxis, XS_GYRO_AXES)}
			{#each SLIDERS as s (s.f)}{@render slider(s)}{/each}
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
	</div>

	<button
		type="button"
		class="btn preset-tonal-surface btn-sm mt-4"
		onclick={() =>
			(confirming = {
				title: 'Restore defaults',
				body: ['Every Xbox Series setting goes back to its default.'],
				confirmLabel: 'Restore',
				onConfirm: () => xs.restoreDefaults(),
			})}
	>
		Restore defaults
	</button>
{/if}

<ConfirmDialog spec={confirming} onCancel={() => (confirming = null)} />
