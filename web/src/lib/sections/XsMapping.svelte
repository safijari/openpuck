<script lang="ts">
	import { device } from '$lib/state/device.svelte';
	import { xs, type XsGroup } from '$lib/state/xs.svelte';
	import { PAD_STICK_OPTS } from '$lib/protocol/types';
	import {
		XS_ACTIONS,
		XS_DPAD_OPTS,
		XS_FIELD,
		XS_GYRO_BUTTONS,
		XS_GYRO_BUTTON_MODES,
		XS_GYRO_AXES,
		XS_GYRO_MODES,
		XS_MOUSE_CHOICE,
		XS_OLD_ACTIONS,
		XS_OLD_GYRO_MODES,
		xsHasExtras,
		xsHasGlide,
		xsHasMouse,
		xsHasProfiles,
		xsPadChoice,
		xsWithPadChoice,
	} from '$lib/protocol/xs';
	import CableIcon from '@lucide/svelte/icons/cable';
	import Gamepad2Icon from '@lucide/svelte/icons/gamepad-2';
	import JoystickIcon from '@lucide/svelte/icons/joystick';
	import Rotate3dIcon from '@lucide/svelte/icons/rotate-3d';
	import SquareMousePointerIcon from '@lucide/svelte/icons/square-mouse-pointer';
	import VibrateIcon from '@lucide/svelte/icons/vibrate';
	import ZapIcon from '@lucide/svelte/icons/zap';
	import type { Component, Snippet } from 'svelte';
	import { versionState } from '$lib/protocol/xsflash';
	import { xsflash } from '$lib/state/xsflash.svelte';
	import InfoPopover from '$lib/components/InfoPopover.svelte';
	import XsButtons from './XsButtons.svelte';
	import Toggle from '$lib/components/Toggle.svelte';
	import ConfirmDialog, { type ConfirmSpec } from '$lib/components/ConfirmDialog.svelte';

	let confirming = $state<ConfirmSpec | null>(null);

	const r = $derived(xs.reply);
	const v = $derived(xs.values);
	const extras = $derived(!!v && xsHasExtras(v));
	const hasMouse = $derived(!!v && xsHasMouse(v));
	const actions = $derived(extras ? XS_ACTIONS : XS_ACTIONS.slice(0, XS_OLD_ACTIONS));
	const gyroModes = $derived(extras ? XS_GYRO_MODES : XS_GYRO_MODES.slice(0, XS_OLD_GYRO_MODES));
	const hasProfiles = $derived(!!v && xsHasProfiles(v));
	const zones = $derived(!!v?.[XS_FIELD.leftPadZones]);
	const padBits = $derived(v?.[XS_FIELD.padSticks] ?? 0);

	const BUTTON_FIELDS = Object.entries(XS_FIELD)
		.filter(([name, f]) => /^paddle|^qam$/.test(name) || f >= XS_FIELD.a)
		.map(([, f]) => f);
	interface Slider {
		f: number;
		label: string;
		min: number;
		max: number;
		fmt: (x: number) => string;
		hint?: string;
	}
	const hasGlide = $derived(!!v && xsHasGlide(v));
	const MOUSE_SLIDERS = $derived<Slider[]>([
		...(hasGlide
			? [
					{
						f: XS_FIELD.padMouseDiv,
						label: 'Sensitivity',
						min: 4,
						max: 200,
						fmt: String,
						hint: 'Lower is faster, as in Feel.',
					},
					{
						f: XS_FIELD.padMouseGlide,
						label: 'Glide / friction',
						min: 0,
						max: 99,
						fmt: String,
						hint: 'How long the camera coasts, as in Feel.',
					},
				]
			: [{ f: XS_FIELD.padMouseSpeed, label: 'Swipe sensitivity', min: 10, max: 200, fmt: (x: number) => `${x}%` }]),
		{
			f: XS_FIELD.padMouseDeadzone,
			label: 'Dead-zone offset',
			min: 0,
			max: 60,
			fmt: (x) => `${x}%`,
			hint: 'Raise it until slow swipes move the camera.',
		},
	]);
	/** Trackpad mouse in Feel: the same two numbers for the desktop cursor. */
	const feel = $derived(device.status?.mouse);
	async function copyFeel() {
		if (!feel) return;
		const { div, friction } = feel;
		await xs.set(XS_FIELD.padMouseDiv, div);
		await xs.set(XS_FIELD.padMouseGlide, friction);
	}
	const PROFILE_DIRECTIONS = ['up', 'right', 'down', 'left'];
	const ZONES: [string, number][] = [
		['Up', XS_FIELD.zoneUp],
		['Right', XS_FIELD.zoneRight],
		['Down', XS_FIELD.zoneDown],
		['Left', XS_FIELD.zoneLeft],
	];
	const pct = (x: number) => `${x}%`;
	const stick = (deadzone: number, curve: number): Slider[] => [
		{ f: deadzone, label: 'Dead zone', min: 0, max: 50, fmt: pct },
		{ f: curve, label: 'Curve', min: 50, max: 200, fmt: (x) => (x === 100 ? 'Linear' : pct(x)) },
	];
	const trigger = (start: number, full: number): Slider[] => [
		{ f: start, label: 'Starts at', min: 0, max: 50, fmt: pct },
		{ f: full, label: 'Full at', min: 5, max: 100, fmt: pct },
	];
	const ANALOG: [string, Slider[]][] = [
		['Left stick', stick(XS_FIELD.leftStickDeadzone, XS_FIELD.leftStickCurve)],
		['Right stick', stick(XS_FIELD.rightStickDeadzone, XS_FIELD.rightStickCurve)],
		['Left trigger', trigger(XS_FIELD.leftTriggerStart, XS_FIELD.leftTriggerFull)],
		['Right trigger', trigger(XS_FIELD.rightTriggerStart, XS_FIELD.rightTriggerFull)],
	];
	const GYRO_SLIDERS: Slider[] = [
		{
			f: XS_FIELD.gyroSensitivity,
			label: 'Sensitivity',
			min: 1,
			max: 100,
			fmt: (x) => `${Math.round(3600 / x)}°/s`,
			hint: 'Turning speed of the controller that pushes the stick fully. Lower is faster.',
		},
		{
			f: XS_FIELD.gyroCurve,
			label: 'Curve',
			min: 20,
			max: 200,
			fmt: pct,
			hint: 'Below 100% small movements count more, above it less.',
		},
		{
			f: XS_FIELD.gyroDeadzone,
			label: 'Dead-zone offset',
			min: 0,
			max: 60,
			fmt: pct,
			hint: "Skips the game's own stick dead zone.",
		},
		{
			f: XS_FIELD.gyroSmoothing,
			label: 'Smoothing',
			min: 0,
			max: 100,
			fmt: pct,
			hint: 'More is steadier, less reacts faster.',
		},
	];

	const gyroOn = $derived(!!v && (v[XS_FIELD.gyroMode] !== 0 || !!v[XS_FIELD.gyroButton]));
	const mouseLike = $derived(hasMouse && xsPadChoice(padBits, 1) === XS_MOUSE_CHOICE);

	/** The choices for what touching a trackpad moves, in the order offered. */
	const padOptions = $derived<[number, string][][]>([
		[[0, 'Nothing'], ...PAD_STICK_OPTS.slice(1), ...(extras ? XS_DPAD_OPTS : [])],
		[
			[0, 'Nothing'],
			...PAD_STICK_OPTS.slice(1),
			...(hasMouse ? ([[XS_MOUSE_CHOICE, 'Mouse-like']] as [number, string][]) : []),
		],
	]);
	const padName = (pad: 0 | 1) => padOptions[pad].find(([c]) => c === xsPadChoice(padBits, pad))?.[1] ?? '';

	void xsflash.load();
	/** Whether either board runs something older than the images on offer. */
	const firmwareNow = $derived.by(() => {
		const offered = xsflash.builds;
		if (!offered || !r) return 'Versions and flashing';
		const boards = r.bridgeAlive ? (['nrf52840', 'rp2040'] as const) : (['nrf52840'] as const);
		const old = boards.some((b) => versionState(r.builds[b], offered[b]) === 'update');
		return old ? 'Update available' : 'Up to date';
	});

	interface Group {
		id: XsGroup;
		label: string;
		icon: Component;
		/** What is set in the group, so it need not be opened to find out. */
		now: string;
	}
	const groups = $derived.by<Group[]>(() => {
		if (!v) return [];
		const changed = BUTTON_FIELDS.filter((f) => v[f]).length;
		const gyro = v[XS_FIELD.gyroMode]
			? XS_GYRO_MODES[v[XS_FIELD.gyroMode]]
			: gyroOn
				? `On ${XS_GYRO_BUTTONS[v[XS_FIELD.gyroButton]]}`
				: 'Off';
		const shaped = ANALOG.filter(([, s]) =>
			s.some(({ f, label }) => v[f] !== (label === 'Curve' || label === 'Full at' ? 100 : 0)),
		);
		const rumble = !extras || v[XS_FIELD.steamRumble] ? 'Rumble on' : 'Rumble off';
		const led = v[XS_FIELD.ledBright] ? `LED ${v[XS_FIELD.ledBright]}%` : 'LED auto';
		return [
			{ id: 'buttons', label: 'Buttons', icon: Gamepad2Icon, now: changed ? `${changed} changed` : 'Unchanged' },
			{ id: 'pads', label: 'Trackpads', icon: SquareMousePointerIcon, now: `${padName(0)} · ${padName(1)}` },
			...(hasProfiles
				? [
						{
							id: 'sticks' as const,
							label: 'Sticks & triggers',
							icon: JoystickIcon,
							now: shaped.length ? `${shaped.length} of 4 adjusted` : 'Unchanged',
						},
					]
				: []),
			{ id: 'gyro', label: 'Gyro', icon: Rotate3dIcon, now: gyro },
			{ id: 'behaviour', label: 'Rumble & LED', icon: VibrateIcon, now: extras ? `${rumble} · ${led}` : rumble },
			{
				id: 'bridge',
				label: 'Connection',
				icon: CableIcon,
				now: !r?.bridgeAlive ? 'RP2040 does not answer' : r.console?.authDone ? 'Signed in' : 'Not signed in',
			},
			{ id: 'firmware', label: 'Firmware', icon: ZapIcon, now: firmwareNow },
		];
	});

	/** A choice made on newer firmware can name a group this one lacks. */
	const shown = $derived(groups.some((g) => g.id === xs.group) ? xs.group : 'buttons');

	function setBit(field: number, bit: number, on: boolean) {
		if (!v) return;
		void xs.set(field, on ? v[field] | bit : v[field] & ~bit);
	}

	function askDefaults() {
		confirming = {
			title: 'Restore defaults',
			body: [
				r?.profile
					? `Every setting of profile ${r.profile.active + 1} goes back to its default.`
					: 'Every Xbox Series setting goes back to its default.',
			],
			confirmLabel: 'Restore',
			onConfirm: () => xs.restoreDefaults(),
		};
	}
</script>

{#snippet section(title: string, body: Snippet, hint = '', info?: Snippet)}
	<section class="border-app-line rounded-container border p-4">
		<h3 class="flex items-center gap-1.5 text-sm font-semibold">{title}{@render info?.()}</h3>
		{#if hint}<p class="text-app-muted mt-0.5 text-xs">{hint}</p>{/if}
		<div class="mt-3 space-y-3">{@render body()}</div>
	</section>
{/snippet}

{#snippet select(
	label: string,
	value: number,
	options: readonly (readonly [number, string])[],
	onPick: (n: number) => void,
)}
	<label class="flex items-center justify-between gap-3">
		<span class="min-w-0 text-sm">{label}</span>
		<select class="select w-1/2 max-w-60 shrink-0 text-sm" {value} onchange={(e) => onPick(+e.currentTarget.value)}>
			{#each options as [n, name] (n)}<option value={n}>{name}</option>{/each}
		</select>
	</label>
{/snippet}

{#snippet picker(label: string, field: number, options: readonly string[])}
	{@render select(
		label,
		v?.[field] ?? 0,
		options.map((name, i) => [i, name] as const),
		(n) => void xs.set(field, n),
	)}
{/snippet}

{#snippet flag(label: string, on: boolean, onChange: (on: boolean) => void)}
	<Toggle {label} checked={on} {onChange} end />
{/snippet}

{#snippet slider(s: Slider, step = 1)}
	<label class="block">
		<span class="flex items-baseline justify-between gap-3 text-sm">
			{s.label}
			<span class="text-secondary-700-300 tabular-nums">{s.fmt(v?.[s.f] ?? 0)}</span>
		</span>
		<input
			type="range"
			class="mt-1.5 w-full pointer-coarse:h-9"
			min={s.min}
			max={s.max}
			{step}
			value={v?.[s.f]}
			oninput={(e) => xs.preview(s.f, +e.currentTarget.value)}
			onchange={(e) => xs.set(s.f, +e.currentTarget.value)}
		/>
		{#if s.hint}<span class="text-app-muted mt-1 block text-xs">{s.hint}</span>{/if}
	</label>
{/snippet}

{#snippet otherButtons()}
	{#if extras}
		{@render flag('Swap A with B and X with Y', !!v?.[XS_FIELD.swapAbXy], (on) =>
			xs.set(XS_FIELD.swapAbXy, on ? 1 : 0),
		)}
	{:else}
		<p class="text-app-muted text-xs">
			Update the nRF firmware for QAM, Share, LT/RT, A/B swap, LED, haptics, D-pad and grip options.
		</p>
	{/if}
{/snippet}

{#snippet chord()}
	{@render flag('QAM + D-pad switches the profile', !!v?.[XS_FIELD.profileChord], (on) =>
		xs.set(XS_FIELD.profileChord, on ? 1 : 0),
	)}
	<p class="text-app-muted text-xs">
		{#if v?.[XS_FIELD.profileChord]}
			Hold QAM and press {PROFILE_DIRECTIONS.map((d, i) => `${d} (${i + 1})`).join(', ')}. The controller ticks the
			profile's number.
		{:else}
			Off in this profile: switch back here in the panel.
		{/if}
	</p>
{/snippet}

{#snippet padTouch(pad: 0 | 1)}
	{@render select('Touch moves', xsPadChoice(padBits, pad), padOptions[pad], (n) =>
		xs.set(XS_FIELD.padSticks, xsWithPadChoice(padBits, pad, n)),
	)}
{/snippet}

{#snippet leftPad()}
	{@render padTouch(0)}
	{#if hasProfiles}
		{@render select(
			'Click',
			zones ? 1 : 0,
			[
				[0, 'One button'],
				[1, 'Four buttons, by side'],
			],
			(n) => void xs.set(XS_FIELD.leftPadZones, n),
		)}
		<div class="border-app-line space-y-3 border-l-2 pl-3">
			{#if zones}
				{#each ZONES as [label, field] (field)}{@render picker(label, field, actions)}{/each}
			{:else}
				{@render picker('Presses', XS_FIELD.leftPadClick, actions)}
			{/if}
		</div>
	{/if}
{/snippet}

{#snippet rightPad()}
	{@render padTouch(1)}
	{#if mouseLike}
		<div class="border-app-line space-y-4 border-l-2 pl-3">
			{#each MOUSE_SLIDERS as s (s.f)}{@render slider(s)}{/each}
			{#if hasGlide && feel && (feel.div !== v?.[XS_FIELD.padMouseDiv] || feel.friction !== v?.[XS_FIELD.padMouseGlide])}
				<button type="button" class="btn preset-tonal-surface btn-sm" onclick={copyFeel}>
					Use the values from Feel ({feel.div} / {feel.friction})
				</button>
			{/if}
		</div>
	{/if}
	{#if hasProfiles}{@render picker('Click presses', XS_FIELD.rightPadClick, actions)}{/if}
{/snippet}

{#snippet mouseInfo()}
	{#if hasMouse}
		<InfoPopover title="Mouse-like" question>
			<p>
				The Trackpad mouse from Feel, turning the camera instead of moving a cursor: same formula, same two numbers. The
				same values turn the camera as far as they would move the cursor.
			</p>
			<p class="mt-2">
				The game still sees a stick. It turns no faster than its own limit, so a very fast swipe takes a moment longer
				to arrive. Raise the look sensitivity in the game first, and turn off its aim acceleration if it has one.
			</p>
			<p class="mt-2">
				<strong>Dead-zone offset</strong> is the only addition. Raise it until slow swipes move the camera; lower it if they
				start with a jump.
			</p>
		</InfoPopover>
	{/if}
{/snippet}

{#snippet gyroWhen()}
	{@render picker('Active', XS_FIELD.gyroMode, gyroModes)}
	{#if hasProfiles}
		{@render picker('Gyro button', XS_FIELD.gyroButton, XS_GYRO_BUTTONS)}
		{#if v?.[XS_FIELD.gyroButton]}
			<div class="border-app-line space-y-3 border-l-2 pl-3">
				{@render picker('It does', XS_FIELD.gyroButtonMode, XS_GYRO_BUTTON_MODES)}
				<p class="text-app-muted text-xs">This button no longer sends its own mapping.</p>
			</div>
		{/if}
	{/if}
{/snippet}

{#snippet gyroAxes()}
	{@render picker('Left and right by', XS_FIELD.gyroAxis, XS_GYRO_AXES)}
	{@render flag('Invert horizontal', !!((v?.[XS_FIELD.gyroInvert] ?? 0) & 1), (on) =>
		setBit(XS_FIELD.gyroInvert, 1, on),
	)}
	{@render flag('Invert vertical', !!((v?.[XS_FIELD.gyroInvert] ?? 0) & 2), (on) => setBit(XS_FIELD.gyroInvert, 2, on))}
{/snippet}

{#snippet gyroFeel()}
	<div class="grid gap-x-8 gap-y-4 autofit-[240px]">
		{#each GYRO_SLIDERS as s (s.f)}{@render slider(s)}{/each}
	</div>
{/snippet}

{#snippet rumble()}
	{#if extras}
		{@render flag('Rumble', !!v?.[XS_FIELD.steamRumble], (on) => xs.set(XS_FIELD.steamRumble, on ? 1 : 0))}
	{/if}
	{@render flag('Also on the Xbox controller', !!((v?.[XS_FIELD.rumbleToPad] ?? 0) & 1), (on) =>
		setBit(XS_FIELD.rumbleToPad, 1, on),
	)}
	{#if extras}
		{@render flag('Trackpad haptics', !!v?.[XS_FIELD.padHaptics], (on) => xs.set(XS_FIELD.padHaptics, on ? 1 : 0))}
	{/if}
{/snippet}

{#snippet light()}
	{@render slider(
		{ f: XS_FIELD.ledBright, label: 'LED brightness', min: 0, max: 100, fmt: (x) => (x ? pct(x) : 'Auto') },
		5,
	)}
{/snippet}

{#if !v}
	<p class="text-app-muted text-sm">
		{r ? `The puck has settings table v${r.version}; update the nRF firmware.` : 'Loading…'}
	</p>
{:else}
	<!-- Stays in view while a phone scrolls the settings of the profile. -->
	<div
		class="bg-app-card border-app-line z-10 space-y-2 max-lg:tall:sticky max-lg:top-0 max-lg:-mx-4 max-lg:mb-3 max-lg:px-4 max-lg:py-2 lg:mb-4 lg:border-b lg:pb-4"
	>
		<div class="flex flex-wrap items-center gap-2">
			{#if r?.profile}
				{@const active = r.profile.active}
				<span class="mr-1 hidden text-sm font-semibold sm:inline">Profile</span>
				<div class="flex gap-1.5 max-sm:flex-1">
					{#each { length: r.profile.count } as _, i (i)}
						<button
							type="button"
							aria-label="Profile {i + 1}"
							class="btn btn-sm min-w-10 max-sm:flex-1 max-sm:px-0 {i === active
								? 'preset-filled-primary-500'
								: 'preset-tonal-surface'}"
							aria-pressed={i === active}
							onclick={() => xs.selectProfile(i)}
						>
							{i + 1}
						</button>
					{/each}
				</div>
			{/if}
			<button
				type="button"
				class="btn bg-orange-600 text-white btn-sm ml-auto flex-col gap-0 leading-tight max-lg:hidden"
				onclick={askDefaults}
			>
				<span>Restore</span>
				<span>defaults</span>
			</button>
		</div>
		<div class="chip-row lg:hidden" role="group" aria-label="Settings group">
			{#each groups as g (g.id)}
				<button
					type="button"
					class="shrink-0 rounded-full border px-3.5 py-2 text-sm font-medium transition-colors
						{shown === g.id
						? 'border-primary-500 bg-primary-500/15 text-app-strong'
						: 'border-app-line bg-app-well text-app-muted'}"
					aria-pressed={shown === g.id}
					onclick={(e) => {
						xs.group = g.id;
						e.currentTarget.scrollIntoView({ inline: 'center', block: 'nearest', behavior: 'smooth' });
					}}
				>
					{g.label}
				</button>
			{/each}
		</div>
	</div>
{/if}

<div class="lg:flex lg:items-start lg:gap-5">
	{#if v}
		<div class="hidden w-52 shrink-0 space-y-1 lg:block" role="group" aria-label="Settings group">
			{#each groups as g (g.id)}
				{@const GroupIcon = g.icon}
				<button
					type="button"
					class="rounded-base flex w-full items-center gap-3 px-3 py-2.5 text-left transition-colors
						{shown === g.id
						? 'bg-primary-500/15 ring-primary-500/40 text-primary-700-300 ring-1'
						: 'hover:bg-app-hover text-app-muted'}"
					aria-pressed={shown === g.id}
					onclick={() => (xs.group = g.id)}
				>
					<GroupIcon size={18} class="shrink-0" />
					<span class="min-w-0">
						<span class="text-app-strong block text-sm font-medium">{g.label}</span>
						<span class="text-app-muted block truncate text-xs" title={g.now}>{g.now}</span>
					</span>
				</button>
			{/each}
		</div>
	{/if}

	<div class="min-w-0 flex-1 space-y-4">
		{#if v && shown !== 'bridge' && shown !== 'firmware'}
			<div class="grid items-start gap-4 autofit-[300px]">
				{#if shown === 'buttons'}
					<div class="col-span-full">
						<section class="border-app-line rounded-container border p-4"><XsButtons /></section>
					</div>
					{@render section('Face buttons', otherButtons)}
					{#if r?.profile}{@render section('Changing the profile on the controller', chord)}{/if}
				{:else if shown === 'pads'}
					{@render section('Left trackpad', leftPad)}
					{@render section('Right trackpad', rightPad, '', mouseInfo)}
				{:else if shown === 'sticks'}
					{#each ANALOG as [title, sliders] (title)}
						{#snippet body()}
							{#each sliders as s (s.f)}{@render slider(s)}{/each}
						{/snippet}
						{@render section(title, body)}
					{/each}
					<p class="text-app-muted col-span-full text-xs">
						Curve: more than 100% is finer near the centre. For a hair trigger set “Full at” to 5–10%.
					</p>
				{:else if shown === 'gyro'}
					{@render section('When it works', gyroWhen, 'The gyro moves the right stick.')}
					{#if gyroOn}
						{@render section('Direction', gyroAxes)}
						<div class="col-span-full">{@render section('Feel', gyroFeel)}</div>
					{/if}
				{:else if shown === 'behaviour'}
					{@render section('Rumble', rumble, 'Trigger rumble plays on the trackpad of the same side.')}
					{#if extras}{@render section('LED', light)}{/if}
				{/if}
			</div>
		{/if}

		{#await import('./XboxSeries.svelte')}
			<p class="text-app-muted text-sm">Loading…</p>
		{:then mod}
			<mod.default show={v ? shown : 'bridge'} {gyroOn} />
		{:catch err}
			<p class="text-error-700-300 text-sm">Could not load the connection state: {err.message}</p>
		{/await}

		{#if r && (!v || shown === 'firmware')}
			{#await import('./XsFlash.svelte') then mod}
				<mod.default />
			{/await}
		{/if}

		{#if v && shown !== 'bridge' && shown !== 'firmware'}
			<button type="button" class="btn bg-orange-600 text-white btn-sm lg:hidden" onclick={askDefaults}>
				Restore defaults
			</button>
		{/if}
	</div>
</div>

<ConfirmDialog spec={confirming} onCancel={() => (confirming = null)} />
