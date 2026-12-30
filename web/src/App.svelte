<script lang="ts">
	import AppBar from '$lib/components/AppBar.svelte';
	import Rail from '$lib/components/Rail.svelte';
	import MonitorSidebar from '$lib/components/MonitorSidebar.svelte';
	import LogPanel from '$lib/panels/LogPanel.svelte';
	import CapturePanel from '$lib/panels/CapturePanel.svelte';
	import TrailPanel from '$lib/panels/TrailPanel.svelte';
	import UpdateModal from '$lib/components/UpdateModal.svelte';
	import Overview from '$lib/sections/Overview.svelte';
	import Modes from '$lib/sections/Modes.svelte';
	import Mapping from '$lib/sections/Mapping.svelte';
	import Feel from '$lib/sections/Feel.svelte';
	import Desktop from '$lib/sections/Desktop.svelte';
	import { ui, type SectionId } from '$lib/state/ui.svelte';
	import type { Component } from 'svelte';
	import { bleSupported, device, supported, usbSupported } from '$lib/state/device.svelte';
	import { pair } from '$lib/state/pair.svelte';
	import { rf } from '$lib/state/rf.svelte';
	import { xs } from '$lib/state/xs.svelte';
	import { buildXsBlob, buildXsReply } from '$lib/protocol/fixtures';
	import { logs } from '$lib/state/log.svelte';
	import ArrowLeftIcon from '@lucide/svelte/icons/arrow-left';
	import BluetoothIcon from '@lucide/svelte/icons/bluetooth';
	import TriangleAlertIcon from '@lucide/svelte/icons/triangle-alert';

	const EAGER = {
		overview: Overview,
		modes: Modes,
		mapping: Mapping,
		feel: Feel,
		desktop: Desktop,
	};

	/**
	 * Firmware (UF2 parsing, CRC, the release list), Diagnostics and the sniffer
	 * are occasional and carry most of the weight, so they are fetched the first
	 * time they are opened rather than on every page load.
	 */
	const LAZY: Record<string, () => Promise<{ default: Component }>> = {
		firmware: () => import('$lib/sections/Firmware.svelte'),
		diagnostics: () => import('$lib/sections/Diagnostics.svelte'),
		pairing: () => import('$lib/sections/Pairing.svelte'),
		sniffer: () => import('$lib/sections/Sniffer.svelte'),
	};

	const Current = $derived(EAGER[ui.section as keyof typeof EAGER]);

	/** Sections with nothing to show until a puck is attached. */
	const NEEDS_PUCK = new Set<SectionId>(['overview', 'modes', 'mapping', 'feel', 'desktop', 'firmware', 'diagnostics']);

	// One-shot bootstrap. In an $effect this would read and write the same state
	// and loop forever.
	const fixture = new URLSearchParams(location.search).get('fixture');
	if (fixture === 'dongle') {
		device.loadDongleFixture();
		logs.ok('loaded ReversePuck fixture (no device attached)');
	} else if (fixture === 'true') {
		device.loadFixture();
		logs.ok('loaded v17 fixture (no device attached)');
	} else if (fixture === 'xs') {
		device.loadFixture(buildXsBlob());
		xs.loadFixture(buildXsReply());
		logs.ok('loaded XS fixture (no device attached)');
	} else if (supported) {
		device.init();
		// The RF card refreshes its own 0xAD frames off the status-blob poll.
		rf.attach();
		// WebHID devices re-attach from browser memory on load and on hot-plug;
		// the clone stash survives reloads between the read and write steps.
		pair.init();
		pair.loadCloneRecs();
	}
	ui.listenToHash();
	const openFlashTab = () => {
		if (location.hash === '#flash') xs.group = 'firmware';
	};
	openFlashTab();
	window.addEventListener('hashchange', openFlashTab);

	// A board in its bootloader is not connected, so this tab of the Xbox Series
	// settings has to stay when the puck goes away.
	const flashOnly = $derived(!device.connected && ui.section === 'mapping' && xs.group === 'firmware');
	function openFlash() {
		xs.group = 'firmware';
		ui.go('mapping');
	}

	// The Firmware section is not offered over Bluetooth; leave it if the
	// panel moves onto Bluetooth while it is showing.
	$effect(() => {
		if (device.hideUsbOnly && ui.section === 'firmware') ui.go('overview');
	});
</script>

<div class="bg-app-bg text-app-strong flex h-screen flex-col overflow-hidden">
	<AppBar />

	{#if !supported}
		<div class="flex flex-1 items-center justify-center p-8">
			<div class="max-w-md text-center">
				<h1 class="mb-2 text-lg font-semibold">This browser can't talk to the puck</h1>
				<p class="text-app-muted text-sm">
					The panel needs WebUSB or Web Bluetooth, which are available in Chrome and Edge. Firefox and Safari implement
					neither.
				</p>
			</div>
		</div>
	{:else}
		<div class="flex min-h-0 flex-1 flex-col lg:flex-row">
			<!-- The rail stays available with no puck attached: the sniffer is a
			     separate board and must be reachable on its own. -->
			<Rail />
			<!-- relative: the hidden inputs of the switches are absolutely positioned and
			     would otherwise stretch the page itself to the height of the section. -->
			<main class="relative min-w-0 flex-1 overflow-y-auto p-3 sm:p-4">
				<div class="mx-auto max-w-[1600px]">
					{#if flashOnly}
						<button type="button" class="btn preset-tonal-surface btn-sm mb-4" onclick={() => (xs.group = 'buttons')}>
							<ArrowLeftIcon size={14} /> Back to connecting
						</button>
						{#await import('$lib/sections/XsFlash.svelte')}
							<p class="text-app-muted p-6 text-sm">Loading…</p>
						{:then mod}
							<mod.default />
						{:catch err}
							<p class="text-error-700-300 p-6 text-sm">Could not load this section: {err.message}</p>
						{/await}
					{:else if device.connected || !NEEDS_PUCK.has(ui.section)}
						<!--
							Keyed on the section so moving away from a broken one clears
							the error. Without a boundary a single render failure blanks
							the whole panel silently, which is the worst way for a tool
							you reach for when hardware is already misbehaving to fail.
						-->
						{#key ui.section}
							<svelte:boundary onerror={(e) => logs.error(`section "${ui.section}" failed: ${(e as Error).message}`)}>
								{#if Current}
									<Current />
								{:else}
									{#await LAZY[ui.section]()}
										<p class="text-app-muted p-6 text-sm">Loading…</p>
									{:then mod}
										<mod.default />
									{:catch err}
										<p class="text-error-700-300 p-6 text-sm">Could not load this section: {err.message}</p>
									{/await}
								{/if}

								{#snippet failed(error, reset)}
									<div class="border-error-500 bg-error-500/10 rounded-container border p-4">
										<h2 class="text-error-700-300 flex items-center gap-2 text-sm font-semibold">
											<TriangleAlertIcon size={16} /> This section failed to render
										</h2>
										<p class="text-app-muted mt-1 text-xs">
											The rest of the panel still works, and the device connection is unaffected. The error is in the
											log.
										</p>
										<pre
											class="bg-app-well border-app-line rounded-base mt-2 overflow-auto border p-2 font-mono text-xs">{(
												error as Error
											).message}</pre>
										<button type="button" class="btn preset-tonal-surface btn-sm mt-3" onclick={reset}>
											Try again
										</button>
									</div>
								{/snippet}
							</svelte:boundary>
						{/key}
					{:else}
						<div class="flex flex-col items-center justify-center py-24 text-center">
							<h1 class="mb-2 text-lg font-semibold">Connect your puck</h1>
							<p class="text-app-muted mb-4 max-w-lg text-sm">
								First connect uses the Chrome/Edge device picker; reconnects are automatic. If the picker is empty, quit
								any app holding the device or replug.
							</p>
							<div class="flex flex-wrap items-center justify-center gap-2">
								{#if usbSupported}
									<button type="button" class="btn preset-filled-primary-500" onclick={() => device.connect()}>
										{device.conn === 'connecting' ? 'Connecting…' : 'Connect'}
									</button>
								{/if}
								{#if bleSupported}
									<button
										type="button"
										class="btn flex items-center gap-1.5 {usbSupported
											? 'preset-tonal-primary'
											: 'preset-filled-primary-500'}"
										onclick={() => device.connectBle()}
									>
										<BluetoothIcon size={16} /> Connect over Bluetooth
									</button>
								{/if}
							</div>
							{#if device.bleProblem}
								<p class="text-error-700-300 mt-3 max-w-lg text-sm" role="alert">{device.bleProblem}</p>
							{/if}
							{#if bleSupported}
								<p class="text-app-muted mt-3 max-w-lg text-xs">
									Bluetooth reaches a puck that is plugged into something else — a console, a dock, a TV. It is off
									until you enable <strong>Bluetooth access</strong> on the Overview page over USB once.
								</p>
							{/if}
							<p class="text-app-muted mt-4 max-w-lg text-xs">
								On Linux, a puck that stays "disconnected" after the picker is usually a udev permissions issue — see <a
									class="text-primary-700-300 hover:underline"
									href="./WEBUSB_LINUX.md">WEBUSB_LINUX.md</a
								>.
							</p>
							<p class="text-app-muted mt-6 text-xs">
								Board in its bootloader?
								<button type="button" class="text-primary-700-300 underline" onclick={openFlash}>
									Flash the XS firmware
								</button>, browser flags and wiring included.
							</p>
							{#if ui.section !== 'sniffer'}
								<p class="text-app-muted mt-6 text-xs">
									Using the RF sniffer instead? It's a separate board —
									<button type="button" class="text-primary-700-300 underline" onclick={() => ui.go('sniffer')}>
										open the sniffer
									</button>.
								</p>
							{/if}
						</div>
					{/if}
				</div>
			</main>
			{#if ui.monitorOpen && device.connected && !device.isDongle && ui.section !== 'sniffer'}
				<MonitorSidebar />
			{/if}
		</div>
	{/if}

	<LogPanel />
	<CapturePanel />
	<TrailPanel />
	<UpdateModal />
</div>
