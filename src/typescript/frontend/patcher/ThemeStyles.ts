type ThemeSheet = { current: HTMLLinkElement; pending?: HTMLLinkElement };

// Keep the original URL as the patch identity, even after a cache-busted reload.
const sheets = new WeakMap<Document, Map<string, ThemeSheet>>();
let revision = 0;

function versionedUrl(href: string) {
	if (!revision) return href;
	const url = new URL(href);
	url.searchParams.set('millennium-reload', String(revision));
	return url.href;
}

export function addThemeStyleSheet(document: Document, href: string) {
	let entries = sheets.get(document);
	if (!entries) {
		entries = new Map();
		sheets.set(document, entries);
	}
	if (entries.get(href)?.current.isConnected) return;
	if (Array.from(document.querySelectorAll('link[href]')).some((link) => link.getAttribute('href') === href)) return;

	const current = Object.assign(document.createElement('link'), {
		href: versionedUrl(href),
		rel: 'stylesheet',
		id: 'millennium-injected',
	});
	entries.set(href, { current });
	document.head.appendChild(current);
}

export function reloadThemeStyles(documents: Iterable<Document>, themeRoot: string) {
	revision = Math.max(Date.now(), revision + 1);
	for (const document of documents) {
		const entries = sheets.get(document);
		if (!entries) continue;

		for (const [href, sheet] of entries) {
			if (!href.startsWith(themeRoot) || !sheet.current.isConnected) continue;
			// Leave the working sheet in place until the replacement loads. A
			// second save supersedes the pending request, even if it finishes last.
			sheet.pending?.remove();
			const next = sheet.current.cloneNode(false) as HTMLLinkElement;
			sheet.pending = next;
			next.href = versionedUrl(href);
			next.onload = () => {
				if (sheet.pending !== next) return;
				sheet.current.remove();
				sheet.current = next;
				sheet.pending = undefined;
			};
			next.onerror = () => {
				next.remove();
				if (sheet.pending === next) sheet.pending = undefined;
			};
			sheet.current.after(next);
		}
	}
}
