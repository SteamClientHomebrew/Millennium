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

import { DialogButton, DialogControlsSection, joinClassNames, pluginSelf } from '@steambrew/sdk';
import { Theme, ThemeItem } from '../../types';
import { locale } from '../../utils/localization-manager';
import { Placeholder } from '../../components/Placeholder';
import { backend } from '../../utils/ffi';
import { Component } from 'react';
import { ChangeActiveTheme, ThemeItemComponent, UIReloadProps } from './ThemeComponent';
import { settingsClasses } from '../../utils/classes';
import { showInstallThemeModal } from './ThemeInstallerModal';
import { FaFolderOpen, FaPaintRoller, FaStore } from 'react-icons/fa';
import { Utils } from '../../utils';
import { ListSortOrder, loadSortOrder, saveSortOrder, SortOrderField, sortListItems } from '../../components/SortOrder';

interface ThemeViewModalState {
	themes?: ThemeItem[];
	active?: string;
	sortOrder: ListSortOrder;
}

export class ThemeViewModal extends Component<{}, ThemeViewModalState> {
	OpenPluginsFolder: any;
	constructor(props: {}) {
		super(props);
		this.state = {
			themes: undefined,
			active: undefined,
			sortOrder: loadSortOrder('themes'),
		};
	}

	componentDidMount() {
		const activeTheme: ThemeItem = pluginSelf.activeTheme;
		const active = pluginSelf.isDefaultTheme ? 'Default' : (activeTheme?.data?.name ?? activeTheme?.native);

		this.setState({ active });
		this.FetchAllPlugins();
	}

	UseDefaultTheme = () => {
		/** Default theme object */
		this.ChangeActiveTheme({ native: 'default', data: {} as Theme, failed: false });
	};

	ChangeActiveTheme = (item: ThemeItem) => {
		ChangeActiveTheme(item.native, UIReloadProps.Prompt, item.data).then((hasClickedOk) => {
			/** Reload the themes */
			!hasClickedOk && backend.themes.getThemes().then((themes) => this.setState({ themes }));
		});
	};

	IsActiveTheme = (theme: ThemeItem): boolean => {
		const { active } = this.state;
		return theme?.data?.name === active || theme?.native === active;
	};

	SetSortOrder = (sortOrder: ListSortOrder) => {
		saveSortOrder('themes', sortOrder);
		this.setState({ sortOrder });
	};

	RenderThemeItem = (theme: ThemeItem) => {
		return (
			<ThemeItemComponent
				key={theme.native}
				theme={theme}
				activeTheme={this.state.active}
				onChangeTheme={this.ChangeActiveTheme}
				onUseDefault={this.UseDefaultTheme}
				fetchThemes={this.FetchAllPlugins.bind(this)}
			/>
		);
	};

	FetchAllPlugins = async (): Promise<void> => {
		const themes = await backend.themes.getThemes();
		this.setState({ themes });
	};

	OpenThemesFolder = () => {
		Utils.BrowseLocalFolder([pluginSelf.steamPath, 'millennium', 'themes'].join('/'));
	};

	InstallPluginMenu = () => {
		showInstallThemeModal(this.FetchAllPlugins);
	};

	render() {
		// if (pluginSelf.connectionFailed) {
		// 	return (
		// 		<Placeholder icon={<IconsModule.ExclamationPoint />} header={locale.errorFailedConnection} body={locale.errorFailedConnectionBody}>
		// 			<DialogButton
		// 				className={settingsClasses.SettingsDialogButton}
		// 				onClick={() => SteamClient.System.OpenLocalDirectoryInSystemExplorer([pluginSelf.steamPath, 'ext', 'data', 'logs'].join('/'))}
		// 			>
		// 				{locale.errorFailedConnectionButton}
		// 			</DialogButton>
		// 		</Placeholder>
		// 	);
		// }

		/** Haven't received the themes yet from the backend */
		if (this.state.themes === undefined) {
			return null;
		}

		if (!this.state.themes || !this.state.themes.length) {
			return (
				<Placeholder icon={<FaPaintRoller className="SVGIcon_Button" />} header={locale.themePanelNoThemesHeader} body={locale.themePanelNoThemesBody}>
					<DialogButton className={joinClassNames(settingsClasses.SettingsDialogButton, 'MillenniumPlaceholder_Button')} onClick={this.InstallPluginMenu.bind(this)}>
						<FaStore />
						{locale.optionInstallTheme}
					</DialogButton>
					<DialogButton className={joinClassNames(settingsClasses.SettingsDialogButton, 'MillenniumPlaceholder_Button')} onClick={this.OpenThemesFolder}>
						<FaFolderOpen />
						{locale.optionBrowseLocalFiles}
					</DialogButton>
				</Placeholder>
			);
		}

		/** the active theme counts as the enabled one */
		const themes = sortListItems(this.state.themes, this.state.sortOrder, (theme) => theme?.data?.name ?? theme?.native ?? '', this.IsActiveTheme);
		return (
			<>
				<DialogControlsSection className="MillenniumButtonsSection">
					<DialogButton className={`MillenniumButton ${settingsClasses.SettingsDialogButton}`} onClick={this.InstallPluginMenu.bind(this)}>
						<FaStore />
						{locale.optionInstallTheme}
					</DialogButton>
					<DialogButton className={`MillenniumButton ${settingsClasses.SettingsDialogButton}`} onClick={this.OpenThemesFolder}>
						<FaFolderOpen />
						{locale.optionBrowseLocalFiles}
					</DialogButton>
				</DialogControlsSection>
				<SortOrderField order={this.state.sortOrder} onChange={this.SetSortOrder} />
				{themes.map((theme) => this.RenderThemeItem(theme))}
			</>
		);
	}
}
