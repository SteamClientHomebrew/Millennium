import { afterAll, beforeAll, expect, test } from 'bun:test';
import { addThemeStyleSheet, reloadThemeStyles } from '../../frontend/patcher/ThemeStyles';

const root = 'https://millennium.host/v1/themes/Test Theme/';
const palette = root + 'palette.css?variant=dark';
const settings = (window as any).happyDOM.settings;
const { disableCSSFileLoading, handleDisabledFileLoadingAsSuccess } = settings;
beforeAll(() => {
	settings.disableCSSFileLoading = true;
	settings.handleDisabledFileLoadingAsSuccess = true;
});
afterAll(() => {
	Object.assign(settings, { disableCSSFileLoading, handleDisabledFileLoadingAsSuccess });
});

function createDocument() {
	const doc = document.implementation.createHTMLDocument();
	// Suppress happy-dom's synchronous load so the test controls completion order.
	doc.addEventListener('load', (event) => event.stopImmediatePropagation(), true);
	return doc;
}

function finish(link: HTMLLinkElement) {
	link.onload?.(new Event('load'));
}

test('reload replaces only matching theme sheets in place across windows', () => {
	const windows = [createDocument(), createDocument()];
	for (const doc of windows) {
		addThemeStyleSheet(doc, palette);
		addThemeStyleSheet(doc, 'https://millennium.host/v1/themes/Other/one.css');
		doc.head.appendChild(doc.createElement('style')).id = 'MillenniumQuickCss';
	}
	reloadThemeStyles(windows, root);
	for (const doc of windows) {
		const links = doc.querySelectorAll('link');
		expect(links).toHaveLength(3);
		expect(links[1].href).toContain('variant=dark&millennium-reload=');
		finish(links[1]);
		addThemeStyleSheet(doc, palette);
		expect(doc.querySelectorAll('link')).toHaveLength(2);
		expect(doc.querySelector('link')).toBe(links[1]);
		expect(links[1].nextElementSibling).toBe(links[2]);
		expect(links[2].nextElementSibling?.id).toBe('MillenniumQuickCss');
	}
	const later = createDocument();
	addThemeStyleSheet(later, palette);
	expect(later.querySelector('link')?.href).toBe(windows[0].querySelector('link')?.href);
});

test('a late load and a failed reload keep the last working sheet', () => {
	const doc = createDocument();
	addThemeStyleSheet(doc, palette);
	const original = doc.querySelector('link')!;
	reloadThemeStyles([doc], root);
	const stale = original.nextElementSibling as HTMLLinkElement;
	reloadThemeStyles([doc], root);
	const latest = original.nextElementSibling!;
	expect(latest).not.toBe(stale);
	finish(stale);
	latest.dispatchEvent(new Event('error'));
	expect(doc.querySelectorAll('link')).toHaveLength(1);
	expect(doc.querySelector('link')).toBe(original);
});
