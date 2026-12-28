<script lang="ts">
	import DownloadIcon from '@lucide/svelte/icons/download';
	import UploadIcon from '@lucide/svelte/icons/upload';
	import { device } from '$lib/state/device.svelte';
	import { bondedCount, parseBackup, type Backup } from '$lib/protocol/backup';
	import { logs } from '$lib/state/log.svelte';
	import ConfirmDialog, { type ConfirmSpec } from '$lib/components/ConfirmDialog.svelte';
	import XboxControllers from '$lib/sections/XboxControllers.svelte';
	import PairedPucks from '$lib/sections/PairedPucks.svelte';
	import Panel from '$lib/components/Panel.svelte';
	import Stat from '$lib/components/Stat.svelte';
	import InfoPopover from '$lib/components/InfoPopover.svelte';
	import GateBadge from '$lib/components/GateBadge.svelte';
	import Toggle from '$lib/components/Toggle.svelte';
	import { FIELD } from '$lib/protocol/fields';

	const status = $derived(device.status);

	let fileInput = $state<HTMLInputElement | null>(null);
	let confirming = $state<ConfirmSpec | null>(null);

	const ble = $derived(status?.ble);
	const bleState = $derived.by(() => {
		if (!ble?.enabled) return { text: 'off', tone: 'none' as const };
		if (ble.blocked) return { text: 'paused', tone: 'warn' as const };
		if (ble.linked) return { text: `connected · ${ble.intervalMs} ms`, tone: 'up' as const };
		if (ble.running) return { text: 'advertising', tone: 'up' as const };
		return { text: 'starting', tone: 'none' as const };
	});

	function setBle(next: boolean) {
		if (next) {
			confirming = {
				title: 'Turn on Bluetooth access?',
				body: [
					'The puck will advertise over Bluetooth LE and accept this panel from any nearby browser — no cable, and no pairing or password.',
					'Anyone in radio range (roughly the same room) can then change settings, switch modes and export the controller pairings. Leave it off where that matters.',
					'Firmware updates, DFU and erase stay USB-only.',
				],
				confirmLabel: 'Turn on',
				onConfirm: () => void device.setField(FIELD.bleConsole, 1),
			};
		} else if (device.overBle) {
			confirming = {
				title: 'Turn off Bluetooth access?',
				body: [
					'You are connected over Bluetooth, so this ends the session immediately.',
					'Turning it back on needs a USB connection.',
				],
				confirmLabel: 'Turn off',
				danger: true,
				onConfirm: () => void device.setField(FIELD.bleConsole, 0),
			};
		} else {
			void device.setField(FIELD.bleConsole, 0);
		}
	}

	async function pickBackup(f: File | undefined) {
		if (!f) return;
		let backup: Backup;
		try {
			backup = parseBackup(await f.text());
		} catch (e) {
			logs.error(`import: ${(e as Error).message}`);
			return;
		}
		// The panel only talks to the puck you last connected, and a restore is
		// irreversible on the target -- so name the serial being written to.
		confirming = {
			title: 'Restore onto the connected puck?',
			body: [
				`Target: serial ${device.serial || '?'}.`,
				'Make sure this is the TARGET puck, not the one you exported from.',
				`This OVERWRITES its ${bondedCount(backup)} controller pairing(s) and ALL settings, then reboots it.`,
				'Result: any controller paired to the original puck will connect to this one with no re-pairing.',
			],
			confirmLabel: 'Restore',
			danger: true,
			onConfirm: () => void device.importBackup(backup),
		};
	}
</script>

{#if device.isDongle}
	<div class="mb-4"><PairedPucks /></div>
{/if}

<div class="grid gap-4 autofit-[340px]">
	{#if !device.isDongle}
		<Panel title="Version">
			{#snippet info()}
				<InfoPopover title="Version">
					This section reflects the connected puck. Reconnect after flashing or changing modes to verify what is
					currently running.
				</InfoPopover>
			{/snippet}
			<div class="grid grid-cols-2 gap-2">
				<Stat label="Firmware build" value={status?.build.id} />
				<Stat label="Status protocol" value={status ? `v${status.protocol}` : null} />
				<Stat
					label="Git tree"
					value={status ? (status.build.dirty ? 'dirty' : 'clean') : null}
					tone={status ? (status.build.dirty ? 'warn' : 'up') : 'none'}
				/>
				{#if !device.hideUsbOnly}
					<Stat
						label="Panel update"
						value={status ? (status.caps.panelUpdate ? 'supported' : 'manual UF2 only') : null}
						tone={status && !status.caps.panelUpdate ? 'warn' : 'none'}
					/>
				{/if}
			</div>
		</Panel>
	{/if}

	{#if !device.isDongle}
		<Panel title="Bluetooth access">
			{#snippet info()}
				<InfoPopover title="Bluetooth access">
					Lets this panel reach the puck over Bluetooth LE — from a laptop or an Android phone — while it stays plugged
					into a console or dock. Controllers keep working while you are connected: the puck fits their radio polls
					between the Bluetooth packets. The link has no pairing or encryption, so it is off by default. Not available
					in Joy-Con 2 mode, which uses the Bluetooth radio itself.
				</InfoPopover>
			{/snippet}
			{#snippet actions()}
				<GateBadge ok={status?.caps.bleConsole} requires="v25" />
			{/snippet}
			<div class="grid grid-cols-2 items-center gap-2">
				<Toggle
					label="Allow Bluetooth"
					checked={!!ble?.enabled}
					disabled={!status?.caps.bleConsole}
					onChange={setBle}
				/>
				<Stat label="State" value={status?.caps.bleConsole ? bleState.text : null} tone={bleState.tone} />
			</div>
			{#if ble?.blocked}
				<p class="text-app-muted mt-2 text-xs">
					Paused while the puck's Bluetooth radio is acting as a Joy-Con 2. It resumes in any other mode.
				</p>
			{:else if ble?.enabled && !device.overBle}
				<p class="text-app-muted mt-2 text-xs">Use the Bluetooth button in the top bar to connect without the cable.</p>
			{/if}
		</Panel>
	{/if}

	{#if !device.isDongle}
		<XboxControllers />
	{/if}

	{#if !device.isDongle}
		<Panel title="Backup &amp; clone">
			{#snippet info()}
				<InfoPopover title="Backup &amp; clone">
					Save this puck's controller pairings <em>and</em> every setting to a file, then restore them onto another puck.
					The other puck becomes a clone — any controller paired to this one connects to it with no re-pairing. Import overwrites
					all pairings and settings on the connected puck, then reboots it.
				</InfoPopover>
			{/snippet}
			<input
				bind:this={fileInput}
				type="file"
				accept="application/json,.json"
				class="hidden"
				onchange={(e) => {
					pickBackup(e.currentTarget.files?.[0]);
					e.currentTarget.value = '';
				}}
			/>
			<div class="flex flex-wrap gap-2">
				<button
					type="button"
					class="btn preset-filled-primary-500 btn-sm flex items-center gap-1.5"
					disabled={!device.connected || device.busy.backup}
					onclick={() => device.exportBackup()}
				>
					<DownloadIcon size={14} /> Export to file…
				</button>
				<button
					type="button"
					class="btn preset-tonal-surface btn-sm flex items-center gap-1.5"
					disabled={!device.connected || device.busy.backup}
					onclick={() => fileInput?.click()}
				>
					<UploadIcon size={14} /> Import from file…
				</button>
			</div>
			<p class="text-app-muted mt-2 text-xs">
				Tip: pair every controller to one puck, export once, then import onto each spare.
			</p>
		</Panel>
	{/if}
</div>

<ConfirmDialog spec={confirming} onCancel={() => (confirming = null)} />
