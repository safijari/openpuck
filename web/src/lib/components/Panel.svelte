<script lang="ts" module>
	const STORE_KEY = 'openpuck.collapsedPanels';

	function readCollapsed(): Set<string> {
		try {
			return new Set(JSON.parse(localStorage.getItem(STORE_KEY) ?? '[]') as string[]);
		} catch {
			return new Set();
		}
	}

	function writeCollapsed(title: string, collapsed: boolean) {
		const all = readCollapsed();
		if (collapsed) all.add(title);
		else all.delete(title);
		try {
			localStorage.setItem(STORE_KEY, JSON.stringify([...all]));
		} catch {
			// Private windows can refuse storage; the panel still collapses for this visit.
		}
	}
</script>

<script lang="ts">
	import ChevronDownIcon from '@lucide/svelte/icons/chevron-down';
	import { untrack, type Snippet } from 'svelte';

	interface Props {
		title: string;
		info?: Snippet;
		actions?: Snippet;
		children: Snippet;
		/** Greys out and blocks the panel, for settings this firmware can't do. */
		disabled?: boolean;
		class?: string;
	}
	let { title, info, actions, children, disabled = false, class: klass = '' }: Props = $props();

	// Remembered per title, so a panel stays folded across reloads and sections.
	let collapsed = $state(untrack(() => readCollapsed().has(title)));

	function toggle() {
		collapsed = !collapsed;
		writeCollapsed(title, collapsed);
	}
</script>

<section
	class="bg-app-card border-app-line rounded-container border p-4 {klass}"
	class:opacity-50={disabled}
	class:pointer-events-none={disabled}
>
	<header class="flex items-center gap-2" class:mb-3={!collapsed}>
		<button
			type="button"
			class="text-app-muted hover:text-app-strong pointer-events-auto -ml-1 flex items-center gap-1.5 text-left"
			aria-expanded={!collapsed}
			onclick={toggle}
		>
			<ChevronDownIcon size={14} class="shrink-0 transition-transform {collapsed ? '-rotate-90' : ''}" />
			<h2 class="text-xs font-semibold tracking-[0.08em] uppercase">{title}</h2>
		</button>
		{#if info}{@render info()}{/if}
		{#if actions && !collapsed}<div class="ml-auto flex items-center gap-2">{@render actions()}</div>{/if}
	</header>
	{#if !collapsed}{@render children()}{/if}
</section>
