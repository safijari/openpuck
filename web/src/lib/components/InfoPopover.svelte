<script lang="ts">
	import InfoIcon from '@lucide/svelte/icons/info';
	import QuestionIcon from '@lucide/svelte/icons/circle-question-mark';
	import { Popover, Portal } from '@skeletonlabs/skeleton-svelte';
	import type { Snippet } from 'svelte';

	interface Props {
		title?: string;
		/** Show "?" instead of "i", for a note on one option rather than a whole panel. */
		question?: boolean;
		children: Snippet;
	}
	let { title, question = false, children }: Props = $props();
</script>

<!--
	The old panel printed all 27 of these notes as permanent body copy: ~7,460
	characters competing with the controls on every load. The text is unchanged,
	it is just on demand now.
-->
<Popover>
	<Popover.Trigger
		class="text-app-faint hover:text-primary-700-300 inline-flex shrink-0 items-center transition-colors"
		aria-label={title ? `About ${title}` : 'More information'}
	>
		{#if question}<QuestionIcon size={15} />{:else}<InfoIcon size={14} />{/if}
	</Popover.Trigger>
	<Portal>
		<Popover.Positioner class="z-50">
			<Popover.Content
				class="bg-app-card border-app-line rounded-container max-w-sm border p-3 text-[13px] leading-relaxed shadow-xl"
			>
				{#if title}
					<div class="mb-1 text-xs font-semibold tracking-wide uppercase">{title}</div>
				{/if}
				<div class="text-app-strong">{@render children()}</div>
			</Popover.Content>
		</Popover.Positioner>
	</Portal>
</Popover>
