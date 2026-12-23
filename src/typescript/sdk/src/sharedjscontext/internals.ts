import { findClass } from './class-mapper';
import { Logger } from './logger';
import { forEachExport, hasHookExports, hookInternal, sourceOf } from './module-registry';

const logger = new Logger('Internals');

interface InternalDefinition {
	name: string;
	needle: string;
	pattern: RegExp;
}

const DEFINITIONS: InternalDefinition[] = [
	{ name: 'ProgressBar', needle: 'nProgress:', pattern: /^function [\w$]+\([\w$]+\)\{let\{nProgress:[\w$]+,nTransitionSec:[\w$]+=1,margin:/ },
	{ name: 'ProgressBarItem', needle: 'nTransitionSec:', pattern: /\{indeterminate:[\w$]+,nTransitionSec:[\w$]+,nProgress:[\w$]+,childrenContainerWidth:/ },
	{ name: 'Marquee', needle: 'e.play??!0', pattern: /e\.play\?\?!0.*e\.direction\?\?"left"/ },
	{ name: 'SteamSpinner', needle: 'strMovieUrl', pattern: /background:[\w$]+\}=e;.*strMovieUrl/ },
	{ name: 'SidebarNavigation', needle: 'fnSetNavigateToPage', pattern: /\{pages:[\w$]+,fnSetNavigateToPage:[\w$]+,disableRouteReporting:/ },
	{ name: 'Route', needle: 'routePath:', pattern: /routePath:[\w$]+\.match\?\.path/ },
	{
		name: 'BBCodeParser',
		needle: 'ElementAccumulator',
		pattern: /^class [\w$]+ extends [\w$]+\.Component\{parser;constructor\([\w$]+\)\{super\([\w$]+\),this\.parser=new [\w$]+\([\w$]+\.BBCodeDictionary,[\w$]+\.ElementAccumulator,/,
	},
	{
		name: 'PanelSection',
		needle: '.spinner&&(0,',
		pattern:
			/^function [\w$]+\([\w$]+\)\{let\{title:[\w$]+,children:[\w$]+\}=[\w$]+;return\(0,[\w$]+\.jsxs\)\("div",\{className:[\w$]+,children:\[[\w$]+&&\(0,[\w$]+\.jsxs\)\("div",\{className:"[\w$-]+",children:\[\(0,[\w$]+\.jsx\)\("div",\{className:"[\w$-]+",children:[\w$]+\}\),[\w$]+\.spinner&&/,
	},
	{
		name: 'CollectionSortDropdown',
		needle: 'onSortChangeCallback(',
		pattern: /^class extends [\w$.]+\{[\s\S]*OnChange\([\w$]+\)\{this\.props\.onSortChangeCallback\(/,
	},
	{
		name: 'LibraryItemCapsule',
		needle: 'BHasVerticalCapsule(){',
		pattern: /^class extends [\w$.]+\{[\s\S]*BHasVerticalCapsule\(\)\{return this\.props\.app&&this\.props\.app\.appid==this\.state\.nCurrentVerticalCapsuleAppId/,
	},
];

const ROW_MAX_SOURCE_LENGTH = 400;
const ROW_NEEDLE = '"div",{';

const resolved: Record<string, any> = {};
let scanned = false;

function scan() {
	scanned = true;

	const matches = new Map<string, Set<any>>();
	const moduleOf = new Map<any, string>();
	const rowCandidates = new Map<any, { render: (...args: any[]) => any; moduleId: string }>();

	forEachExport((value, _name, moduleId) => {
		if (value && typeof value === 'object' && typeof value.render === 'function') {
			const renderSource = sourceOf(value.render);
			if (renderSource.length < ROW_MAX_SOURCE_LENGTH && renderSource.includes(ROW_NEEDLE) && renderSource.includes('role:')) {
				rowCandidates.set(value, { render: value.render, moduleId });
			}
			return;
		}

		if (typeof value !== 'function') return;

		const source = sourceOf(value);
		for (const definition of DEFINITIONS) {
			if (!source.includes(definition.needle) || !definition.pattern.test(source)) continue;
			(matches.get(definition.name) ?? matches.set(definition.name, new Set()).get(definition.name)!).add(value);
			moduleOf.set(value, moduleId);
		}
	});

	for (const definition of DEFINITIONS) {
		const found = matches.get(definition.name);
		if (found?.size === 1) resolved[definition.name] = [...found][0];
		else if (found && found.size > 1) logger.warn(`Internal '${definition.name}' matched ${found.size} exports, not using any`);
		else logger.warn(`Internal '${definition.name}' was not found in any Steam module`);
	}

	const rowClass = findClass('PanelSectionRow');
	const sectionModule = moduleOf.get(resolved.PanelSection);
	if (typeof rowClass !== 'string' || sectionModule === undefined) return;

	const rows = [...rowCandidates].filter(([, { render, moduleId }]) => {
		if (moduleId !== sectionModule) return false;

		try {
			return String(render({}, null)?.props?.className ?? '').includes(rowClass);
		} catch {
			return false;
		}
	});
	if (rows.length === 1) resolved.PanelSectionRow = rows[0][0];
	else if (rows.length > 1) logger.warn(`Internal 'PanelSectionRow' matched ${rows.length} exports, not using any`);
}

export function nativeInternal<T = any>(name: string): T | undefined {
	const fromHook = hookInternal(name);
	if (fromHook !== undefined) return fromHook;

	if (!scanned && hasHookExports()) scan();
	return resolved[name];
}
