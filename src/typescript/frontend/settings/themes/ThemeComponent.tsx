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

import { ConfirmModal, DialogButton, Field, IconsModule, joinClassNames, Menu, MenuItem, pluginSelf, showContextMenu, showModal } from '@steambrew/sdk';
import { BackendOpResult, Theme, ThemeItem } from '../../types';
import { DesktopTooltip, Separator } from '../../components/SteamComponents';
import { Utils } from '../../utils';
import { GetUnmetRequirements } from '../../utils/dependencies';
import { formatString, locale } from '../../utils/localization-manager';
import { SiKofi } from 'react-icons/si';
import { Component } from 'react';
import { backend } from '../../utils/ffi';
import { IconButton } from '../../components/IconButton';
import { settingsClasses } from '../../utils/classes';
import { useQuickAccessStore } from '../../quick-access/quickAccessStore';

interface ThemeItemComponentProps {
	theme: ThemeItem;
	activeTheme?: string;
	onChangeTheme: (item: ThemeItem) => void;
	onUseDefault: () => void;
	fetchThemes: () => Promise<void>;
}

interface ThemeItemComponentState {
	shouldShowMore: boolean;
}

export enum UIReloadProps {
	None,
	Force,
	Prompt,
}

/** Plugins a theme declares in "requires" that aren't installed, enabled and in range. */
const GetUnmetThemeRequirements = async (theme?: Theme): Promise<string[]> => {
	if (!Array.isArray(theme?.requires) || !theme.requires.length) return [];

	return GetUnmetRequirements(theme.requires, await backend.plugins.getPlugins());
};

export const ChangeActiveTheme = async (themeName: string, reloadProps: UIReloadProps, theme?: Theme) => {
	if (!themeName || typeof themeName !== 'string') {
		console.error('ChangeActiveTheme called with invalid theme name:', themeName);
		return false;
	}

	/** a theme that requires plugins can't be applied until they are there, the same way
	    a plugin that requires others can't be enabled */
	const unmetRequirements = await GetUnmetThemeRequirements(theme);

	if (unmetRequirements.length) {
		showModal(
			<ConfirmModal
				strTitle={locale.themeRequirementsTitle}
				strDescription={formatString(locale.themeRequirementsBody, theme?.name ?? themeName, unmetRequirements.join(', '))}
				strOKButtonText={locale.strNeverMind}
				bAlertDialog={true}
			/>,
			pluginSelf.mainWindow,
			{ bNeverPopOut: false },
		);
		return false;
	}

	await backend.themes.setActiveTheme(themeName);

	return new Promise((resolve) => {
		switch (reloadProps) {
			case UIReloadProps.Force:
				SteamClient.Browser.RestartJSContext();
				resolve(true);
				break;
			case UIReloadProps.Prompt:
				Utils.PromptReload((hasClickedOk) => {
					if (hasClickedOk) {
						SteamClient.Browser.RestartJSContext();
					}
					resolve(hasClickedOk);
				});
				break;
			default:
				resolve(true);
				break;
		}
	});
};

export class ThemeItemComponent extends Component<ThemeItemComponentProps, ThemeItemComponentState> {
	constructor(props: ThemeItemComponentProps) {
		super(props);
		this.state = {
			shouldShowMore: false,
		};

		this.showCtxMenu = this.showCtxMenu.bind(this);
	}

	get isActive() {
		const { theme, activeTheme } = this.props;
		return theme?.data?.name === activeTheme || theme?.native === activeTheme;
	}

	get bIsThemeConfigurable() {
		const { theme } = this.props;
		return theme?.data?.Conditions !== undefined || theme?.data?.RootColors !== undefined;
	}

	openThemeSettings() {
		const { theme } = this.props;
		useQuickAccessStore.getState().openQuickAccess({ theme: theme?.data?.name });
	}

	openThemeFolder() {
		const { theme } = this.props;

		const themeDir = [pluginSelf.steamPath, 'millennium', 'themes', theme.native].join('/');
		Utils.BrowseLocalFolder(themeDir);
	}

	async uninstallTheme() {
		const { theme, fetchThemes } = this.props;

		const shouldUninstall = await Utils.ShowMessageBox(formatString(locale.themeUninstallConfirm, theme.data.name ?? ''), locale.strHeadsUp);
		if (!shouldUninstall) return;

		const response = await backend.themes.uninstall(theme.native).catch((error): BackendOpResult => ({ success: false, message: error?.message }));
		if (!response?.success) {
			Utils.ShowMessageBox(formatString(locale.errorFailedToUninstallTheme, response?.message ?? locale.strUnknown), locale.errorMessageTitle, {
				bAlertDialog: true,
			});
			return;
		}

		if (this.isActive) {
			SteamClient.Browser.RestartJSContext();
		} else {
			fetchThemes();
		}
	}

	showCtxMenu(event: React.MouseEvent<HTMLButtonElement>) {
		const { theme } = this.props;

		showContextMenu(
			<Menu label={theme?.data?.name ?? ''}>
				<MenuItem disabled tone="emphasis" bInteractableItem={false}>
					{theme?.data?.name} {theme?.data?.version && <>v{theme.data.version}</>}
				</MenuItem>
				<Separator />
				{/* {isActive ? <MenuItem onSelected={onUseDefault}>Disable</MenuItem> : <MenuItem onSelected={() => onChangeTheme(theme)}>Set as active</MenuItem>} */}
				<MenuItem onSelected={this.openThemeSettings.bind(this)} disabled={!this.bIsThemeConfigurable}>
					{locale.strConfigure}
				</MenuItem>
				<MenuItem onSelected={this.openThemeFolder.bind(this)}>{locale.optionBrowseLocalFiles}</MenuItem>
				<MenuItem onSelected={this.uninstallTheme.bind(this)}>{locale.uninstall}</MenuItem>
			</Menu>,
			event.currentTarget ?? window,
		);
	}

	renderExpandableShowMore() {
		const { theme } = this.props;
		const name = theme?.data?.author || theme?.data?.github?.owner;
		if (!theme?.data?.description && !name) return null;

		return (
			<>
				{theme?.data?.description && <div className="MillenniumThemes_Description">{theme.data.description}</div>}
				{name && (
					<span className="MillenniumThemes_Author">
						{formatString(locale.strByAuthor, name)}
						{theme?.data?.github?.owner && (
							<a onClick={() => Utils.OpenUrl('https://github.com/' + theme.data.github?.owner)}>{`(${theme?.data?.github?.owner})`}</a>
						)}
					</span>
				)}
			</>
		);
	}

	render() {
		const { theme, onChangeTheme, onUseDefault } = this.props;
		const isActive = this.isActive;

		return (
			<Field
				label={
					<div className="MillenniumThemes_ThemeLabel">
						{theme?.data?.name}
						{theme?.data?.version && <div className="MillenniumItem_Version">v{theme.data.version}</div>}
					</div>
				}
				padding="standard"
				className="MillenniumThemes_ThemeItem"
				{...(isActive && { icon: <IconsModule.Checkmark /> })}
				description={this.renderExpandableShowMore()}
				data-theme-name={theme?.data?.name}
				data-theme-folder-name-on-disk={theme?.native}
			>
				<DialogButton
					className={joinClassNames('MillenniumButton', settingsClasses.SettingsDialogButton)}
					onClick={() => (isActive ? onUseDefault() : onChangeTheme(theme))}
				>
					{isActive ? locale.strDisable : locale.strUse}
				</DialogButton>

				{theme?.data?.funding?.kofi && (
					<DesktopTooltip toolTipContent={formatString(locale.strDonateTo, theme?.data?.author ?? locale.aboutThemeAnonymous)}>
						{/* <IconButton> doesn't allow for react-icons, etc. */}
						<DialogButton
							className={joinClassNames('MillenniumButton', 'MillenniumIconButton', settingsClasses.SettingsDialogButton)}
							onClick={() => Utils.OpenUrl('https://ko-fi.com/' + theme.data.funding?.kofi)}
							data-icon-name={name}
						>
							<SiKofi />
						</DialogButton>
					</DesktopTooltip>
				)}

				<IconButton name="KaratDown" onClick={(ev) => this.showCtxMenu(ev as React.MouseEvent<HTMLButtonElement>)} tooltip={locale.strShowMenu} />
			</Field>
		);
	}
}
