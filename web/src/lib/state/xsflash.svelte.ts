import { nrfDfu, type SerialIo } from '$lib/protocol/nrfdfu';
import { picobootFlash } from '$lib/protocol/picoboot';
import { FLASH_BASE, uf2Image, type XsBoard, type XsBuilds } from '$lib/protocol/xsflash';
import { logs } from './log.svelte';

interface SerialPortLike extends EventTarget {
	readable: ReadableStream<Uint8Array> | null;
	writable: WritableStream<Uint8Array> | null;
	open(o: { baudRate: number }): Promise<void>;
	close(): Promise<void>;
	setSignals(s: { dataTerminalReady: boolean }): Promise<void>;
}
interface SerialLike {
	requestPort(o: { filters: { usbVendorId: number; usbProductId: number }[] }): Promise<SerialPortLike>;
}

const nav = globalThis.navigator as Navigator & { serial?: SerialLike };

export const canFlash: Record<XsBoard, boolean> = { nrf52840: !!nav?.serial, rp2040: !!nav?.usb };

/** The XIAO nRF52840 (Sense) in its bootloader; running firmware has other ids. */
const NRF_BOOT = [0x0044, 0x0045].map((usbProductId) => ({ usbVendorId: 0x2886, usbProductId }));
const RP_BOOT = { vendorId: 0x2e8a, productId: 0x0003 };

const sleep = (ms: number) => new Promise((r) => setTimeout(r, ms));

/** The bootloader copies the image into place before it restarts. */
const INSTALL_TIMEOUT_MS = 30000;

async function flashNrf(
	port: SerialPortLike,
	image: Uint8Array,
	progress: (pct: number) => void,
	installing: () => void,
) {
	await port.open({ baudRate: 115200 });
	const reader = port.readable!.getReader();
	const writer = port.writable!.getWriter();
	const chunks: Uint8Array[] = [];
	let wake = () => {};
	let gone = false;
	const pump = (async () => {
		try {
			for (;;) {
				const { value, done } = await reader.read();
				if (done) break;
				chunks.push(value);
				wake();
			}
		} catch {
			// The port vanishes when the board restarts.
		}
		gone = true;
		wake();
	})();
	const wait = (ms: number) =>
		new Promise<void>((resolve) => {
			const timer = setTimeout(resolve, ms);
			wake = () => {
				clearTimeout(timer);
				resolve();
			};
		}).then(() => {
			wake = () => {};
		});
	const io: SerialIo = {
		write: (d) => writer.write(d),
		async read(ms) {
			if (!chunks.length && !gone) await wait(ms);
			return chunks.shift() ?? null;
		},
	};
	try {
		await port.setSignals({ dataTerminalReady: false });
		await sleep(50);
		await port.setSignals({ dataTerminalReady: true });
		await sleep(100);
		await nrfDfu(io, image, progress);
		installing();
		const until = Date.now() + INSTALL_TIMEOUT_MS;
		while (!gone && Date.now() < until) await wait(until - Date.now());
		if (!gone) throw new Error('the board did not restart');
	} finally {
		await reader.cancel().catch(() => {});
		await pump;
		reader.releaseLock();
		writer.releaseLock();
		await port.close().catch(() => {});
	}
}

async function flashRp(usb: USBDevice, image: Uint8Array, progress: (pct: number) => void) {
	try {
		await usb.open();
	} catch (e) {
		if ((e as Error).name === 'SecurityError')
			throw new Error(
				'The system does not let the browser open the RP2040. On Linux run the commands below once, then try again.',
			);
		throw e;
	}
	try {
		if (!usb.configuration) await usb.selectConfiguration(1);
		const iface = usb.configuration?.interfaces.find((i) => i.alternate.interfaceClass === 0xff);
		const epIn = iface?.alternate.endpoints.find((e) => e.direction === 'in');
		const epOut = iface?.alternate.endpoints.find((e) => e.direction === 'out');
		if (!iface || !epIn || !epOut) throw new Error('this RP2040 bootloader has no PICOBOOT interface');
		await usb.claimInterface(iface.interfaceNumber);
		await picobootFlash(
			usb,
			{ iface: iface.interfaceNumber, epIn: epIn.endpointNumber, epOut: epOut.endpointNumber },
			FLASH_BASE.rp2040,
			image,
			progress,
		);
	} finally {
		await usb.close().catch(() => {});
	}
}

class XsFlashState {
	builds = $state<XsBuilds | null>(null);
	error = $state('');
	busy = $state<XsBoard | null>(null);
	message = $state<{ board: XsBoard; ok: boolean | null; text: string } | null>(null);

	async load() {
		try {
			const r = await fetch('./xs/builds.json', { cache: 'no-store' });
			if (!r.ok) throw new Error(`HTTP ${r.status}`);
			this.builds = await r.json();
			this.error = '';
		} catch (e) {
			this.error = `Could not load the builds: ${(e as Error).message}`;
		}
	}

	url(board: XsBoard) {
		return this.builds ? `./xs/${this.builds[board].file}` : '';
	}

	private say(board: XsBoard, ok: boolean | null, text: string) {
		this.message = { board, ok, text };
		if (ok !== null) logs[ok ? 'ok' : 'error'](`${board}: ${text}`);
	}

	private async image(board: XsBoard) {
		this.say(board, null, 'Downloading…');
		const r = await fetch(this.url(board), { cache: 'no-store' });
		if (!r.ok) throw new Error(`download failed: HTTP ${r.status}`);
		return uf2Image(board, await r.arrayBuffer());
	}

	async flash(board: XsBoard) {
		if (!canFlash[board] || !this.builds || this.busy) return;
		this.busy = board;
		this.message = null;
		const progress = (pct: number) => this.say(board, null, `Writing ${pct}% — do not unplug the board.`);
		try {
			// The choosers come first: the browser only shows them right after a click.
			if (board === 'nrf52840') {
				const port = await nav.serial!.requestPort({ filters: NRF_BOOT });
				const image = await this.image(board);
				this.say(board, null, 'Erasing…');
				await flashNrf(port, image, progress, () => this.say(board, null, 'Installing — do not unplug the board.'));
			} else {
				const usb = await nav.usb.requestDevice({ filters: [RP_BOOT] });
				await flashRp(usb, await this.image(board), progress);
			}
			this.say(board, true, 'Done. The board restarted with the new firmware.');
		} catch (e) {
			const err = e as Error;
			// Closing the chooser without a choice is not an error.
			if (err.name === 'NotFoundError') this.message = null;
			else this.say(board, false, err.message);
		} finally {
			this.busy = null;
		}
	}
}

/** The newest XS images and writing them to a board in its bootloader. */
export const xsflash = new XsFlashState();
