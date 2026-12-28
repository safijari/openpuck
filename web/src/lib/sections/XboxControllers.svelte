<script lang="ts">
	import ArrowUpDownIcon from '@lucide/svelte/icons/arrow-up-down';
	import PlusIcon from '@lucide/svelte/icons/plus';
	import { device } from '$lib/state/device.svelte';
	import { FIELD } from '$lib/protocol/fields';
	import { XBT_ACTION, XBT_PADS, type XboxPad } from '$lib/protocol/xbox';
	import ConfirmDialog, { type ConfirmSpec } from '$lib/components/ConfirmDialog.svelte';
	import GateBadge from '$lib/components/GateBadge.svelte';
	import InfoPopover from '$lib/components/InfoPopover.svelte';
	import Panel from '$lib/components/Panel.svelte';
	import Toggle from '$lib/components/Toggle.svelte';

	const ok = $derived(device.status?.caps.xboxBle);
	const xbox = $derived(device.status?.xbox);
	const pads = $derived(xbox?.pads ?? []);
	const pairing = $derived(xbox?.pair.state === 'scanning' || xbox?.pair.state === 'linking');

	let confirming = $state<ConfirmSpec | null>(null);

	const TONE = {
		up: 'bg-success-100-900 text-success-700-300',
		warn: 'bg-warning-100-900 text-warning-700-300',
		none: 'bg-app-hover text-app-muted',
	} as const;

	function pill(p: XboxPad): { text: string; tone: keyof typeof TONE } {
		if (p.slot === null) return { text: 'no free slot', tone: 'warn' };
		switch (p.state) {
			case 'ready':
				return { text: 'connected', tone: 'up' };
			case 'connecting':
				return { text: 'connecting…', tone: 'none' };
			case 'closing':
				return { text: 'disconnecting…', tone: 'none' };
			case 'hold':
				return { text: 'disconnected', tone: 'none' };
			case 'off':
				return { text: 'not connected', tone: 'none' };
			default:
				return p.error ? { text: 'needs attention', tone: 'warn' } : { text: 'waiting for controller', tone: 'none' };
		}
	}

	function act(action: number) {
		void device.setField(FIELD.xbtAction, action);
	}

	function askUnpair(p: XboxPad) {
		confirming = {
			title: `Unpair ${p.model} (${p.address})?`,
			body: [
				'The puck forgets this controller and frees its slot. Other controllers keep their places.',
				'To use the controller again, here or elsewhere, hold its pair button until the Xbox light blinks fast.',
			],
			confirmLabel: 'Unpair',
			danger: true,
			onConfirm: () => act(XBT_ACTION.unpair | p.index),
		};
	}
</script>

<Panel title="Xbox controllers">
	{#snippet info()}
		<InfoPopover title="Xbox controllers">
			Connects up to two Xbox Wireless Controllers straight to the puck over Bluetooth LE. They work in every mode
			except Joy-Con 2, next to your Steam Controllers and the Bluetooth connection of this panel. Needs a controller
			with Bluetooth LE: Series X|S, or One S and Elite Series 2 with current firmware. Each controller keeps its slot,
			so the player order does not depend on which one you switch on first. They have no back buttons, so the
			mode-switch shortcuts need a Steam Controller or this panel.
		</InfoPopover>
	{/snippet}
	{#snippet actions()}
		<GateBadge {ok} requires="v26" />
	{/snippet}

	{#if pads.length}
		<ul class="border-app-line divide-app-line rounded-base divide-y border">
			{#each pads as p (p.index)}
				{@const s = pill(p)}
				<li class="px-3 py-2">
					<div class="flex flex-wrap items-center gap-2">
						<span class="text-sm font-medium">{p.model}</span>
						<span class="rounded-full px-2 py-0.5 text-[10px] font-semibold {TONE[s.tone]}">{s.text}</span>
					</div>
					<div class="text-app-muted mt-0.5 flex flex-wrap gap-x-3 text-xs">
						<span>{p.slot === null ? 'No slot' : `Slot ${p.slot + 1}`}</span>
						<span class="font-mono">{p.address}</span>
						{#if p.battery}<span>Battery {p.battery}%</span>{/if}
						{#if p.intervalMs}<span>{p.intervalMs} ms</span>{/if}
					</div>
					{#if p.slot === null}
						<p class="text-app-muted mt-1 text-xs">
							Steam Controllers hold all four slots. Unpair one, then reboot the puck to give this controller a slot.
						</p>
					{:else if p.state === 'hold'}
						<p class="text-app-muted mt-1 text-xs">
							Stays disconnected until the controller has been off for 10 seconds, or until you press Connect.
						</p>
					{:else if p.error && p.state !== 'ready'}
						<p class="text-warning-700-300 mt-1 text-xs">{p.error}</p>
					{/if}
					<div class="mt-2 flex flex-wrap gap-2">
						{#if p.state === 'ready'}
							<button
								type="button"
								class="btn preset-tonal-surface btn-sm"
								title="Rumbles this controller briefly"
								onclick={() => act(XBT_ACTION.identify | p.index)}
							>
								Identify
							</button>
							<button
								type="button"
								class="btn preset-tonal-surface btn-sm"
								onclick={() => act(XBT_ACTION.disconnect | p.index)}
							>
								Disconnect
							</button>
						{:else if p.slot !== null && (p.state === 'hold' || p.state === 'off')}
							<button
								type="button"
								class="btn preset-tonal-surface btn-sm"
								disabled={xbox?.blocked}
								onclick={() => act(XBT_ACTION.connect | p.index)}
							>
								Connect
							</button>
						{/if}
						<button type="button" class="btn preset-tonal-error btn-sm" onclick={() => askUnpair(p)}>Unpair</button>
					</div>
				</li>
			{/each}
		</ul>
	{:else}
		<p class="text-app-muted text-sm">No Xbox controllers paired.</p>
	{/if}

	<div class="mt-3 flex flex-wrap items-center gap-2">
		{#if pairing}
			<button type="button" class="btn preset-tonal-surface btn-sm" onclick={() => act(XBT_ACTION.cancel)}>
				Cancel pairing
			</button>
		{:else}
			<!-- Not disabled at two pads: a controller that forgot the puck is paired again in place. -->
			<button
				type="button"
				class="btn preset-filled-primary-500 btn-sm"
				disabled={!ok || xbox?.blocked}
				onclick={() => act(XBT_ACTION.pair)}
			>
				<PlusIcon size={14} />
				{pads.length < XBT_PADS ? 'Pair controller' : 'Pair again'}
			</button>
		{/if}
		{#if pads.length === XBT_PADS}
			<button
				type="button"
				class="btn preset-tonal-surface btn-sm"
				title="Exchanges the slots of the two controllers"
				onclick={() => act(XBT_ACTION.swap)}
			>
				<ArrowUpDownIcon size={14} /> Swap order
			</button>
		{/if}
		<Toggle
			label="Reconnect automatically"
			checked={!!xbox?.auto}
			disabled={!ok}
			onChange={(on) => void device.setField(FIELD.xbtAuto, on ? 1 : 0)}
		/>
	</div>

	<div class="text-app-muted mt-2 text-xs" aria-live="polite">
		{#if xbox?.blocked}
			Paused in Joy-Con 2 mode, which uses the Bluetooth radio itself. They reconnect in any other mode.
		{:else if xbox?.pair.state === 'scanning'}
			Hold the pair button on top of the controller until the Xbox light blinks fast. {xbox.pair.secondsLeft} s left.
		{:else if xbox?.pair.state === 'linking'}
			Controller found, setting it up…
		{:else if xbox?.pair.state === 'done'}
			Controller paired.
		{:else if xbox?.pair.state === 'failed' && xbox.pair.error}
			<span class="text-warning-700-300">{xbox.pair.error}</span>
		{/if}
	</div>
</Panel>

<ConfirmDialog spec={confirming} onCancel={() => (confirming = null)} />
