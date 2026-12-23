import { Logger } from './logger';
import { CLASS_MAP_EXPORT_PREFIX, COMPAT_EXPORT_PREFIX, EXPORT_ALL_EXPORT_PREFIX, INTERNAL_EXPORT_PREFIX } from './export-prefixes';

declare global {
	interface Window {
		webpackChunksteamui: any;
	}
}

const logger = new Logger('Webpack');

// In most case an object with getters for each property. Look for the first call to r.d in the module, usually near or at the top.
export type ModuleID = string; // number string
export type Module = any;
export type Export = any;
type FilterFn = (module: any) => boolean;
type ExportFilterFn = (moduleExport: any, exportName?: any) => boolean;
type FindFn = (module: any) => any;

export let modules = new Map<ModuleID, Module>();

export const millenniumClassMaps: Record<string, string>[] = [];

export interface VirtualModule {
	view: Module;
	values: Module;
}

let virtualModuleProvider: (() => VirtualModule[]) | undefined;

export function registerVirtualModules(provider: () => VirtualModule[]) {
	virtualModuleProvider = provider;
}

function virtualModules(): VirtualModule[] {
	return virtualModuleProvider?.() ?? [];
}

const sourceCache = new WeakMap<Function, string>();

export function sourceOf(value: unknown): string {
	if (typeof value !== 'function') return '';

	let source = sourceCache.get(value);
	if (source === undefined) {
		try {
			source = Function.prototype.toString.call(value).replace(/`([^`\\$]*)`/g, '"$1"');
		} catch {
			source = '';
		}
		sourceCache.set(value, source);
	}
	return source;
}

export function isCssHash(hash: string): boolean {
	const len = hash.length;
	if (len < 18 || len > 30) return false;
	if (!/^[A-Za-z0-9_-]+$/.test(hash)) return false;

	const hasDigit = /[0-9]/.test(hash);
	const hasConsecUpper = /[A-Z]{2}/.test(hash);
	const hasUpper = /[A-Z]/.test(hash);
	const hasHyphenMixed = hash.includes('-') && (hasDigit || hasUpper);

	return hasDigit || hasConsecUpper || hasHyphenMixed;
}

export function firstClass(value: string): string {
	const parts = value.split(' ');
	return parts.length === 2 ? parts[0] : value;
}

export function isClassModule(m: Module): boolean {
	if (typeof m !== 'object' || m == null || m.__esModule) return false;
	const keys = Object.keys(m);
	if (keys.length === 0) return false;

	let hasHash = false;
	for (const k of keys) {
		if (Object.getOwnPropertyDescriptor(m, k)?.get || typeof m[k] !== 'string') return false;
		if (isCssHash(firstClass(m[k]))) hasHash = true;
	}
	return hasHash;
}

const resolvedModuleCache = new WeakMap<object, Module>();

function resolveModule(m: Module): Module {
	if (typeof m !== 'object' || m == null) return m;

	const cached = resolvedModuleCache.get(m);
	if (cached !== undefined) return cached;

	const resolved = isClassModule(m) ? Object.fromEntries((Object.entries(m) as [string, string][]).map(([key, value]) => [key, firstClass(value)])) : m;
	resolvedModuleCache.set(m, resolved);
	return resolved;
}

function initModuleCache() {
	// Webpack 5, currently on beta
	// Generate a fake module ID
	const id = Symbol('@steambrew/client');
	let webpackRequire!: ((id: any) => Module) & { m: object };
	// Insert our module in a new chunk.
	// The module will then be called with webpack's internal require function as its first argument
	window.webpackChunksteamui.push([
		[id],
		{},
		(r: any) => {
			webpackRequire = r;
		},
	]);

	// Loop over every module ID
	for (let id of Object.keys(webpackRequire.m)) {
		try {
			const module = webpackRequire(id);
			if (module) {
				modules.set(id, module);
			}
		} catch (e) {
			logger.debug('Ignoring require error for module', id, e);
		}
	}
}

const CJS_THUNK_PATTERN = /exports\s*:\s*\{\s*\}/;

function isCjsThunk(value: unknown): value is () => Module {
	if (typeof value !== 'function' || value.length !== 0) return false;
	const source = Function.prototype.toString.call(value);
	return source.length < 200 && CJS_THUNK_PATTERN.test(source);
}

function collectModuleUrls(): string[] {
	const urls = new Set<string>();

	document.querySelectorAll<HTMLLinkElement>('link[rel="modulepreload"]').forEach((link) => urls.add(link.href));
	document.querySelectorAll<HTMLScriptElement>('script[type="module"][src]').forEach((script) => urls.add(script.src));
	performance.getEntriesByType('resource').forEach((entry) => {
		if (/\.js(\?|$)/.test(entry.name)) urls.add(entry.name);
	});

	return [...urls].filter((url) => {
		try {
			return new URL(url).origin === location.origin;
		} catch {
			return false;
		}
	});
}

async function importChunk(url: string): Promise<{ chunkName: string; namespace: Module } | undefined> {
	const chunkName = new URL(url).pathname.split('/').pop() as string;

	try {
		return { chunkName, namespace: await import(url) };
	} catch (e) {
		logger.debug('Ignoring import error for chunk', chunkName, e);
		return undefined;
	}
}

async function initEsmModuleCache() {
	const imported = await Promise.all(collectModuleUrls().map(importChunk));

	for (const entry of imported) {
		if (!entry) continue;
		const { chunkName, namespace } = entry;

		modules.set(chunkName, namespace);

		for (const exportName of Object.keys(namespace)) {
			const exported = namespace[exportName];
			if (!isCjsThunk(exported)) continue;

			try {
				const resolved = exported();
				if (resolved) modules.set(`${chunkName}:${exportName}`, resolved);
			} catch (e) {
				logger.debug('Ignoring require error for module', chunkName, exportName, e);
			}
		}
	}
}

const hookInternals: Record<string, any> = {};
let hookExportsPresent = false;

export const hookInternal = (name: string): any => hookInternals[name];

export const hasHookExports = (): boolean => hookExportsPresent;

function collectMillenniumExports() {
	for (const namespace of modules.values()) {
		for (const key of Object.keys(namespace)) {
			if (key.startsWith(EXPORT_ALL_EXPORT_PREFIX)) hookExportsPresent = true;
			if (key.startsWith(INTERNAL_EXPORT_PREFIX)) hookInternals[key.slice(INTERNAL_EXPORT_PREFIX.length)] = namespace[key];
			else if (key.startsWith(CLASS_MAP_EXPORT_PREFIX)) millenniumClassMaps.push(namespace[key]);
		}
	}
}

if (window.webpackChunksteamui) {
	initModuleCache();
} else {
	await initEsmModuleCache();
	collectMillenniumExports();
	if (!hookExportsPresent) {
		logger.warn(
			`None of the ${modules.size} loaded Steam modules carry Millennium's hook exports, so they were served unpatched. ` +
				'Components that depend on them (Route, PanelSection, BBCodeParser, Marquee, ProgressBar, SteamSpinner) will be undefined.',
		);
	}
}

const naturalViews = new WeakMap<Module, Module>();

function naturalView(m: Module): Module {
	if (typeof m !== 'object' || m == null) return m;

	let view = naturalViews.get(m);
	if (view !== undefined) return view;

	view = m;
	for (const key in m) {
		if (!key.startsWith(EXPORT_ALL_EXPORT_PREFIX)) continue;

		const live: Module = {};
		for (const name of Object.keys(m)) {
			if (name.startsWith(EXPORT_ALL_EXPORT_PREFIX)) continue;
			Object.defineProperty(live, name, {
				enumerable: true,
				get: () => {
					try {
						return m[name];
					} catch {
						return undefined;
					}
				},
			});
		}
		view = live;
		break;
	}

	naturalViews.set(m, view);
	return view;
}

function extendedModules(): Module[] {
	const extended: Module[] = [];
	for (const m of modules.values()) {
		if (naturalView(m) !== m) extended.push(m);
	}
	return extended;
}

export function forEachExport(visit: (value: any, name: string, moduleId: string) => void) {
	for (const [id, m] of modules) {
		if (typeof m !== 'object' || m == null) continue;
		for (const name in m) {
			if (name.startsWith(INTERNAL_EXPORT_PREFIX) || name.startsWith(CLASS_MAP_EXPORT_PREFIX) || name.startsWith(COMPAT_EXPORT_PREFIX)) continue;
			try {
				visit(m[name], name, id);
			} catch {}
		}
	}
}

export const findModule = (filter: FilterFn) => {
	for (const m of modules.values()) {
		const view = naturalView(m);
		if (m.default && filter(m.default)) return resolveModule(m.default);
		if (filter(view)) return resolveModule(view);
	}

	for (const m of virtualModules()) {
		if (filter(m.view)) return m.values;
	}

	for (const m of extendedModules()) {
		if (filter(m)) return resolveModule(m);
	}
};

export const findModuleDetailsByExport = (
	filter: ExportFilterFn,
	minExports?: number,
): [module: Module | undefined, moduleExport: any, exportName: any, moduleID: string | undefined] => {
	const search = (id: string, m: Module, extended: boolean): ReturnType<typeof findModuleDetailsByExport> | undefined => {
		const candidates = extended ? [m] : [m.default, naturalView(m)];
		for (const mod of candidates) {
			if (typeof mod !== 'object') continue;
			if (minExports && Object.keys(mod).length < minExports) continue;
			for (let exportName in mod) {
				if (mod?.[exportName]) {
					try {
						if (filter(mod[exportName], exportName)) return [mod, mod[exportName], exportName, id];
					} catch {}
				}
			}
		}
		return undefined;
	};

	for (const [id, m] of modules) {
		if (!m) continue;
		const found = search(id, m, false);
		if (found) return found;
	}

	for (const [id, m] of modules) {
		if (!m || naturalView(m) === m) continue;
		const found = search(id, m, true);
		if (found) return found;
	}

	return [undefined, undefined, undefined, undefined];
};

export const findModuleByExport = (filter: ExportFilterFn, minExports?: number) => {
	return findModuleDetailsByExport(filter, minExports)?.[0];
};

export const findModuleExport = (filter: ExportFilterFn, minExports?: number) => {
	return findModuleDetailsByExport(filter, minExports)?.[1];
};

/**
 * @deprecated use findModuleExport instead
 */
export const findModuleChild = (filter: FindFn) => {
	for (const m of modules.values()) {
		for (const mod of [m.default, naturalView(m)]) {
			const filterRes = filter(mod);
			if (filterRes) {
				return filterRes;
			} else {
				continue;
			}
		}
	}

	for (const m of virtualModules()) {
		const filterRes = filter(m.view);
		if (filterRes) return filterRes;
	}

	for (const m of extendedModules()) {
		const filterRes = filter(m);
		if (filterRes) return filterRes;
	}
};

/**
 * @deprecated use createModuleMapping instead
 */
export const findAllModules = (filter: FilterFn) => {
	const out = [];

	for (const m of modules.values()) {
		const view = naturalView(m);
		if (m.default && filter(m.default)) out.push(resolveModule(m.default));
		if (filter(view)) out.push(resolveModule(view));
	}

	for (const m of virtualModules()) {
		if (filter(m.view)) out.push(m.values);
	}

	return out;
};

export const createModuleMapping = (filter: FilterFn) => {
	const mapping = new Map<ModuleID, Module>();

	for (const [id, m] of modules) {
		const view = naturalView(m);
		if (m.default && filter(m.default)) mapping.set(id, resolveModule(m.default));
		if (filter(view)) mapping.set(id, resolveModule(view));
	}

	return mapping;
};

export const CommonUIModule = findModule((m: Module) => {
	if (typeof m !== 'object') return false;
	if (Object.keys(m).length <= 60) return false;

	let hasContext = false;
	let hasDialogButton = false;
	for (let prop in m) {
		const value = m[prop];
		if (value?.contextType?._currentValue) hasContext = true;
		else if (!hasDialogButton && sourceOf(value?.render).includes('"DialogButton","_DialogLayout"')) hasDialogButton = true;
		if (hasContext && hasDialogButton) return true;
	}
	return false;
});

export const ReactRouter = findModuleByExport((e) => e.computeRootMatch);
