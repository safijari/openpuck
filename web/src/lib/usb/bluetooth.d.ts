// Minimal Web Bluetooth surface the BLE console transport touches. Chrome/Edge
// ship it untyped, and Firefox and Safari don't implement it at all, so every
// entry point guards on `navigator.bluetooth` existing. Same convention as
// hid.d.ts: hand-rolled instead of a dependency, because we use a sliver of it.

interface BTCharacteristic {
	readonly value: DataView | null;
	writeValueWithResponse(value: BufferSource): Promise<void>;
	startNotifications(): Promise<BTCharacteristic>;
	stopNotifications(): Promise<BTCharacteristic>;
	addEventListener(type: 'characteristicvaluechanged', listener: (ev: Event) => void): void;
	removeEventListener(type: 'characteristicvaluechanged', listener: (ev: Event) => void): void;
}

interface BTService {
	getCharacteristic(uuid: string): Promise<BTCharacteristic>;
}

interface BTServer {
	readonly connected: boolean;
	connect(): Promise<BTServer>;
	getPrimaryService(uuid: string): Promise<BTService>;
	disconnect(): void;
}

interface BTDevice {
	readonly name?: string;
	readonly id: string;
	readonly gatt?: BTServer;
	readonly watchingAdvertisements?: boolean;
	/** Only with chrome://flags/#enable-experimental-web-platform-features. */
	watchAdvertisements?(options?: { signal?: AbortSignal }): Promise<void>;
	addEventListener(type: 'gattserverdisconnected' | 'advertisementreceived', listener: (ev: Event) => void): void;
	removeEventListener(type: 'gattserverdisconnected' | 'advertisementreceived', listener: (ev: Event) => void): void;
}

interface BTRequestOptions {
	filters?: { services?: string[]; namePrefix?: string }[];
	optionalServices?: string[];
}

interface BT {
	requestDevice(options?: BTRequestOptions): Promise<BTDevice>;
	/** Devices this origin was already granted; behind a flag, like watchAdvertisements. */
	getDevices?(): Promise<BTDevice[]>;
}

interface Navigator {
	bluetooth?: BT;
}
