<script lang="ts">
	// What every button of the Steam Controller presses in Xbox Series mode: the
	// controller drawn in the middle, its buttons listed around it. A button in
	// the drawing opens the list entry it belongs to.
	import type { Snippet } from 'svelte';
	import { xs } from '$lib/state/xs.svelte';
	import {
		XS_ACTIONS,
		XS_FIELD,
		XS_GYRO_BUTTONS,
		XS_NOTHING,
		XS_OLD_ACTIONS,
		xsHasExtras,
		xsHasProfiles,
		xsHasRemap,
	} from '$lib/protocol/xs';

	const v = $derived(xs.values ?? []);
	const remap = $derived(xsHasRemap(v));
	const clicks = $derived(xsHasProfiles(v));
	const zones = $derived(!!v[XS_FIELD.leftPadZones]);
	const actions = $derived(xsHasExtras(v) ? XS_ACTIONS : XS_ACTIONS.slice(0, XS_OLD_ACTIONS));

	interface Button {
		name: string;
		badge: string;
		field: number;
		/** The XS_ACTIONS entry it is without a mapping; 0 for buttons an Xbox controller lacks. */
		own: number;
	}
	const F = XS_FIELD;
	const own = (name: string, badge: string, field: number, action: number): Button => ({
		name,
		badge,
		field,
		own: action,
	});
	const extra = (name: string, badge: string, field: number): Button => ({ name, badge, field, own: 0 });

	const lpad = extra('Left trackpad click', '▣', F.leftPadClick);
	const rpad = extra('Right trackpad click', '▣', F.rightPadClick);
	const qam = extra('QAM (3 dots)', '•••', F.qam);
	const groups = $derived<{ title: string; area: string; items: Button[] }[]>([
		{
			title: 'Left side',
			area: 'left',
			items: [
				own('LB', 'LB', F.lb, 5),
				own('LT', 'LT', F.lt, 17),
				extra('L4', 'L4', F.paddleL4),
				extra('L5', 'L5', F.paddleL5),
				own('View', 'View', F.view, 10),
				own('L3', 'L3', F.l3, 7),
			],
		},
		{
			title: 'Right side',
			area: 'right',
			items: [
				own('RB', 'RB', F.rb, 6),
				own('RT', 'RT', F.rt, 18),
				extra('R4', 'R4', F.paddleR4),
				extra('R5', 'R5', F.paddleR5),
				own('Menu', 'Menu', F.menu, 9),
				own('R3', 'R3', F.r3, 8),
			],
		},
		{
			title: 'D-pad',
			area: 'dpad',
			items: [
				own('D-pad up', '↑', F.dpadUp, 11),
				own('D-pad down', '↓', F.dpadDown, 12),
				own('D-pad left', '←', F.dpadLeft, 13),
				own('D-pad right', '→', F.dpadRight, 14),
			],
		},
		{
			title: 'Centre & trackpad clicks',
			area: 'centre',
			items: [
				own('Steam', 'S', F.guide, 15),
				...(xsHasExtras(v) ? [qam] : []),
				...(!clicks
					? []
					: zones
						? [
								extra('Left trackpad, top', 'L↑', F.zoneUp),
								extra('Left trackpad, right side', 'L→', F.zoneRight),
								extra('Left trackpad, bottom', 'L↓', F.zoneDown),
								extra('Left trackpad, left side', 'L←', F.zoneLeft),
							]
						: [{ ...lpad, badge: 'L pad' }]),
				...(clicks ? [{ ...rpad, badge: 'R pad' }] : []),
			],
		},
		{
			title: 'Face buttons',
			area: 'face',
			items: [own('A', 'A', F.a, 1), own('B', 'B', F.b, 2), own('X', 'X', F.x, 3), own('Y', 'Y', F.y, 4)],
		},
	]);

	/** Fields in the order of XS_GYRO_BUTTONS. */
	const GYRO_FIELDS = [-1, F.paddleL4, F.paddleL5, F.paddleR4, F.paddleR5, F.qam, F.leftPadClick, F.rightPadClick];
	const gyroField = $derived(GYRO_FIELDS[v[F.gyroButton] ?? 0] ?? -1);
	const isGyro = (b: Button) =>
		b.field === gyroField || (gyroField === F.leftPadClick && b.field >= F.zoneUp && b.field <= F.zoneLeft);

	/** What the button does while unmapped, with the A/B and X/Y swap applied. */
	function unmapped(b: Button): number {
		if (b.field === F.qam) return 16;
		if (b.own < 1 || b.own > 4 || !v[F.swapAbXy]) return b.own;
		return ((b.own - 1) ^ 1) + 1;
	}
	function options(b: Button): [number, string][] {
		const base = unmapped(b);
		return [
			[0, base ? XS_ACTIONS[base] : 'Nothing'],
			...actions
				.map((name, i): [number, string] => [i, name])
				.filter(([i]) => i > 0 && (i !== base || v[b.field] === i)),
			...(b.own ? ([[XS_NOTHING, 'Nothing']] as [number, string][]) : []),
		];
	}

	// Outlines in the coordinates of Steam's own picture, symmetrical about x = 1071;
	// the right-hand parts are the left ones mirrored.
	const BODY =
		'M1071 176 C 980 176 890 178 828 180 C 740 184 690 200 662 218 C 625 245 608 285 600 318 C 594 345 575 400 555 470 C 525 580 513 670 513 740 C 513 860 570 937 672 936 C 700 935 718 910 729 888 C 748 845 775 800 824 799 C 900 797 1000 796 1071 796 C 1142 796 1242 797 1318 799 C 1367 800 1394 845 1413 888 C 1424 910 1442 935 1470 936 C 1572 937 1629 860 1629 740 C 1629 670 1617 580 1587 470 C 1567 400 1548 345 1542 318 C 1534 285 1517 245 1480 218 C 1452 200 1402 184 1314 180 C 1252 178 1162 176 1071 176 Z';
	const SEAM = 'M632 888 C645 730 665 610 683 545 C700 480 750 465 838 466';
	const ARM = 'M696 320 V276 Q697 265 724 265 Q752 265 753 276 V320';
	const BUMPER = 'M646 234 C650 190 700 156 780 156 C815 155 828 165 829 182 C740 186 680 206 646 234 Z';
	const BUMPER_BACK =
		'M650 242 C640 190 700 155 775 155 C815 155 829 163 829 185 V212 C820 199 800 197 760 197 C700 200 668 215 650 242 Z';
	const TRIGGER =
		'M650 242 C668 215 700 200 760 197 C800 197 829 200 829 214 L825 254 C810 285 790 301 775 301 C730 302 680 299 653 292 Z';
	const UPPER_PADDLE =
		'M768 515 C800 515 816 555 815 578 C814 610 780 636 762 636 C745 636 735 590 735 560 C735 535 745 515 768 515 Z';
	const LOWER_PADDLE =
		'M733 659 C755 660 764 690 764 718 C764 755 750 783 733 783 C715 783 698 735 698 705 C698 680 715 660 733 659 Z';

	let side = $state<'front' | 'back'>('front');
	const BACK_ONLY: number[] = [F.lt, F.rt, F.paddleL4, F.paddleL5, F.paddleR4, F.paddleR5];
	/** Shows the side a list entry is on, unless it can be seen already. */
	function reveal(field: number) {
		hot = field;
		if (BACK_ONLY.includes(field)) side = 'back';
		else if (field !== F.lb && field !== F.rb) side = 'front';
	}

	let hot = $state(-1);
	const selects: Record<number, HTMLSelectElement> = {};
	function open(field: number) {
		const el = selects[field === F.leftPadClick && zones ? F.zoneUp : field];
		if (!el || el.disabled) return;
		el.focus();
		try {
			el.showPicker();
		} catch {
			// Older browsers: the focused entry is highlighted, one more press opens it.
		}
	}

	const locked = (field: number) =>
		field >= F.a ? !remap : field === F.qam ? !xsHasExtras(v) : field >= F.leftPadClick ? !clicks : false;
	const changed = (field: number) =>
		field === F.leftPadClick && zones ? [0, 1, 2, 3].some((i) => v[F.zoneUp + i]) : !!v[field];
	function look(field: number) {
		const state =
			hot === field || (field === F.leftPadClick && hot >= F.zoneUp && hot <= F.zoneLeft)
				? 'hot'
				: changed(field)
					? 'set'
					: '';
		return `part ${state} ${locked(field) ? 'locked' : ''}`;
	}
</script>

{#snippet part(name: string, field: number, body: Snippet)}
	<!-- The same choice is in the list, which keyboards and screen readers use. -->
	<!-- svelte-ignore a11y_click_events_have_key_events, a11y_no_static_element_interactions -->
	<g
		class={look(field)}
		onclick={() => open(field)}
		onpointerenter={(e) => e.pointerType === 'mouse' && (hot = field)}
		onpointerleave={() => (hot = -1)}
	>
		<title>{name}</title>
		{@render body()}
	</g>
{/snippet}

{#snippet shape(name: string, field: number, d: string, x: number, y: number, right = false, turn = 0, text = name)}
	{#snippet body()}
		<path {d} transform={right ? 'translate(2142 0) scale(-1 1)' : turn ? `rotate(${turn} 724 348)` : undefined} />
		{#if text}<text x={right ? 2142 - x : x} {y}>{text}</text>{/if}
	{/snippet}
	{@render part(name, field, body)}
{/snippet}

{#snippet face(name: string, field: number, x: number, y: number)}
	{#snippet body()}
		<circle cx={x} cy={y} r="35" />
		<text {x} y={y + 2} class="big">{name}</text>
	{/snippet}
	{@render part(name, field, body)}
{/snippet}

{#snippet stick(name: string, field: number, x: number)}
	{#snippet body()}
		<circle cx={x} cy="430" r="64" />
		<circle cx={x} cy="430" r="44" class="thin" />
		<text {x} y="432">{name}</text>
	{/snippet}
	{@render part(name, field, body)}
{/snippet}

{#snippet trackpad(name: string, field: number, x: number, turn: number)}
	{#snippet body()}
		<rect x={x - 117} y="523" width="234" height="234" rx="42" transform="rotate({turn} {x} 640)" />
	{/snippet}
	{@render part(name, field, body)}
{/snippet}

{#snippet view()}
	<rect x="837" y="253" width="71" height="32" rx="16" />
	<path class="icon-line" d="M877 263 H861 V272" />
	<rect class="icon" x="867" y="267" width="18" height="9" />
{/snippet}
{#snippet menu()}
	<rect x="1234" y="253" width="71" height="32" rx="16" />
	<path class="icon-line" d="M1257 262 H1282 M1257 269 H1282 M1257 276 H1282" />
{/snippet}
{#snippet steam()}
	<circle cx="1071" cy="349" r="36" />
	<path class="icon-line wide" d="M1041 352 L1062 361 L1081 342" />
	<circle class="icon" cx="1062" cy="361" r="9" />
	<circle class="icon" cx="1082" cy="341" r="13" />
	<circle class="hole" cx="1082" cy="341" r="6" />
{/snippet}
{#snippet dots()}
	<rect x="1027" y="627" width="89" height="32" rx="16" />
	{#each [1056, 1071, 1087] as x (x)}<circle class="icon" cx={x} cy="643" r="4" />{/each}
{/snippet}

{#snippet front()}
	{@render shape('LB', F.lb, BUMPER, 0, 0, false, 0, '')}
	{@render shape('RB', F.rb, BUMPER, 0, 0, true, 0, '')}
	<path class="body" d={BODY} />
	<g class="decor">
		<path d={SEAM} />
		<path d={SEAM} transform="translate(2142 0) scale(-1 1)" />
		<path d="M974 462 H1168" />
		<circle cx="1071" cy="269" r="5" />
		<circle cx="909" cy="430" r="74" />
		<circle cx="1233" cy="430" r="74" />
	</g>
	{@render shape('D-pad up', F.dpadUp, ARM, 0, 0, false, 0, '')}
	{@render shape('D-pad right', F.dpadRight, ARM, 0, 0, false, 90, '')}
	{@render shape('D-pad down', F.dpadDown, ARM, 0, 0, false, 180, '')}
	{@render shape('D-pad left', F.dpadLeft, ARM, 0, 0, false, 270, '')}
	{@render part('View', F.view, view)}
	{@render part('Menu', F.menu, menu)}
	{@render part('Steam', F.guide, steam)}
	{@render stick('L3', F.l3, 909)}
	{@render stick('R3', F.r3, 1233)}
	{@render face('Y', F.y, 1416, 284)}
	{@render face('X', F.x, 1352, 349)}
	{@render face('B', F.b, 1481, 349)}
	{@render face('A', F.a, 1416, 413)}
	{@render trackpad('Left trackpad click', F.leftPadClick, 855, 10)}
	{@render trackpad('Right trackpad click', F.rightPadClick, 1287, -10)}
	{@render part('QAM (3 dots)', F.qam, dots)}
{/snippet}

{#snippet back()}
	<path class="body" d={BODY} />
	<!-- The front, seen through as Steam draws it: left stays left. -->
	<g class="decor">
		{#each [0, 90, 180, 270] as turn (turn)}<path d={ARM} transform="rotate({turn} 724 348)" />{/each}
		<circle cx="1071" cy="349" r="36" />
		{#each [909, 1233] as x (x)}<circle cx={x} cy="430" r="64" /><circle cx={x} cy="430" r="44" />{/each}
		{#each [[1416, 284], [1352, 349], [1481, 349], [1416, 413]] as [x, y] (x + y * 10000)}
			<circle cx={x} cy={y} r="35" />
		{/each}
		<rect x="738" y="523" width="234" height="234" rx="42" transform="rotate(10 855 640)" />
		<rect x="1170" y="523" width="234" height="234" rx="42" transform="rotate(-10 1287 640)" />
		<rect x="1006" y="263" width="127" height="36" rx="18" />
		{#each [1025, 1070, 1116] as x (x)}<circle cx={x} cy="281" r="10" />{/each}
	</g>
	<g class="grips">
		<rect x="629" y="474" width="50" height="322" rx="25" transform="rotate(10.5 654 635)" />
		<rect x="1463" y="474" width="50" height="322" rx="25" transform="rotate(-10.5 1488 635)" />
	</g>
	{#each [false, true] as right (right)}
		{@const s = right ? 'R' : 'L'}
		{@render shape(`${s}T`, right ? F.rt : F.lt, TRIGGER, 740, 254, right)}
		{@render shape(`${s}B`, right ? F.rb : F.lb, BUMPER_BACK, 746, 181, right)}
		{@render shape(`${s}4`, right ? F.paddleR4 : F.paddleL4, UPPER_PADDLE, 775, 574, right)}
		{@render shape(`${s}5`, right ? F.paddleR5 : F.paddleL5, LOWER_PADDLE, 731, 720, right)}
	{/each}
{/snippet}

<div class="@container">
	<div class="layout">
		<div class="pad">
			<svg viewBox="500 145 1142 802" aria-hidden="true">
				{#if side === 'front'}{@render front()}{:else}{@render back()}{/if}
			</svg>
			<div class="mt-1 flex justify-center gap-1.5" role="group" aria-label="Side of the controller">
				{#each ['front', 'back'] as const as s (s)}
					<button
						type="button"
						class="btn btn-sm min-w-20 {side === s ? 'preset-filled-primary-500' : 'preset-tonal-surface'}"
						aria-pressed={side === s}
						onclick={() => (side = s)}
					>
						{s === 'front' ? 'Front' : 'Back'}
					</button>
				{/each}
			</div>
		</div>

		{#each groups as g (g.area)}
			<div style:grid-area={g.area} class="min-w-0">
				<h4 class="text-app-muted mb-1 text-[11px] font-semibold tracking-wider uppercase">{g.title}</h4>
				{#each g.items as b (b.field)}
					<label
						class="row {hot === b.field ? 'bg-primary-500/15' : ''}"
						onpointerenter={() => (hot = b.field)}
						onpointerleave={() => (hot = -1)}
					>
						<span class="badge-key" title={b.name}>{b.badge}</span>
						{#if isGyro(b)}
							<span class="text-app-muted truncate px-1 text-sm">Gyro button</span>
						{:else}
							<select
								bind:this={selects[b.field]}
								class="action {v[b.field] ? 'text-primary-700-300 font-semibold' : 'text-app-muted'}"
								aria-label={b.name}
								value={v[b.field] ?? 0}
								disabled={locked(b.field)}
								onfocus={() => reveal(b.field)}
								onblur={() => (hot = -1)}
								onchange={(e) => xs.set(b.field, +e.currentTarget.value)}
							>
								{#each options(b) as [n, name] (n)}<option value={n}>{name}</option>{/each}
							</select>
						{/if}
					</label>
				{/each}
			</div>
		{/each}
	</div>
</div>

<p class="text-app-muted mt-3 text-xs">
	{#if remap}
		Press a button in the drawing or in the lists. Blue ones are changed.
		{#if gyroField >= 0}{XS_GYRO_BUTTONS[v[F.gyroButton]]} is taken by the gyro, see Gyro.{/if}
		{#if v[F.guide]}
			The Steam button no longer opens the Xbox menu; holding it still wakes the console.
		{/if}
	{:else}
		Update the nRF52840 in Firmware to change the greyed-out buttons too.
	{/if}
</p>

<style>
	.layout {
		display: grid;
		gap: 1rem 1.25rem;
		grid-template-columns: repeat(2, minmax(0, 1fr));
		grid-template-areas: 'pad pad' 'left right' 'dpad face' 'centre centre';
	}
	.pad {
		grid-area: pad;
		width: 100%;
		max-width: 30rem;
		margin-inline: auto;
	}
	@container (min-width: 46rem) {
		.layout {
			grid-template-columns: minmax(0, 1fr) minmax(0, 1fr) minmax(0, 1fr) minmax(0, 1fr);
			grid-template-areas: 'left pad pad right' 'dpad centre centre face';
		}
	}

	.pad svg :is(path, circle, rect) {
		fill: var(--color-app-card);
		stroke: currentColor;
		stroke-width: 3.5;
		stroke-linejoin: round;
	}
	.pad svg .body {
		stroke-width: 6;
	}
	.pad svg .thin {
		stroke-width: 2;
	}
	.pad .decor {
		opacity: 0.25;
		pointer-events: none;
	}
	.pad .decor :is(path, circle, rect) {
		fill: none;
		stroke-width: 2.5;
	}
	.pad .grips {
		opacity: 0.5;
		pointer-events: none;
	}
	.pad .grips rect {
		stroke-dasharray: 12 8;
	}
	.pad svg .icon {
		fill: currentColor;
		stroke: none;
	}
	.pad svg .hole {
		stroke: none;
	}
	.pad svg .icon-line {
		fill: none;
		stroke-linecap: square;
	}
	.pad svg .icon-line.wide {
		stroke-width: 11;
		stroke-linecap: butt;
	}
	.pad text {
		fill: currentColor;
		font-size: 30px;
		font-weight: 700;
		text-anchor: middle;
		dominant-baseline: central;
		pointer-events: none;
	}
	.pad .big {
		font-size: 42px;
	}
	.part {
		cursor: pointer;
	}
	.part.locked {
		cursor: default;
		opacity: 0.45;
	}
	.part.set {
		color: var(--color-primary-500);
	}
	.part.hot :is(path, circle, rect):not(.icon, .icon-line) {
		fill: color-mix(in oklab, var(--color-primary-500) 35%, var(--color-app-card));
	}

	.row {
		display: flex;
		align-items: center;
		gap: 0.5rem;
		border-radius: 0.375rem;
		padding: 0.125rem 0.25rem;
	}
	.badge-key {
		flex: none;
		min-width: 3rem;
		border-radius: 0.3rem;
		padding: 0.1rem 0.3rem;
		text-align: center;
		font-size: 0.75rem;
		font-weight: 700;
		background: color-mix(in oklab, currentColor 14%, transparent);
	}
	.action {
		min-width: 0;
		flex: 1;
		cursor: pointer;
		appearance: none;
		border: 0;
		background: transparent;
		padding: 0.25rem;
		font-size: 0.875rem;
		text-overflow: ellipsis;
	}
	.action:disabled {
		cursor: default;
		opacity: 0.6;
	}
	.action option {
		background: var(--color-app-well);
		color: var(--color-app-strong);
		font-weight: 400;
	}
	@media (pointer: coarse) {
		.action {
			padding-block: 0.6rem;
		}
	}
</style>
