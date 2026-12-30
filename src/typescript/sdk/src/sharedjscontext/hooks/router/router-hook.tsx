import { FC, JSX, ReactElement, ReactNode, cloneElement, createElement, useEffect } from 'react';
import type { Route } from 'react-router';

import { MillenniumGlobalComponentsState, MillenniumGlobalComponentsStateContextProvider, useMillenniumGlobalComponentsState } from './GlobalComponentsState';
import { MillenniumRouterState, MillenniumRouterStateContextProvider, RoutePatch, RouterEntry, useMillenniumRouterState } from './MillenniumRouterState';
import { Logger } from '../../logger';
import { EUIMode } from '../../globals/steam-client/shared';
import { afterPatch, findInReactTree, findInTree, getReactRoot, injectFCTrampoline, Patch, sleep, wrapReactType } from '../../utils';
import { findModuleByExport } from '../../module-registry';
import { nativeInternal } from '../../internals';
import { ErrorBoundary } from '../../components';

declare global {
	interface Window {
		__ROUTER_HOOK_INSTANCE: any;
		MILLENNIUM_STEAM_FORCE_RERENDER?: () => void;
		__millennium_registry?: {
			available?: Record<string, boolean>;
			register: (name: string, wrapper?: (original: (...args: any[]) => any, ...args: any[]) => any) => void;
		};
	}
}

const DESKTOP_ROUTER_WRAPPER = 'DesktopRouter';

function RouterSetupEmitter({ onRendered }: { onRendered: () => void }) {
	useEffect(() => {
		const timer = setTimeout(onRendered, 250);
		return () => clearTimeout(timer);
	}, []);
	return null;
}

const isPatched = Symbol('is patched');

class RouterHook extends Logger {
	private routerState: MillenniumRouterState = new MillenniumRouterState();
	private globalComponentsState: MillenniumGlobalComponentsState = new MillenniumGlobalComponentsState();
	private renderedComponents = new Map<EUIMode, ReactElement[]>([
		[EUIMode.GamePad, []],
		[EUIMode.Desktop, []],
	]);
	private Route: any;
	private DesktopRoute: any;
	private wrappedDesktopLibraryMemo?: any;
	private MillenniumGamepadRouterWrapper = this.gamepadRouterWrapper.bind(this);
	private MillenniumDesktopRouterWrapper = this.desktopRouterWrapper.bind(this);
	private MillenniumGlobalComponentsWrapper = this.globalComponentsWrapper.bind(this);
	// Both modes have routes with the same path (e.g. /library), so the originals are kept per mode.
	private toReplace = new Map<EUIMode, Map<string, ReactNode>>([
		[EUIMode.GamePad, new Map()],
		[EUIMode.Desktop, new Map()],
	]);
	private desktopRouterPatch?: Patch;
	private gamepadRouterPatch?: Patch;
	private modeChangeRegistration?: any;
	private patchedModes = new Set<number>();
	public routes?: any[];

	private setupListeners: (() => void)[] = [];
	private isSetupEmitted = false;

	constructor() {
		super('RouterHook');

		window.__ROUTER_HOOK_INSTANCE?.deinit?.();
		window.__ROUTER_HOOK_INSTANCE = this;

		const nativeRoute = nativeInternal('Route');
		const reactRouterStackModule = nativeRoute ? undefined : findModuleByExport((e) => e == 'router-backstack', 20);
		if (nativeRoute) {
			this.Route = nativeRoute;
		} else if (reactRouterStackModule) {
			this.Route =
				Object.values(reactRouterStackModule).find((e) => typeof e == 'function' && /routePath:[\w$]+\.match\?\.path./.test(e.toString())) ||
				Object.values(reactRouterStackModule).find((e) => typeof e == 'function' && /routePath:null===\(.=.\.match\)/.test(e.toString()));
			if (!this.Route) {
				this.error('Failed to find Route component');
			}
		} else {
			this.error('Failed to find router stack module');
		}

		const routerModule = findModuleByExport((e) => e?.displayName == 'Router');
		if (routerModule) {
			this.DesktopRoute = Object.values(routerModule).find((e) => typeof e == 'function' && e?.prototype?.render?.toString()?.includes('props.computedMatch'));
			if (!this.DesktopRoute) {
				this.error('Failed to find DesktopRoute component');
			}
		} else {
			this.error('Failed to find router module, desktop routes will not work');
		}

		this.modeChangeRegistration = SteamClient.UI.RegisterForUIModeChanged((mode: EUIMode) => {
			this.debug(`UI mode changed to ${mode}`);
			if (this.patchedModes.has(mode)) return;
			this.patchedModes.add(mode);
			this.debug(`Patching router for UI mode ${mode}`);
			switch (mode) {
				case EUIMode.GamePad:
					this.debug('Patching gamepad router');
					this.patchGamepadRouter();
					break;
				// Not fully implemented yet
				case EUIMode.Desktop:
					this.debug('Patching desktop router');
					this.patchDesktopRouter();
					break;
				default:
					this.warn(`Router patch not implemented for UI mode ${mode}`);
					break;
			}
		});
	}

	private async patchGamepadRouter() {
		const root = getReactRoot(document.getElementById('root') as any);
		const findRouterNode = () => findInReactTree(root, (node) => typeof node?.pendingProps?.loggedIn == 'undefined' && node?.type?.toString().includes('Settings.Root()'));
		await this.waitForUnlock();
		let routerNode = findRouterNode();
		while (!routerNode) {
			await sleep(1);
			await this.waitForUnlock();
			routerNode = findRouterNode();
		}
		if (routerNode) {
			// Patch the component globally
			this.gamepadRouterPatch = afterPatch(routerNode.elementType, 'type', this.handleGamepadRouterRender.bind(this));
			// Swap out the current instance
			routerNode.type = routerNode.elementType.type;
			if (routerNode?.alternate) {
				routerNode.alternate.type = routerNode.type;
			}
			// Force a full rerender via our custom error boundary
			const errorBoundaryNode = findInTree(routerNode, (e) => e?.stateNode?._millenniumForceRerender, {
				walkable: ['return'],
			});

			errorBoundaryNode?.stateNode?._millenniumForceRerender?.();
		}
	}

	private desktopRouterWrapper_ = (original: (...args: any[]) => any, ...args: any[]) => this.buildDesktopRouterElement(original(...args));

	private registerDesktopRouterWrapper(): boolean {
		const registry = window.__millennium_registry;
		if (!registry?.register || !registry.available?.[DESKTOP_ROUTER_WRAPPER]) return false;

		this.debug('Registering the desktop router wrapper');
		registry.register(DESKTOP_ROUTER_WRAPPER, this.desktopRouterWrapper_);
		window.MILLENNIUM_STEAM_FORCE_RERENDER = () => registry.register(DESKTOP_ROUTER_WRAPPER, this.desktopRouterWrapper_);
		return true;
	}

	private async patchDesktopRouter() {
		if (this.registerDesktopRouterWrapper()) return;

		const root = getReactRoot(document.getElementById('root') as any);
		const findRouterNode = () =>
			findInReactTree(root, (node) => {
				const typeStr = node?.elementType?.toString?.();
				return (
					typeStr &&
					typeStr?.includes('.IsMainDesktopWindow') &&
					typeStr?.includes('bShowDesktopUIContent') &&
					typeStr?.includes('bShowSuperNav') &&
					typeStr?.includes('bShowTitleBarControls')
				);
			});
		let routerNode = findRouterNode();
		while (!routerNode) {
			await sleep(1);
			routerNode = findRouterNode();
		}
		if (routerNode) {
			console.log('Found desktop router node', routerNode);

			// Patch the component globally
			const patchedRenderer = injectFCTrampoline(routerNode.elementType);
			this.desktopRouterPatch = afterPatch(patchedRenderer, 'component', this.handleDesktopRouterRender.bind(this));
			// Force a full rerender via our custom error boundary
			const errorBoundaryNode = findInTree(routerNode, (e) => e?.stateNode?._millenniumForceRerender, {
				walkable: ['return'],
			});

			window.MILLENNIUM_STEAM_FORCE_RERENDER = () => errorBoundaryNode?.stateNode?._millenniumForceRerender?.();
			errorBoundaryNode?.stateNode?._millenniumForceRerender?.();
		}
	}

	public async emitRouterSetup() {
		this.debug('Emitting router setup');
		if (this.setupListeners.length > 0) {
			this.setupListeners.forEach((cb) => cb());
			this.setupListeners = [];
		} else {
			this.debug('No router setup listeners registered');
		}
		this.isSetupEmitted = true;
	}

	public async registerForRouterSetup(callback: () => void) {
		if (this.isSetupEmitted) {
			callback();
			return;
		}

		this.setupListeners.push(callback);
		this.debug('Registered router setup listener');
	}

	public async waitForUnlock() {
		try {
			while (window?.securitystore?.IsLockScreenActive?.()) {
				await sleep(500);
			}
		} catch (e) {
			this.warn('Error while checking if unlocked:', e);
		}
	}

	private buildDesktopRouterElement(ret: any) {
		const MillenniumDesktopRouterWrapper = this.MillenniumDesktopRouterWrapper;
		const MillenniumGlobalComponentsWrapper = this.MillenniumGlobalComponentsWrapper;
		this.debug('desktop router render', ret);

		const element = (
			<>
				<MillenniumRouterStateContextProvider millenniumRouterState={this.routerState}>
					<MillenniumDesktopRouterWrapper>{ret}</MillenniumDesktopRouterWrapper>
				</MillenniumRouterStateContextProvider>
				<MillenniumGlobalComponentsStateContextProvider millenniumGlobalComponentsState={this.globalComponentsState}>
					<MillenniumGlobalComponentsWrapper uiMode={EUIMode.Desktop} />
				</MillenniumGlobalComponentsStateContextProvider>
				<RouterSetupEmitter onRendered={this.emitRouterSetup.bind(this)} />
			</>
		);
		(element as any)._millennium = true;
		return element;
	}

	public handleDesktopRouterRender(_: any, ret: any) {
		if (ret._millennium) {
			return ret;
		}
		return this.buildDesktopRouterElement(ret);
	}

	public handleGamepadRouterRender(_: any, ret: any) {
		const MillenniumGamepadRouterWrapper = this.MillenniumGamepadRouterWrapper;
		const MillenniumGlobalComponentsWrapper = this.MillenniumGlobalComponentsWrapper;
		console.log('gamepad router render', ret);

		if (ret._millennium) {
			return ret;
		}
		const returnVal = (
			<>
				<MillenniumRouterStateContextProvider millenniumRouterState={this.routerState}>
					<MillenniumGamepadRouterWrapper>{ret}</MillenniumGamepadRouterWrapper>
				</MillenniumRouterStateContextProvider>
				<MillenniumGlobalComponentsStateContextProvider millenniumGlobalComponentsState={this.globalComponentsState}>
					<MillenniumGlobalComponentsWrapper uiMode={EUIMode.GamePad} />
				</MillenniumGlobalComponentsStateContextProvider>
			</>
		);
		(returnVal as any)._millennium = true;
		return returnVal;
	}

	private globalComponentsWrapper({ uiMode }: { uiMode: EUIMode }) {
		const { components } = useMillenniumGlobalComponentsState();
		const componentsForMode = components.get(uiMode);
		if (!componentsForMode) {
			this.warn(`Couldn't find global components map for uimode ${uiMode}`);
			return null;
		}
		if (!this.renderedComponents.has(uiMode) || this.renderedComponents.get(uiMode)?.length != componentsForMode.size) {
			this.debug('Rerendering global components for uiMode', uiMode);
			this.renderedComponents.set(
				uiMode,
				Array.from(componentsForMode.values()).map((GComponent) => <GComponent />),
			);
		}
		return <>{this.renderedComponents.get(uiMode)}</>;
	}

	private gamepadRouterWrapper({ children }: { children: ReactElement }) {
		// Used to store the new replicated routes we create to allow routes to be unpatched.
		const { routes, routePatches } = useMillenniumRouterState();

		// TODO make more redundant
		if (!(children?.props as any)?.children?.[0]?.props?.children) {
			this.debug('routerWrapper wrong component?', children);
			return children;
		}
		const mainRouteList = (children as any).props.children[0].props.children;
		const ingameRouteList = (children as any).props.children[1].props.children; // /appoverlay and /apprunning
		this.processList(mainRouteList, routes, routePatches.get(EUIMode.GamePad), true, this.Route, EUIMode.GamePad);
		this.processList(ingameRouteList, null, routePatches.get(EUIMode.GamePad), false, this.Route, EUIMode.GamePad);
		this.debug('Rerendered gamepadui routes list');
		return children;
	}

	private desktopRouterWrapper({ children }: { children: ReactElement }) {
		// Used to store the new replicated routes we create to allow routes to be unpatched.
		const { routes, routePatches } = useMillenniumRouterState();

		const mainRouteList = findInReactTree(children, (node) => node?.length > 2 && node?.find((elem: any) => elem?.props?.path == '/console'));
		if (!mainRouteList) {
			this.debug('routerWrapper wrong component?', children);
			return children;
		}
		this.processList(mainRouteList, routes, routePatches.get(EUIMode.Desktop), true, this.DesktopRoute, EUIMode.Desktop);
		const libraryRouteWrapper = mainRouteList.find((r: any) => r?.props && 'cm' in r.props && 'bShowDesktopUIContent' in r.props);

		if (!this.wrappedDesktopLibraryMemo) {
			wrapReactType(libraryRouteWrapper);
			afterPatch(libraryRouteWrapper.type, 'type', (_, ret) => {
				const { routePatches } = useMillenniumRouterState();
				const libraryRouteList = findInReactTree(ret, (node) => node?.length > 1 && node?.find((elem: any) => elem?.props?.path == '/library/downloads'));

				if (!libraryRouteList) {
					this.warn('failed to find library route list', ret);
					return ret;
				}
				this.processList(libraryRouteList, null, routePatches.get(EUIMode.Desktop), false, this.DesktopRoute, EUIMode.Desktop);
				return ret;
			});
			this.wrappedDesktopLibraryMemo = libraryRouteWrapper.type;
		} else {
			libraryRouteWrapper.type = this.wrappedDesktopLibraryMemo;
		}

		this.debug('Rerendered desktop routes list');
		return children;
	}

	private processList(
		routeList: any[],
		routes: Map<string, RouterEntry> | null | undefined,
		routePatches: Map<string, Set<RoutePatch>> | null | undefined,
		save: boolean,
		RouteComponent: any,
		uiMode: EUIMode.GamePad | EUIMode.Desktop,
	) {
		this.debug('Route list: ', routeList);
		if (save) this.routes = routeList;
		let routerIndex = routeList.length;
		if (routes) {
			if (!routeList[routerIndex - 1]?.length || routeList[routerIndex - 1]?.length !== routes.size) {
				if (routeList[routerIndex - 1]?.length && routeList[routerIndex - 1].length !== routes.size) routerIndex--;
				const newRouterArray: (ReactElement | JSX.Element)[] = [];
				routes.forEach(({ component, props }, path) => {
					newRouterArray.push(
						<RouteComponent path={path} {...props}>
							<ErrorBoundary>{createElement(component)}</ErrorBoundary>
						</RouteComponent>,
					);
				});
				routeList[routerIndex] = newRouterArray;
			}
		}

		// if (!routePatches) {
		// 	return;
		// }

		const toReplace = this.toReplace.get(uiMode)!;
		routeList.forEach((route: Route, index: number) => {
			const replaced = toReplace.get(route?.props?.path as string);
			if (replaced) {
				routeList[index].props.children = replaced;
				toReplace.delete(route?.props?.path as string);
			}

			if (route?.props?.path && routePatches?.has(route.props.path as string)) {
				toReplace.set(
					route?.props?.path as string,
					// @ts-ignore
					routeList[index].props.children,
				);
				routePatches?.get(route.props.path as string)?.forEach((patch) => {
					const oType = routeList[index].props.children.type;
					routeList[index].props.children = patch({
						...routeList[index].props,
						children: {
							...cloneElement(routeList[index].props.children),
							type: routeList[index].props.children[isPatched] ? oType : (props) => createElement(oType, props),
						},
					}).children;
					routeList[index].props.children[isPatched] = true;
				});
			}
		});
	}

	addRoute(path: string, component: RouterEntry['component'], props: RouterEntry['props'] = {}) {
		this.routerState.addRoute(path, component, props);
	}

	addPatch(path: string, patch: RoutePatch, uiMode: EUIMode = EUIMode.Desktop) {
		return this.routerState.addPatch(path, patch, uiMode);
	}

	addGlobalComponent(name: string, component: FC, uiMode: EUIMode = EUIMode.Desktop) {
		this.globalComponentsState.addComponent(name, component, uiMode);
	}

	removeGlobalComponent(name: string, uiMode: EUIMode = EUIMode.Desktop) {
		this.globalComponentsState.removeComponent(name, uiMode);
	}

	removePatch(path: string, patch: RoutePatch, uiMode: EUIMode = EUIMode.Desktop) {
		this.routerState.removePatch(path, patch, uiMode);
	}

	removeRoute(path: string) {
		this.routerState.removeRoute(path);
	}

	deinit() {
		this.modeChangeRegistration?.unregister();
		window.__millennium_registry?.register(DESKTOP_ROUTER_WRAPPER, undefined);
		this.gamepadRouterPatch?.unpatch();
		this.desktopRouterPatch?.unpatch();
	}
}

export default RouterHook;
