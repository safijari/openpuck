<script lang="ts">
	import CopyIcon from '@lucide/svelte/icons/copy';
	import DownloadIcon from '@lucide/svelte/icons/download';
	import ZapIcon from '@lucide/svelte/icons/zap';
	import { device } from '$lib/state/device.svelte';
	import { canFlash, xsflash } from '$lib/state/xsflash.svelte';
	import { versionState, type XsBoard } from '$lib/protocol/xsflash';
	import { xs } from '$lib/state/xs.svelte';
	import { untrack } from 'svelte';
	import Panel from '$lib/components/Panel.svelte';
	import InfoPopover from '$lib/components/InfoPopover.svelte';

	const BOARDS: { id: XsBoard; name: string; role: string; drive: string; choose: string; steps: string[] }[] = [
		{
			id: 'nrf52840',
			name: 'nRF52840',
			role: 'The puck: radio, settings, the controller the console sees.',
			drive: 'XIAO-SENSE',
			choose: 'XIAO nRF52840',
			steps: ['Plug the nRF52840 into this computer.', 'Press its reset button twice, quickly.'],
		},
		{
			id: 'rp2040',
			name: 'RP2040',
			role: 'The bridge to the Xbox controller that signs in.',
			drive: 'RPI-RP2',
			choose: 'RP2 Boot',
			steps: [
				'Unplug the nRF52840 and the Xbox controller. Never power both boards by USB at once.',
				'Hold the B (BOOT) button and plug the RP2040 into this computer.',
			],
		},
	];

	const fmt = (time: number) =>
		new Date(time * 1000).toLocaleString(undefined, { dateStyle: 'medium', timeStyle: 'short' });

	// The trigger applies the rule to a board that is already plugged in.
	const UDEV = [
		`echo 'SUBSYSTEM=="usb", ATTRS{idVendor}=="2e8a", ATTRS{idProduct}=="0003", TAG+="uaccess"' | sudo tee /etc/udev/rules.d/60-rp2040-boot.rules`,
		'sudo udevadm control --reload',
		'sudo udevadm trigger --action=add --subsystem-match=usb --attr-match=idVendor=2e8a',
	].join('\n');

	const WIRES = [
		['5V', '5V', 'power for the RP2040 and the Xbox controller'],
		['GND', 'GND', ''],
		['D6', 'D6', 'data to the nRF52840'],
		['D7', 'D7', 'data to the RP2040'],
	];

	const LEDS = [
		['nRF52840', 'red, blinking', 'no answer from the RP2040'],
		['nRF52840', 'red', 'no Xbox controller started'],
		['nRF52840', 'blue', 'Xbox controller ready'],
		['nRF52840', 'green', 'signed in to the console'],
		['RP2040', 'blue, blinking', 'Xbox controller found, starting'],
		['RP2040', 'blue', 'Xbox controller started'],
	];

	// Pages may not link to browser-internal addresses, so these are for copying.
	const FLAGS = [
		['Brave, every system and Android', ['brave://flags/#brave-web-bluetooth-api']],
		['Brave on Linux, in addition', ['brave://flags/#enable-experimental-web-platform-features']],
		['Chrome on Linux', ['chrome://flags/#enable-experimental-web-platform-features']],
		['Edge on Linux', ['edge://flags/#enable-experimental-web-platform-features']],
		['Chrome and Edge on Windows, macOS, Android', []],
	] as const;

	let copied = $state(false);
	async function copyRule() {
		try {
			await navigator.clipboard.writeText(UDEV);
			copied = true;
			setTimeout(() => (copied = false), 2000);
		} catch {
			// The text can still be selected by hand.
		}
	}

	void xsflash.load();

	// The boards report their own version while the puck is connected.
	$effect(() => {
		if (!xs.capable) return;
		untrack(() => void xs.load(true));
		const id = setInterval(() => xs.maybeRefresh(), 1000);
		return () => clearInterval(id);
	});

	/** What the version line of a board says; `installed` null = nothing known. */
	function version(board: XsBoard): { installed: string; verdict: string; tone: 'ok' | 'warn' | 'muted' } {
		const offered = xsflash.builds?.[board];
		const unknown = (installed: string) => ({ installed, verdict: '', tone: 'muted' as const });
		if (!device.connected) return unknown('connect the puck to see it');
		if (!xs.capable) return unknown('the connected puck does not run the XS firmware');
		if (!xs.reply || !offered) return unknown('reading…');
		if (board === 'rp2040' && !xs.reply.bridgeAlive) return unknown('the RP2040 does not answer');
		const stamp = xs.reply.builds[board];
		// The nRF52840 passes the RP2040's version on, so an old one hides it.
		if (board === 'rp2040' && !stamp && !xs.reply.builds.nrf52840) return unknown('update the nRF52840 first');
		const installed = stamp ? `${fmt(stamp.time)} · ${hex(stamp.id)}` : 'an older build without a version';
		switch (versionState(stamp, offered)) {
			case 'current':
				return { installed, verdict: 'Up to date, nothing to flash', tone: 'ok' };
			case 'newer':
				return { installed, verdict: 'Newer than the build on this page', tone: 'ok' };
			default:
				return { installed, verdict: 'Update available', tone: 'warn' };
		}
	}
	const hex = (id: number) => id.toString(16).padStart(8, '0');
</script>

{#if xsflash.error}
	<p class="text-error-700-300 mb-4 text-sm" role="alert">{xsflash.error}</p>
{/if}

<div class="grid items-start gap-4 autofit-[340px]">
	{#each BOARDS as b (b.id)}
		{@const build = xsflash.builds?.[b.id]}
		{@const ver = version(b.id)}
		{@const msg = xsflash.message?.board === b.id ? xsflash.message : null}
		<Panel title={b.name}>
			{#snippet info()}
				<InfoPopover title={b.name}>
					{b.role} Settings and pairings stay. If the versions of the two boards differ, the Bridge panel in Mapping says
					which one to update.
				</InfoPopover>
			{/snippet}

			<p class="text-app-muted text-sm">{b.role}</p>
			<dl class="bg-app-well rounded-base mt-3 grid grid-cols-[auto_1fr] gap-x-3 gap-y-1 p-3 text-sm">
				<dt class="text-app-muted">Installed</dt>
				<dd>{ver.installed}</dd>
				<dt class="text-app-muted">Newest</dt>
				<dd>{build ? `${fmt(build.time)} · ${build.id}` : '—'}</dd>
				{#if ver.verdict}
					<dd class="col-span-2 font-semibold {ver.tone === 'ok' ? 'text-success-700-300' : 'text-warning-700-300'}">
						{ver.verdict}
					</dd>
				{/if}
			</dl>
			<ol class="mt-3 list-decimal space-y-1.5 pl-5 text-sm">
				{#each b.steps as step (step)}<li>{step}</li>{/each}
				<li>
					{#if canFlash[b.id]}
						Click the button and choose <strong>{b.choose}</strong>.
					{:else}
						Click the button and copy the downloaded file onto the drive <strong class="font-mono">{b.drive}</strong>.
					{/if}
				</li>
			</ol>

			<div class="mt-4 flex flex-wrap items-center gap-2">
				{#if canFlash[b.id]}
					<button
						type="button"
						class="btn preset-filled-primary-500 flex items-center gap-1.5"
						disabled={!build || !!xsflash.busy}
						onclick={() => xsflash.flash(b.id)}
					>
						<ZapIcon size={16} /> Flash {b.name}
					</button>
				{/if}
				{#if build}
					<a
						class="btn flex items-center gap-1.5 {canFlash[b.id]
							? 'preset-tonal-surface'
							: 'preset-filled-primary-500'}"
						href={xsflash.url(b.id)}
						download={build.file}
					>
						<DownloadIcon size={16} />
						{canFlash[b.id] ? 'Download .uf2' : `Download for ${b.name}`}
					</a>
				{/if}
			</div>

			{#if msg}
				<p
					class="mt-3 text-sm {msg.ok === null
						? 'text-app-muted'
						: msg.ok
							? 'text-success-700-300'
							: 'text-error-700-300'}"
					role="status"
				>
					{msg.text}
				</p>
			{/if}
		</Panel>
	{/each}
</div>

<div class="mt-4 grid items-start gap-4 autofit-[340px]">
	<Panel title="Linux: once for the RP2040">
		<p class="text-sm">
			Without this rule the browser may not open the RP2040 and the button reports an error. Run it in a terminal, then
			click <strong>Flash RP2040</strong> again:
		</p>
		<pre
			class="bg-app-well border-app-line rounded-base mt-3 overflow-x-auto border p-2 font-mono text-xs select-all">{UDEV}</pre>
		<button type="button" class="btn preset-tonal-surface mt-3 flex items-center gap-1.5" onclick={copyRule}>
			<CopyIcon size={16} />
			{copied ? 'Copied' : 'Copy'}
		</button>
		<p class="text-app-muted mt-3 text-xs">
			The nRF52840 needs no rule, but your user has to be allowed to use serial ports: group <code>uucp</code> on Arch,
			<code>dialout</code> on Debian, Ubuntu and Fedora.
		</p>
	</Panel>

	<Panel title="After flashing">
		<ul class="list-disc space-y-1.5 pl-5 text-sm">
			<li>Settings, profiles and pairings stay.</li>
			<li>
				Connect the puck, over USB or Bluetooth, to see whether a board needs an update. Most only concern the nRF52840.
			</li>
			<li>Unplug the RP2040 from the computer before the nRF52840 goes into the console.</li>
			<li>Reload this page with Ctrl+Shift+R if a new setting is missing.</li>
		</ul>
		<table class="mt-4 w-full text-left text-sm">
			<caption class="text-app-muted mb-1 text-left text-xs">Status lights</caption>
			<tbody>
				{#each LEDS as [board, light, meaning] (board + light)}
					<tr class="border-app-line border-t">
						<td class="py-1.5 pr-3">{board}</td>
						<td class="py-1.5 pr-3">{light}</td>
						<td class="text-app-muted py-1.5">{meaning}</td>
					</tr>
				{/each}
			</tbody>
		</table>
	</Panel>

	<Panel title="Wiring">
		<table class="w-full text-left text-sm">
			<thead class="text-app-muted text-xs">
				<tr><th class="py-1 pr-3">nRF52840</th><th class="py-1 pr-3">RP2040</th><th class="py-1"></th></tr>
			</thead>
			<tbody>
				{#each WIRES as [nrf, rp, use] (nrf)}
					<tr class="border-app-line border-t">
						<td class="py-1.5 pr-3 font-mono">{nrf}</td>
						<td class="py-1.5 pr-3 font-mono">{rp}</td>
						<td class="text-app-muted py-1.5">{use}</td>
					</tr>
				{/each}
			</tbody>
		</table>
		<p class="mt-3 text-sm">
			Leave 3V3 unconnected. The nRF52840 plugs into the console, the Xbox controller into the RP2040 through an OTG
			adapter. Never plug both boards into USB power at once.
		</p>
	</Panel>

	<Panel title="Browser flags">
		<p class="text-sm">
			Flashing and the USB connection need no flags. <strong>Connect over Bluetooth</strong> does in some browsers:
			paste the address into the address bar, choose <strong>Enabled</strong> and restart the browser.
		</p>
		<dl class="mt-3 space-y-2.5 text-sm">
			{#each FLAGS as [browser, flags] (browser)}
				<div>
					<dt>{browser}</dt>
					{#each flags as flag (flag)}
						<dd class="text-secondary-700-300 mt-0.5 font-mono text-xs break-all select-all">{flag}</dd>
					{:else}
						<dd class="text-app-muted mt-0.5 text-xs">nothing to set</dd>
					{/each}
				</div>
			{/each}
		</dl>
		<p class="text-app-muted mt-3 text-xs">
			Bluetooth does not work in Firefox, Safari or any browser on an iPhone. The page has to be opened over https or
			from localhost. The File System Access flag is not needed.
		</p>
	</Panel>

	<Panel title="If it does not work">
		<ul class="list-disc space-y-1.5 pl-5 text-sm">
			<li>
				<strong>No flash button:</strong> flashing from the page needs Chrome, Edge or Brave on a computer.
			</li>
			<li>
				<strong>The board is not in the list:</strong> it is not in its bootloader. Repeat the reset or BOOT step; the cable
				has to carry data.
			</li>
			<li>
				<strong>The nRF52840 refuses the image:</strong> open <code>INFO_UF2.TXT</code> on its drive. These builds need
				SoftDevice S140 7.x; for 6.1.1 build with <code>make xs-nrf XS_SD=6</code>.
			</li>
			<li>
				<strong>Writing stopped halfway:</strong> put the board in its bootloader again and repeat. The bootloader itself
				is not overwritten.
			</li>
			<li>
				<strong>By hand:</strong> download the .uf2 and copy it onto the drive XIAO-SENSE (nRF52840) or RPI-RP2 (RP2040).
			</li>
		</ul>
	</Panel>
</div>
