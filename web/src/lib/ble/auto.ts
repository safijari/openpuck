// The puck the panel connects to over Bluetooth by itself. The id is the
// browser's own, valid for this origin only, so it belongs in localStorage and
// not in the puck's settings.

const KEY = 'openpuck-auto-ble';

export interface AutoBle {
	id: string;
	name: string;
}

export function loadAutoBle(): AutoBle | null {
	try {
		const v = JSON.parse(localStorage.getItem(KEY) ?? 'null') as Partial<AutoBle> | null;
		return typeof v?.id === 'string' ? { id: v.id, name: String(v.name ?? 'puck') } : null;
	} catch {
		return null;
	}
}

export function saveAutoBle(v: AutoBle | null) {
	try {
		if (v) localStorage.setItem(KEY, JSON.stringify(v));
		else localStorage.removeItem(KEY);
	} catch {
		// Storage blocked: the choice lasts until the page is closed.
	}
}
