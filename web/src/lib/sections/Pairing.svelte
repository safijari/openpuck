<script lang="ts">
	import PlusIcon from '@lucide/svelte/icons/plus';
	import RefreshCwIcon from '@lucide/svelte/icons/refresh-cw';
	import { PANEL_PUCK, pair, type PairCtrl, type PairPlan, type PairPuck } from '$lib/state/pair.svelte';
	import { recKeyHex, recName } from '$lib/protocol/hid';
	import { hexEnc } from '$lib/protocol/backup';
	import { device } from '$lib/state/device.svelte';
	import { ui } from '$lib/state/ui.svelte';
	import Panel from '$lib/components/Panel.svelte';
	import InfoPopover from '$lib/components/InfoPopover.svelte';
	import ConfirmDialog, { type ConfirmSpec } from '$lib/components/ConfirmDialog.svelte';

	const m = $derived(pair.model);
	const selPk = $derived(pair.formPuck ? pair.puckById(+pair.formPuck) : undefined);
	const viaPanel = $derived(pair.formPuck === PANEL_PUCK && pair.panelPuckOffered);
	// With no WebHID puck to choose, the panel-connected one is the only target.
	$effect(() => {
		if (!pair.formPuck && !m.pucks.length && pair.panelPuckOffered) pair.formPuck = PANEL_PUCK;
	});
	// The panel-link puck has no WebHID rows to read its slots from.
	$effect(() => {
		if (viaPanel) void pair.refreshPanelSlots();
	});
	const selC = $derived(pair.formCtrl ? pair.ctrlById(+pair.formCtrl) : undefined);
	let confirming = $state<ConfirmSpec | null>(null);
	/** An open inline rename editor, keyed by puck/ctrl id + slot. */
	let renaming = $state<{ kind: 'puck' | 'ctrl'; id: number; slot: number; name: string } | null>(null);

	function hexOf(b: number[]) {
		return hexEnc(b);
	}

	// ---- confirm dialogs (the old panel used window.confirm; a dialog keeps the
	// browser responsive -- these writes ride the same USB/HID bus as the poll) ----

	async function askPair() {
		const r = await pair.planPair();
		if ('error' in r) {
			pair.statusText = r.error;
			return;
		}
		const p = r.plan as PairPlan;
		confirming = {
			title: `Pair ${p.c.serial || '(unknown serial)'} to ${pair.puckLabel(p.pk)}?`,
			body: [
				`Puck slot ${p.slot} · controller slot ${p.cslot + 1}${p.wireless ? ` (wireless, via ${pair.puckLabel(p.pk)})` : ' (over USB)'}.`,
				`Controller name: ${p.cname || '(none)'} · Puck name: ${p.pname || '(none)'}`,
				`Pairing key: ${hexOf(p.key)} (random)`,
				'The puck stores the pairing, the controller stores it back, then the controller reboots into wireless.' +
					(p.wireless ? '' : ' Keep the controller plugged in until it finishes.'),
				...(p.viaPanel
					? ['The puck reboots to save the pairing, so this panel drops for a few seconds and reconnects on its own.']
					: []),
			],
			confirmLabel: 'Pair',
			onConfirm: () => void pair.doPair(p),
		};
	}

	function askUnpairPuckSlot(pk: PairPuck, i: number) {
		const rec = pk.ifaces[i].rec;
		confirming = {
			title: `Unpair ${pair.puckLabel(pk)} slot ${i} (${recName(rec) || 'empty'})?`,
			body: [
				'This clears the PUCK\u2019s side only \u2014 the controller still remembers this puck. Unpair it on the controller too to forget it completely.',
			],
			confirmLabel: 'Unpair',
			danger: true,
			onConfirm: () => void pair.unpairPuckSlot(pk.id, i),
		};
	}

	function askUnpairCtrlSlot(c: PairCtrl, i: number) {
		confirming = {
			title: `Unpair controller slot ${i + 1} (${recName(c.slots[i]) || 'empty'})?`,
			body: [
				'This clears the CONTROLLER\u2019s side only \u2014 the puck still lists this controller. Unpair it on the puck too to forget it completely.',
			],
			confirmLabel: 'Unpair',
			danger: true,
			onConfirm: () => void pair.unpairCtrlSlot(c.id, i),
		};
	}

	function askSwapCtrlSlot(c: PairCtrl, from: number) {
		const to = 1 - from;
		const b = c.slots[to];
		confirming = {
			title: `Move controller slot ${from + 1} (${recName(c.slots[from]) || 'empty'}) to slot ${to + 1}?`,
			body: [
				`The two controller bond slots swap places${b ? ` (slot ${to + 1}, ${recName(b) || 'unnamed'}, moves to slot ${from + 1})` : ''}.`,
				'The controller applies this on its next connection \u2014 reboot it afterwards to take effect immediately.',
			],
			confirmLabel: 'Move',
			onConfirm: () => void pair.swapCtrlSlots(c.id, from),
		};
	}

	function askRebootCtrl(c: PairCtrl) {
		confirming = {
			title: `Reboot controller ${c.serial || '?'}?`,
			body: [
				`It drops its connection and comes back ${c.via ? 'on the air' : 'over USB'}${c.active >= 0 ? ` (slot ${c.active + 1} selected)` : ''}.`,
			],
			confirmLabel: 'Reboot',
			onConfirm: () => void pair.rebootCtrl(c.id),
		};
	}

	async function askCloneWrite() {
		const r = await pair.planCloneWrite();
		if (!r.ok) {
			pair.statusText = r.reason;
			return;
		}
		confirming = {
			title: `Copy ${r.plan.todo.length} controller pairing(s) onto the connected OpenPuck?`,
			body: [
				`Serial ${r.plan.serial}. Existing pairings and settings are kept. The OpenPuck reboots afterwards.`,
				'Keep the official puck unplugged while using this one: with both powered, they compete for the same controller.',
			],
			confirmLabel: 'Write pairings',
			onConfirm: () => void pair.doCloneWrite(r.plan),
		};
	}

	function startRename(kind: 'puck' | 'ctrl', id: number, slot: number, current: string) {
		renaming = { kind, id, slot, name: current };
	}

	function commitRename() {
		if (!renaming) return;
		const { kind, id, slot, name } = renaming;
		renaming = null;
		if (kind === 'puck') void pair.renamePuckSlot(id, slot, name);
		else void pair.renameCtrlSlot(id, slot, name);
	}
</script>

<div class="space-y-4">
	<Panel title="Pairing & controller management">
		{#snippet info()}
			<InfoPopover title="What this page can drive">
				The puck must be in <strong>Steam mode</strong> (back-4 + A gets you there). A controller already connected
				wirelessly can be managed <em>through</em> the puck it sits on — official puck or OpenPuck — or plug it in over
				USB instead. The command channel (feature reports on the vendor 0xFF00 collection) is byte-identical across
				Valve puck, OpenPuck and Steam Machine receiver. ReversePuck dongles are managed in their <em>Paired pucks</em>
				card, not here. <strong>macOS:</strong> Chrome needs
				<em>System Settings → Privacy & Security → Input Monitoring</em> (the puck's interfaces include a keyboard; the page
				only ever uses the vendor channel).
			</InfoPopover>
		{/snippet}
		<p class="text-app-muted text-sm">
			Pair a Steam Controller to a <strong>Valve puck</strong>, an <strong>OpenPuck</strong>, or both — then name,
			reorder or forget the pairings from the same screen. No Steam software required: this drives the same pairing
			commands Steam uses, over WebHID. Devices added before a reload re-attach on their own.
		</p>
		<p class="text-app-muted mt-2 text-sm">
			Xbox controllers pair in the <strong>Xbox controllers</strong> card on the
			<button type="button" class="text-primary-700-300 underline" onclick={() => ui.go('overview')}
				>Overview page</button
			>.
		</p>
	</Panel>

	<Panel title="Pucks">
		{#snippet actions()}
			<button
				type="button"
				class="btn preset-filled-primary-500 btn-sm"
				disabled={pair.busy}
				onclick={() => void pair.addPuck()}
			>
				<PlusIcon size={14} /> Add puck…
			</button>
			<button
				type="button"
				class="btn preset-tonal-surface btn-sm"
				disabled={pair.busy}
				onclick={() => void pair.refreshAll()}
			>
				<RefreshCwIcon size={14} /> Refresh all
			</button>
		{/snippet}
		{#snippet info()}
			<InfoPopover title="Adding pucks">
				The browser dialog lists every plugged-in puck; Valve puck, OpenPuck and Steam Machine receiver look identical,
				so with two pucks plugged in, pick the right one (the log tells you if you grabbed the one the panel is already
				talking to over WebUSB).
			</InfoPopover>
		{/snippet}

		{#if !m.pucks.length}
			<p class="text-app-muted text-sm">
				No pucks added yet — "Add puck…" picks a Valve puck, OpenPuck or Steam Machine receiver over WebHID. Works
				alongside the WebUSB session.
				{#if device.connected && !device.isDongle}
					The panel is talking to <strong>{device.serial || 'a puck'}</strong> over WebUSB right now — click "Add puck…" and
					pick that same puck in the dialog; a controller connected to it wirelessly then shows up below on its own.
				{/if}
			</p>
		{/if}
		<div class="border-app-line divide-app-line divide-y rounded-base border">
			{#each m.pucks as pk (pk.id)}
				{@const used = pk.ifaces.filter((f) => f.rec).length}
				{@const free = pk.ifaces.length - used}
				<div class="px-3 py-2">
					<div class="flex flex-wrap items-center gap-2">
						<span
							class="rounded-full px-2 py-0.5 text-[10px] font-semibold {pk.linked.length
								? 'bg-success-100-900 text-success-700-300'
								: 'bg-app-hover text-app-muted'}"
							title={pk.linked.length ? `${pk.linked.length} slot link(s) up` : 'no controller linked'}
						>
							{pk.linked.length ? `${pk.linked.length} live` : 'idle'}
						</span>
						<span
							class="rounded-full px-2 py-0.5 text-[10px] font-semibold {free
								? 'bg-primary-500/15 text-primary-700-300'
								: 'bg-app-hover text-app-muted'}"
							title="puck bond slots in use"
						>
							{used}/{pk.ifaces.length} paired{free ? ` · ${free} free` : ' · full'}
						</span>
						<div class="min-w-0 flex-1">
							<div class="truncate text-sm font-semibold">
								{pk.kind || 'puck'}{pk.serial ? ` · ${pk.serial}` : ''}
							</div>
							<div class="text-app-muted text-xs">names live in each slot record's serial field</div>
						</div>
						<button
							type="button"
							class="btn preset-tonal-surface btn-sm"
							disabled={pair.busy}
							onclick={() => void pair.refreshPuckRow(pk.id)}
						>
							Refresh
						</button>
						<button type="button" class="btn preset-tonal-error btn-sm" onclick={() => pair.removePuck(pk.id)}>
							Remove
						</button>
					</div>
					{#each pk.ifaces as f, i (i)}
						<div class="border-app-line-soft mt-1.5 ml-2 flex flex-wrap items-center gap-2 border-l pl-3">
							{#if pk.linked.includes(i)}
								<span
									class="bg-success-100-900 text-success-700-300 rounded-full px-1.5 py-0.5 text-[10px] font-semibold"
									>live</span
								>
							{/if}
							<span class="text-xs">
								Slot {i} —
								{#if f.rec}
									{recName(f.rec) || '(unnamed)'}
									<span class="text-app-muted font-mono">key {recKeyHex(f.rec)}</span>
								{:else}
									<span class="text-app-muted">empty</span>
								{/if}
							</span>
							{#if renaming && renaming.kind === 'puck' && renaming.id === pk.id && renaming.slot === i}
								<input
									class="input bg-app-well border-app-line w-40 border px-2 py-0.5 text-xs"
									bind:value={renaming.name}
									maxlength={15}
									placeholder="name (max 15)"
									onkeydown={(e) => e.key === 'Enter' && commitRename()}
								/>
								<button type="button" class="btn preset-filled-primary-500 btn-sm" onclick={commitRename}>Save</button>
								<button type="button" class="btn preset-tonal-surface btn-sm" onclick={() => (renaming = null)}
									>Cancel</button
								>
							{:else if f.rec}
								<button
									type="button"
									class="btn preset-tonal-surface btn-sm ml-auto"
									disabled={pair.busy}
									onclick={() => startRename('puck', pk.id, i, recName(f.rec))}
								>
									Rename
								</button>
								<button
									type="button"
									class="btn preset-tonal-error btn-sm"
									disabled={pair.busy}
									onclick={() => askUnpairPuckSlot(pk, i)}
								>
									Unpair
								</button>
							{/if}
						</div>
					{/each}
				</div>
			{/each}
		</div>
	</Panel>

	<Panel title="Controllers">
		{#snippet actions()}
			<button
				type="button"
				class="btn preset-filled-primary-500 btn-sm"
				disabled={pair.busy}
				onclick={() => void pair.addCtrl()}
			>
				<PlusIcon size={14} /> Add USB controller…
			</button>
		{/snippet}
		{#snippet info()}
			<InfoPopover title="Adding controllers">
				Plug the controller in over USB to add it here. Controllers already connected to an added puck appear
				automatically as <strong>wireless</strong> sources, managed through the puck's relay.
			</InfoPopover>
		{/snippet}

		{#if !m.ctrls.length}
			<p class="text-app-muted text-sm">
				No controllers yet — plug one in over USB; controllers added here before re-attach on their own (the first add
				needs "Add USB controller…"), or add a puck it's already connected to and it shows up as a wireless source.
			</p>
		{/if}
		<div class="border-app-line divide-app-line divide-y rounded-base border">
			{#each m.ctrls as c (c.id)}
				{@const used = c.slots.filter(Boolean).length}
				<div class="px-3 py-2">
					<div class="flex flex-wrap items-center gap-2">
						<span
							class="rounded-full px-2 py-0.5 text-[10px] font-semibold {c.via
								? 'bg-success-100-900 text-success-700-300'
								: 'bg-app-hover text-app-muted'}"
						>
							{c.via ? 'wireless' : 'USB'}
						</span>
						<span
							class="rounded-full px-2 py-0.5 text-[10px] font-semibold {c.readFail
								? 'bg-error-100-900 text-error-700-300'
								: used < 2
									? 'bg-primary-500/15 text-primary-700-300'
									: 'bg-app-hover text-app-muted'}"
							title="controller bond slots in use"
						>
							{used}/2 paired
						</span>
						<div class="min-w-0 flex-1">
							<div class="truncate text-sm font-semibold">{c.serial || '(unknown serial)'}</div>
							<div class="text-app-muted text-xs">
								{c.via
									? `connected via ${pair.puckLabel(pair.puckById(c.via.puckId))} slot ${c.via.slot + 1}`
									: 'plugged in over USB'}
								{c.active >= 0 ? ` · slot ${c.active + 1} selected` : ''}
								{c.readFail
									? ` · bond read failed — ${c.via ? 'wake the controller (Steam button) and hit Refresh' : 're-seat it and hit Refresh'}`
									: ''}
							</div>
						</div>
						<button
							type="button"
							class="btn preset-tonal-surface btn-sm"
							disabled={pair.busy}
							onclick={() => void pair.refreshCtrlRow(c.id)}
						>
							Refresh
						</button>
						<button
							type="button"
							class="btn preset-tonal-surface btn-sm"
							disabled={pair.busy}
							title={c.via ? 'Reboot the controller into its wireless connection' : 'Reboot the controller'}
							onclick={() => askRebootCtrl(c)}
						>
							Reboot
						</button>
						<button type="button" class="btn preset-tonal-error btn-sm" onclick={() => pair.removeCtrl(c.id)}
							>Remove</button
						>
					</div>
					{#each c.slots as rec, i (i)}
						<div class="border-app-line-soft mt-1.5 ml-2 flex flex-wrap items-center gap-2 border-l pl-3">
							{#if c.active === i}
								<span
									class="bg-success-100-900 text-success-700-300 rounded-full px-1.5 py-0.5 text-[10px] font-semibold"
									>selected</span
								>
							{/if}
							<span class="text-xs">
								Slot {i + 1} —
								{#if rec}
									{recName(rec) || '(unnamed puck)'}
									<span class="text-app-muted font-mono">key {recKeyHex(rec)}</span>
								{:else if c.readFail}
									<span class="text-app-muted">couldn't read — hit Refresh once the controller answers</span>
								{:else}
									<span class="text-app-muted">empty</span>
								{/if}
							</span>
							{#if renaming && renaming.kind === 'ctrl' && renaming.id === c.id && renaming.slot === i}
								<input
									class="input bg-app-well border-app-line w-40 border px-2 py-0.5 text-xs"
									bind:value={renaming.name}
									maxlength={15}
									placeholder="name (max 15)"
									onkeydown={(e) => e.key === 'Enter' && commitRename()}
								/>
								<button type="button" class="btn preset-filled-primary-500 btn-sm" onclick={commitRename}>Save</button>
								<button type="button" class="btn preset-tonal-surface btn-sm" onclick={() => (renaming = null)}
									>Cancel</button
								>
							{:else if rec}
								<button
									type="button"
									class="btn preset-tonal-surface btn-sm ml-auto"
									disabled={pair.busy}
									title="Swap this pairing with the other controller slot (reorder which puck is slot 1 / slot 2)"
									onclick={() => askSwapCtrlSlot(c, i)}
								>
									Move to slot {2 - i}
								</button>
								<button
									type="button"
									class="btn preset-tonal-surface btn-sm"
									disabled={pair.busy}
									onclick={() => startRename('ctrl', c.id, i, recName(rec))}
								>
									Rename
								</button>
								<button
									type="button"
									class="btn preset-tonal-error btn-sm"
									disabled={pair.busy}
									onclick={() => askUnpairCtrlSlot(c, i)}
								>
									Unpair
								</button>
							{/if}
						</div>
					{/each}
				</div>
			{/each}
		</div>
	</Panel>

	<Panel title="Pair a controller">
		<div class="grid gap-3 sm:grid-cols-2 lg:grid-cols-4">
			<label class="block text-xs">
				<span class="text-app-muted">Puck</span>
				<select class="select mt-1 w-full text-sm" bind:value={pair.formPuck}>
					{#if !m.pucks.length && !pair.panelPuckOffered}
						<option value="" disabled>— add a puck first —</option>
					{/if}
					{#if pair.panelPuckOffered}
						<option value={PANEL_PUCK}>{pair.panelPuckLabel}</option>
					{/if}
					{#each m.pucks as pk (pk.id)}
						<option value={pk.id}>{pair.puckLabel(pk)}</option>
					{/each}
				</select>
			</label>
			<label class="block text-xs">
				<span class="text-app-muted">Puck slot</span>
				<select class="select mt-1 w-full text-sm" bind:value={pair.formPuckSlot}>
					<option value="auto">
						First free slot{selPk
							? ` — ${selPk.ifaces.filter((f) => !f.rec).length} free`
							: viaPanel && pair.panelSlots
								? ` — ${pair.panelSlots.filter((r) => !r).length} free`
								: ''}
					</option>
					{#if selPk}
						{#each selPk.ifaces as f, i (i)}
							<option value={i}>Slot {i}{f.rec ? ` (used: ${recName(f.rec) || 'unnamed'})` : ' (free)'}</option>
						{/each}
					{:else if viaPanel && pair.panelSlots}
						{#each pair.panelSlots as rec, i (i)}
							<option value={i}>Slot {i}{rec ? ` (used: ${recName(rec) || 'unnamed'})` : ' (free)'}</option>
						{/each}
					{/if}
				</select>
			</label>
			<label class="block text-xs">
				<span class="text-app-muted">Controller</span>
				<select class="select mt-1 w-full text-sm" bind:value={pair.formCtrl}>
					{#if !m.ctrls.length}
						<option value="" disabled>— add a controller first —</option>
					{/if}
					{#each m.ctrls as c (c.id)}
						<option value={c.id}>{pair.ctrlLabel(c)}</option>
					{/each}
				</select>
			</label>
			<label class="block text-xs">
				<span class="text-app-muted">Controller slot</span>
				<select class="select mt-1 w-full text-sm" bind:value={pair.formCtrlSlot}>
					<option value="auto">
						First free slot{selC ? ` — ${selC.slots.filter((r) => !r).length} free` : ''}
					</option>
					{#if selC}
						{#each [0, 1] as i (i)}
							<option value={i}
								>Slot {i + 1}{selC.slots[i] ? ` (used: ${recName(selC.slots[i]) || 'unnamed'})` : ' (free)'}</option
							>
						{/each}
					{/if}
				</select>
			</label>
		</div>
		<div class="mt-3 flex items-center gap-3">
			<button
				type="button"
				class="btn preset-filled-primary-500 btn-sm"
				disabled={pair.busy || !(viaPanel || +pair.formPuck) || !+pair.formCtrl}
				onclick={askPair}
			>
				Pair
			</button>
			<span class="text-app-muted text-xs" class:opacity-0={!pair.statusText}>{pair.statusText || '—'}</span>
		</div>
		{#if viaPanel}
			<p class="text-app-muted mt-3 text-xs">
				This puck is reached over Bluetooth, so the pairing is written to it through the panel link. The controller
				still needs a cable to this computer: plug it in and add it under Controllers.
			</p>
		{/if}
		<p class="text-app-muted mt-3 text-xs">
			New pairings get a random key and are named after each device's serial; the Rename buttons re-name them
			afterwards. Unpairing clears <strong>one side only</strong>. After pairing to a <em>second</em> puck, power-cycle
			the controller and hold <strong>RB</strong> (slot 1) or <strong>LB</strong> (slot 2) with A + Steam to choose which
			puck it joins.
		</p>
	</Panel>

	<Panel title="Clone pairings from an official puck">
		{#snippet info()}
			<InfoPopover title="Clone from a Valve puck">
				Copy the controller pairings off a Valve puck so those controllers connect to this OpenPuck with <strong
					>no re-pairing</strong
				>. Works with one USB port: <b>1.</b> plug in the official puck and read it, <b>2.</b> unplug it, plug in the
				OpenPuck, Connect, and write. With both plugged in, the browser lists two identical "Steam Controller Puck"
				entries in step 1 — pick either; if it's the OpenPuck, the panel says so and you pick the other. Existing
				pairings and settings on the OpenPuck are kept. <b>macOS:</b> reading the official puck needs Chrome in
				<em>System Settings → Privacy & Security → Input Monitoring</em> (restart Chrome after enabling it).
			</InfoPopover>
		{/snippet}
		<div class="flex flex-wrap items-center gap-2">
			<button
				type="button"
				class="btn preset-tonal-surface btn-sm"
				disabled={pair.busy || !navigator.hid}
				onclick={() => void pair.cloneRead()}
			>
				1. Read official puck…
			</button>
			<button
				type="button"
				class="btn preset-filled-primary-500 btn-sm"
				disabled={!pair.cloneRecs.length || !device.connected || device.isDongle || pair.busy}
				onclick={() => void askCloneWrite()}
			>
				2. Write to this OpenPuck
			</button>
			{#if pair.cloneRecs.length}
				<button type="button" class="btn preset-tonal-surface btn-sm" onclick={() => pair.forgetCloneRecs()}
					>Forget</button
				>
			{/if}
		</div>
		<p class="text-app-muted mt-2 text-xs">
			{#if !pair.cloneRecs.length}
				Nothing read yet.
			{:else if !device.connected}
				Holding {pair.cloneRecs.length} pairing(s) from the official puck. Unplug it, plug in the OpenPuck and click Connect.
			{:else if device.isDongle}
				Holding {pair.cloneRecs.length} pairing(s) — connect an OpenPuck (not a ReversePuck dongle) to write them.
			{:else}
				Holding {pair.cloneRecs.length} pairing(s) — ready to write to OpenPuck {device.serial || '?'}.
			{/if}
			{#if pair.statusText && pair.cloneRecs.length}<span class="text-app-strong"> · {pair.statusText}</span>{/if}
		</p>
	</Panel>
</div>

<ConfirmDialog spec={confirming} onCancel={() => (confirming = null)} />
