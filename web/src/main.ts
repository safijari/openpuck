import { mount } from 'svelte';
import './app.css';
import App from './App.svelte';

// An update replaces the lazily loaded files, so a page opened before it cannot
// load them any more. Once a minute at most: offline, a reload would not help.
window.addEventListener('vite:preloadError', () => {
	const last = Number(sessionStorage.getItem('openpuck-stale-reload'));
	if (Date.now() - last < 60_000) return;
	sessionStorage.setItem('openpuck-stale-reload', String(Date.now()));
	location.reload();
});

export default mount(App, { target: document.getElementById('app')! });
