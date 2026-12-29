<script lang="ts">
	import { device } from '$lib/state/device.svelte';
	import { padStickField, typeField, FIELD, TYPE_OFF } from '$lib/protocol/fields';
	import { WAKE_STATE_NAMES } from '$lib/protocol/blob';
	import {
		BACK_LABELS,
		etypeForMode,
		PAD_MOUSE_OPT,
		PAD_STICK_LABELS,
		PAD_STICK_OPTS,
		targetOptions,
		TYPE_DEFS,
	} from '$lib/protocol/types';
	import { Tabs } from '@skeletonlabs/skeleton-svelte';
	import XsMapping from './XsMapping.svelte';
	import Panel from '$lib/components/Panel.svelte';
	import Toggle from '$lib/components/Toggle.svelte';
	import InfoPopover from '$lib/components/InfoPopover.svelte';
	import GateBadge from '$lib/components/GateBadge.svelte';
	import ConfirmDialog, { type ConfirmSpec } from '$lib/components/ConfirmDialog.svelte';

	const status = $derived(device.status);

	// Mode 15 has its own mapper and settings table (SeriousPuck XS firmware),
	// so it gets a tab of its own after the per-type configs.
	const XS_TAB = TYPE_DEFS.length;
	const XS_MODE = 15;
	const activeTab = $derived(
		!status ? -1 : status.caps.xs && status.mode === XS_MODE ? XS_TAB : etypeForMode(status.mode),
	);
	const tabs = $derived([...TYPE_DEFS.map((t) => t.name), ...(status?.caps.xs ? ['Xbox Series'] : [])]);

	// Open the tab matching the current mode on first load, then leave the
	// user's choice alone -- switching modes mid-edit must not yank the tab.
	let tab = $state<number | null>(null);
	$effect(() => {
		if (tab === null && activeTab >= 0) tab = activeTab;
	});
	const xsTab = $derived(tab === XS_TAB && !!status?.caps.xs);
	const current = $derived(tab === null || tab === XS_TAB ? 0 : tab);
	const shownTab = $derived(xsTab ? XS_TAB : current);

	const cfg = $derived(status?.types[current]);
	const def = $derived(TYPE_DEFS[current]);
	const backOptions = $derived(targetOptions(def, true));
	const qamOptions = $derived(targetOptions(def, false));

	const set = (off: number, v: number) => device.setField(typeField(current, off), v);
	const ledLabel = (v: number) => (v === 0 ? 'Auto' : `${v}%`);

	// The Joy-Con 2 optical mouse is a Switch-type-only trackpad mode (PS_MOUSE),
	// offered only to firmware that actually carries mode 14 (status blob v23+).
	const stickOpts = $derived(
		current === 1 && status?.caps.joycon2 ? [...PAD_STICK_OPTS, PAD_MOUSE_OPT] : PAD_STICK_OPTS,
	);

	// Console-wake registration wipes the stored bond, so it gets the destructive-action dialog.
	let confirming = $state<ConfirmSpec | null>(null);
	const wakeBusy = $derived(!!status && status.wake.state !== 0);
	function askRegisterWake() {
		confirming = {
			title: 'Register the console for wake?',
			body: [
				'The puck advertises a fresh BLE pairing identity (Joy-Con 2 R) and borrows the radio for up to two minutes.',
				'On the console, open Controllers → Change Grip/Order and wait for the puck to appear.',
			],
			bullets: [
				'This erases any existing console bond -- including a Joy-Con 2 mode pairing -- and registers from scratch.',
				'If the console never completes the registration, wake stays unavailable until you register again.',
			],
			confirmLabel: 'Register',
			danger: true,
			onConfirm: () => device.setField(FIELD.wakeCtl, 1),
		};
	}
</script>

<Panel title="Button mapping">
	{#snippet info()}
		<InfoPopover title="Button mapping">
			Separate mappings per emulated controller type — each only offers targets that exist on that controller. The type
			matching the current mode is marked. Steam &amp; Lizard are native puck modes (Steam does its own remapping) and
			aren't configured here. Xbox covers the Xbox 360 and original Xbox modes; Xbox Series has settings of its own.
		</InfoPopover>
	{/snippet}

	<Tabs value={String(shownTab)} onValueChange={(e) => (tab = Number(e.value))} class="mb-4">
		<Tabs.List class="flex flex-wrap gap-1.5">
			{#each tabs as name, et (name)}
				<Tabs.Trigger
					value={String(et)}
					class="rounded-base flex items-center gap-1.5 border px-3 py-1.5 text-sm font-semibold transition-colors
						{shownTab === et
						? 'border-primary-500 bg-primary-500/15 text-app-strong'
						: 'border-app-line bg-app-well text-app-muted hover:border-primary-600'}"
				>
					{name}
					{#if et === activeTab}
						<span class="bg-success-500 size-1.5 shrink-0 rounded-full" title="Matches the current USB mode"></span>
					{/if}
				</Tabs.Trigger>
			{/each}
		</Tabs.List>
	</Tabs>

	{#if xsTab}
		<XsMapping />
	{:else if !cfg}
		<p class="text-app-muted text-sm">
			{status ? 'This firmware does not report per-type config.' : 'Connect a puck to configure mappings.'}
		</p>
	{:else}
		<!-- Full width lets these lay out side by side instead of stacking as
		     rows in a 980px column. -->
		<div class="grid gap-x-8 gap-y-3 autofit-[320px]">
			<div class="space-y-3">
				<div class="text-app-muted text-[11px] font-semibold tracking-wider uppercase">Back paddles</div>
				{#each BACK_LABELS as label, i (label)}
					<label class="flex items-center gap-3">
						<span class="w-44 shrink-0 text-sm">{label}</span>
						<select
							class="select flex-1 text-sm"
							value={cfg.back[i]}
							onchange={(e) => set(TYPE_OFF.back + i, +e.currentTarget.value)}
						>
							{#each backOptions as [v, l] (v)}
								<option value={v}>{l}</option>
							{/each}
						</select>
					</label>
				{/each}

				<label class="flex items-center gap-3">
					<span class="w-44 shrink-0 text-sm">QAM (3 dots)</span>
					<select
						class="select flex-1 text-sm"
						value={cfg.qam}
						onchange={(e) => set(TYPE_OFF.qam, +e.currentTarget.value)}
					>
						{#each qamOptions as [v, l] (v)}
							<option value={v}>{l}</option>
						{/each}
					</select>
				</label>
			</div>

			<div class="space-y-3">
				<div class="text-app-muted text-[11px] font-semibold tracking-wider uppercase">Behaviour</div>

				{#each [['A/B + X/Y swap', TYPE_OFF.abSwap, cfg.abSwap], ['Trackpad haptics', TYPE_OFF.padHaptics, cfg.padHaptics], ['Rumble', TYPE_OFF.rumble, cfg.rumble]] as [label, off, on] (label)}
					<Toggle label={label as string} checked={!!on} onChange={(next) => set(off as number, next ? 1 : 0)} />
				{/each}

				<label class="flex items-center gap-3">
					<span class="w-44 shrink-0 text-sm">LED brightness</span>
					<input
						type="range"
						min="0"
						max="100"
						step="5"
						class="flex-1"
						value={cfg.led}
						onchange={(e) => set(TYPE_OFF.led, +e.currentTarget.value)}
					/>
					<span class="text-secondary-700-300 tabular-nums w-12 shrink-0 text-right text-sm">{ledLabel(cfg.led)}</span>
				</label>

				<div class="flex items-center gap-2 pt-1">
					<div class="text-app-muted text-[11px] font-semibold tracking-wider uppercase">Trackpad → stick</div>
					<GateBadge ok={status?.caps.padStick} requires="v20" />
				</div>
				{#each PAD_STICK_LABELS as label, pad (label)}
					<label class="flex items-center gap-3">
						<span class="w-44 shrink-0 text-sm">{label}</span>
						<select
							class="select flex-1 text-sm"
							value={cfg.padStick[pad]}
							disabled={!status?.caps.padStick}
							onchange={(e) => device.setField(padStickField(current, pad as 0 | 1), +e.currentTarget.value)}
						>
							{#each stickOpts as [v, l] (v)}
								<option value={v}>{l}</option>
							{/each}
						</select>
					</label>
				{/each}

				<!-- The pair/bind triggers drive mode 14's BLE device, which only exists (and only
				     owns the radio) while Joy-Con 2 mode is active -- offering them in other Switch
				     modes would start a BLE session that fights rf_link for NRF_RADIO. -->
				{#if current === 1 && status?.caps.joycon2 && status?.mode === 14}
					<div class="text-app-muted text-[11px] font-semibold tracking-wider uppercase pt-1">
						Joy-Con 2 BLE pairing
					</div>
					<div class="flex flex-wrap gap-2">
						<button
							type="button"
							class="btn preset-tonal-surface btn-sm"
							onclick={() => device.setField(FIELD.jc2Pair, 1)}
						>
							Re-Pair BLE (L + R)
						</button>
						<button
							type="button"
							class="btn preset-tonal-surface btn-sm"
							onclick={() => device.setField(FIELD.jc2Pair, 2)}
						>
							Press L + R (Bind Grip)
						</button>
					</div>
					<p class="text-app-muted text-xs">
						On Switch 2, open Controllers → Change Grip/Order, then trigger Re-Pair while holding Steam + View on the
						controller for 1 s. Bonds persist across reboots.
					</p>
				{/if}

				{#if current === 1 && status?.caps.wake && (status?.mode === 4 || status?.mode === 14)}
					<div class="flex items-center gap-2 pt-1">
						<div class="text-app-muted text-[11px] font-semibold tracking-wider uppercase">Console wake (Switch 2)</div>
						<GateBadge ok={status?.caps.wake} requires="v24" />
					</div>
					<div class="text-sm">
						{#if status?.wake.registered}
							Console: <span class="text-success-600-400">registered</span>
						{:else}
							Console: <span class="text-app-muted">not registered</span>
						{/if}
						{#if status && wakeBusy}
							<span class="text-app-muted">
								({WAKE_STATE_NAMES[status.wake.state] ?? `state ${status.wake.state}`})
							</span>
						{/if}
					</div>
					<Toggle
						label="Wake on QAM hold"
						checked={!!status?.wake.enabled}
						onChange={(next) => device.setField(FIELD.wakeEn, next ? 1 : 0)}
					/>
					{#if status?.mode === 4}
						<div class="flex flex-wrap gap-2">
							<button
								type="button"
								class="btn preset-tonal-surface btn-sm"
								disabled={wakeBusy}
								onclick={askRegisterWake}
							>
								Register console…
							</button>
							<button
								type="button"
								class="btn preset-tonal-surface btn-sm"
								disabled={!status?.wake.registered || wakeBusy}
								onclick={() => device.setField(FIELD.wakeCtl, 2)}
							>
								Wake now
							</button>
						</div>
						<p class="text-app-muted text-xs">
							Hold QAM (the 3-dot button) for half a second to wake a sleeping Switch 2 and clear its lock screen. The
							puck borrows the radio for a few seconds, so the controller goes silent meanwhile and re-acquires on its
							own after. Register once first: Change Grip/Order on the console, then Register here. The bond is shared
							with Joy-Con 2 mode -- registering in either arms both.
						</p>
					{:else}
						<p class="text-app-muted text-xs">
							Hold QAM (the 3-dot button) for half a second to wake a sleeping Switch 2: the puck arms the wake byte on
							its own reconnect advert and the console reconnects as usual -- no radio handover, the BLE link is already
							primary. If the controller was auto-powered-off while the console slept, press Steam once to bring it back
							and let it re-link first. Registration is the Re-Pair BLE button above (same shared bond).
						</p>
					{/if}
				{/if}
			</div>
		</div>
	{/if}
</Panel>

{#if xsTab}
	<div class="mt-4">
		{#await import('./XboxSeries.svelte')}
			<p class="text-app-muted p-6 text-sm">Loading…</p>
		{:then mod}
			<mod.default />
		{:catch err}
			<p class="text-error-700-300 p-6 text-sm">Could not load these settings: {err.message}</p>
		{/await}
	</div>
{/if}

<ConfirmDialog spec={confirming} onCancel={() => (confirming = null)} />
