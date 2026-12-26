// Minimal WebHID surface the pairing engine touches. Chrome/Edge ship it
// untyped; Firefox and Safari don't implement it at all, so every entry point
// in the store guards on `navigator.hid` existing.

interface HIDCollection {
	usagePage: number;
	usage: number;
}

interface HIDDevice {
	readonly opened: boolean;
	readonly vendorId: number;
	readonly productId: number;
	readonly serialNumber: string;
	readonly collections: HIDCollection[];
	open(): Promise<void>;
	close(): Promise<void>;
	// ArrayBufferView rather than BufferSource: TS 5.7+ types Uint8Array with an
	// ArrayBufferLike generic, and the strict BufferSource union rejects it.
	sendFeatureReport(reportId: number, data: ArrayBufferView | ArrayBuffer): Promise<void>;
	receiveFeatureReport(reportId: number): Promise<DataView>;
	addEventListener(type: 'connect' | 'disconnect', listener: (this: HIDDevice, ev: Event) => void): void;
	removeEventListener(type: 'connect' | 'disconnect', listener: (this: HIDDevice, ev: Event) => void): void;
	dispatchEvent(event: Event): boolean;
}

interface HIDDeviceRequestOptions {
	filters?: { vendorId?: number; productId?: number }[];
}

interface HID extends EventTarget {
	requestDevice(options?: HIDDeviceRequestOptions): Promise<HIDDevice[]>;
	getDevices(): Promise<HIDDevice[]>;
}

interface Navigator {
	hid?: HID;
}
