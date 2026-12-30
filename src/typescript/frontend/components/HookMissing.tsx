/**
 * ==================================================
 *   _____ _ _ _             _
 *  |     |_| | |___ ___ ___|_|_ _ _____
 *  | | | | | | | -_|   |   | | | |     |
 *  |_|_|_|_|_|_|___|_|_|_|_|_|___|_|_|_|
 *
 * ==================================================
 *
 * Copyright (c) 2026 Project Millennium
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in all
 * copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 * AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
 * SOFTWARE.
 */

import { callOriginal, hasHookExports, Patch, pluginSelf, replacePatch } from '@steambrew/sdk';
import { CSSProperties, FC, useEffect, useState } from 'react';
import { configReady } from '../patcher';
import { OSType } from '../types';
import { locale } from '../utils/localization-manager';

/**
 * On Steam builds that use ES modules, the web helper hook exports the components Millennium's UI is made of.
 * If the hook never loaded, they are undefined and rendering them fails with React error #130.
 */
export const isHookMissing = (): boolean => !window.webpackChunksteamui && !hasHookExports();

const cardStyle: CSSProperties = {
	boxSizing: 'border-box',
	maxWidth: '460px',
	padding: '16px',
	borderRadius: '4px',
	background: '#23262e',
	boxShadow: '0 4px 16px rgba(0, 0, 0, .5)',
	color: '#dcdedf',
	fontSize: '14px',
	lineHeight: '20px',
	userSelect: 'text',
};

/** Only plain elements in here, Steam's own components may be missing. */
const HookMissingCard: FC<{ onDismiss?: () => void }> = ({ onDismiss }) => {
	const [isWindows, setIsWindows] = useState(false);

	useEffect(() => {
		let cancelled = false;

		/** the platform is only known once the startup config has arrived */
		configReady.then(() => {
			if (!cancelled) setIsWindows(pluginSelf.platformType === OSType.Windows);
		});

		return () => {
			cancelled = true;
		};
	}, []);

	return (
		<div style={cardStyle} role="alert">
			<div style={{ marginBottom: '8px', color: '#fff', fontSize: '16px', fontWeight: 700 }}>{locale.hookMissingTitle}</div>
			<div>{locale.hookMissingBody}</div>
			{isWindows && <div style={{ marginTop: '8px' }}>{locale.hookMissingBodyWindows}</div>}
			{onDismiss && (
				<button style={{ marginTop: '12px', padding: '6px 16px' }} onClick={onDismiss}>
					{locale.strDismiss}
				</button>
			)}
		</div>
	);
};

const BROWSER_POLL_INTERVAL_MS = 100;

function hideMainBrowser(): () => void {
	const getBrowser = () => (typeof MainWindowBrowserManager === 'undefined' ? undefined : MainWindowBrowserManager?.m_browser);
	let patch: Patch | undefined;
	let shouldBeVisible = false;
	let isHiding = true;

	const hide = () => {
		const browser = getBrowser();
		if (!browser?.SetVisible || browser.SetVisible === patch?.patchedFunction) return;

		shouldBeVisible = MainWindowBrowserManager.m_lastLocation?.pathname?.startsWith('/browser/') ?? false;
		patch = replacePatch(browser, 'SetVisible', (args) => {
			if (isHiding) {
				shouldBeVisible = args[0] as boolean;
				args[0] = false;
			}
			return callOriginal;
		});
		patch.original.call(browser, false);
	};

	hide();
	const interval = setInterval(hide, BROWSER_POLL_INTERVAL_MS);

	return () => {
		clearInterval(interval);
		isHiding = false;

		const browser = getBrowser();
		if (patch && browser?.SetVisible === patch.patchedFunction) patch.unpatch();
		if (shouldBeVisible) browser?.SetVisible?.(true);
	};
}

/** Shown in the main window instead of the sidebar. */
export const HookMissingNotice: FC = () => {
	const [dismissed, setDismissed] = useState(false);

	useEffect(() => {
		if (dismissed) return undefined;
		return hideMainBrowser();
	}, [dismissed]);

	if (dismissed) return null;

	return (
		<div style={{ position: 'fixed', right: '16px', bottom: '64px', zIndex: 9999 }}>
			<HookMissingCard onDismiss={() => setDismissed(true)} />
		</div>
	);
};

/** Shown instead of the settings page. */
export const HookMissingPage: FC = () => (
	<div style={{ display: 'flex', alignItems: 'center', justifyContent: 'center', height: '100%', padding: '64px 16px' }}>
		<HookMissingCard />
	</div>
);
