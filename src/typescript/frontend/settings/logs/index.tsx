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

import { DialogButton, DialogControlsSection, IconsModule, SteamSpinner, TextField, joinClassNames, pluginSelf } from '@steambrew/sdk';
import { settingsClasses } from '../../utils/classes';
import Ansi from 'ansi-to-react';
import React, { Component } from 'react';
import { formatString, locale } from '../../utils/localization-manager';
import { backend } from '../../utils/ffi';
import { DesktopTooltip, SettingsDialogSubHeader } from '../../components/SteamComponents';
import { IconButton } from '../../components/IconButton';
import { Placeholder } from '../../components/Placeholder';

export type LogItem = {
	level: LogLevel;
	message: string;
	timestamp?: string;
	source?: string;
	file?: string;
	line?: number;
};

export interface LogData {
	name: string;
	logs: LogItem[];
}

export enum LogLevel {
	INFO,
	WARNING,
	ERROR,
}

interface RenderLogViewerState {
	logData: LogData[] | undefined;
	selectedLog: LogData | undefined;
	searchedLogs: LogItem[];
	searchQuery: string;
	errorCount: number;
	warningCount: number;
	displayCopiedText: boolean;
	logFontSize: number;
}

let pendingAutoSelect: string[] | null = null;

export function setLogViewerAutoSelect(...names: string[]) {
	pendingAutoSelect = names.filter(Boolean);
}

/** Messages are base64 encoded UTF-8. atob alone gives one character per byte, which garbles everything outside ASCII. */
function decodeLogMessage(message: string) {
	return new TextDecoder().decode(Uint8Array.from(atob(message), (char) => char.charCodeAt(0)));
}

/** Display label only; `name` stays untouched because it is used to match logs coming from the backend. */
function getLogDisplayName(name: string) {
	switch (name) {
		case 'Standard Output':
			return locale.logPanelStandardOutput;
		case 'Package Manager':
			return locale.logPanelPackageManager;
		default:
			return name;
	}
}

export class RenderLogViewer extends Component<{}, RenderLogViewerState> {
	constructor(props: {}) {
		super(props);
		this.state = {
			logData: undefined,
			selectedLog: undefined,
			searchedLogs: [],
			searchQuery: '',
			errorCount: 0,
			warningCount: 0,
			displayCopiedText: false,
			logFontSize: 16,
		};
	}

	componentDidMount() {
		backend.plugins.getBackendLogs().then((data: LogData[]) => {
			this.setState({ logData: data });

			if (pendingAutoSelect) {
				const targets = pendingAutoSelect;
				pendingAutoSelect = null;
				const match = data.find((log: LogData) => targets.some((t: string) => log.name === t));
				if (match) {
					this.setState({ selectedLog: match, searchedLogs: match.logs });
				}
			}
		});
	}

	componentDidUpdate(_prevProps: {}, prevState: RenderLogViewerState) {
		/** Kinda a hacky way to change the title, but its good enough and doesn't interfere with anything */
		if (this.state.selectedLog !== prevState.selectedLog) {
			const container = pluginSelf.mainWindow.document.querySelector('.MillenniumSettings .DialogHeader');
			if (container) {
				container.textContent = getLogDisplayName(this.state.selectedLog?.name ?? '') || locale.settingsPanelLogs;
			}
			this.aggregateLogStats();
		}
	}

	aggregateLogStats() {
		if (!this.state.selectedLog) return;

		const errorCount = (this.state.selectedLog?.logs?.filter((log) => log.level === LogLevel.ERROR) ?? []).length;
		const warningCount = (this.state.selectedLog?.logs?.filter((log) => log.level === LogLevel.WARNING) ?? []).length;

		this.setState({ errorCount, warningCount });
	}

	exportToClipBoard = () => {
		const { selectedLog, searchQuery, searchedLogs } = this.state;
		if (!selectedLog) return;

		const logsToCopy = (searchQuery.length ? searchedLogs : selectedLog.logs)
			.map((log) => (log.timestamp ? `${log.timestamp} ` : '') + (log.source ? `[${log.source}] ` : '') + decodeLogMessage(log.message))
			.join('')
			/** Strip all ANSI colors that were provided by Millennium */
			.replace(/\x1B(?:[@-Z\\-_]|\[[0-?]*[ -/]*[@-~])/g, '');

		const textarea = document.createElement('textarea');
		textarea.value = logsToCopy;
		document.body.appendChild(textarea);
		textarea.select();
		document.execCommand('copy');
		document.body.removeChild(textarea);

		this.setState({ displayCopiedText: true });

		setTimeout(() => {
			this.setState({ displayCopiedText: false });
		}, 2000);
	};

	filterLogsBySearchQuery = (e: React.ChangeEvent<HTMLInputElement>) => {
		if (!this.state.selectedLog) return;

		const searchQuery = e.target.value;
		const matchedLogs = this.state.selectedLog.logs.filter((log) => decodeLogMessage(log.message).toLowerCase().includes(searchQuery.toLowerCase()));

		this.setState({ searchQuery, searchedLogs: matchedLogs });
	};

	renderLogItemButton = (log: LogData) => {
		const errors = log?.logs?.filter((log) => log.level === LogLevel.ERROR) ?? [];
		const warnings = log?.logs?.filter((log) => log.level === LogLevel.WARNING) ?? [];

		const displayName = getLogDisplayName(log.name);
		const statusTemplate = errors?.length !== 0 ? locale.logPanelPluginEncounteredErrors : locale.logPanelPluginIssuedWarnings;

		return (
			<DialogButton
				key={log.name}
				onClick={() => this.setState({ selectedLog: log, searchedLogs: log.logs })}
				className={joinClassNames('MillenniumButton', 'MillenniumLogs_LogItemButton', settingsClasses.SettingsDialogButton)}
				data-error-count={errors?.length}
				data-warning-count={warnings?.length}
			>
				<DesktopTooltip bDisabled={errors?.length === 0 && warnings?.length === 0} toolTipContent={formatString(statusTemplate, displayName)} direction="top">
					<IconsModule.ExclamationPoint />
				</DesktopTooltip>
				{displayName}
			</DialogButton>
		);
	};

	renderSelector() {
		const { logData } = this.state;
		if (!logData) return [];

		/** Millennium specific logs */
		const millenniumNames = new Set(['Millennium', 'Standard Output', 'Package Manager']);

		const { millenniumItems, userPlugins } = logData.reduce(
			(acc, item) => {
				(millenniumNames.has(item.name) ? acc.millenniumItems : acc.userPlugins).push(item);
				return acc;
			},
			{ millenniumItems: [] as LogData[], userPlugins: [] as LogData[] },
		);

		let components = [];

		if (millenniumItems.length) {
			components.push(
				<DialogControlsSection>
					<SettingsDialogSubHeader>{locale.logPanelMillenniumLogs}</SettingsDialogSubHeader>
					<div className="MillenniumButtonsSection MillenniumLogsSection">{millenniumItems.map((log) => this.renderLogItemButton(log))}</div>
				</DialogControlsSection>,
			);
		}

		if (userPlugins.length) {
			components.push(
				<DialogControlsSection>
					<SettingsDialogSubHeader>{locale.logPanelUserPlugins}</SettingsDialogSubHeader>
					<div className="MillenniumButtonsSection MillenniumLogsSection">{userPlugins.map((log) => this.renderLogItemButton(log))}</div>
				</DialogControlsSection>,
			);
		}

		return components;
	}

	renderViewer() {
		const { selectedLog, searchedLogs, searchQuery, errorCount, warningCount, displayCopiedText, logFontSize } = this.state;

		return (
			<div className="MillenniumLogs_TextContainer">
				<div className="MillenniumLogs_ControlSection">
					<div className="MillenniumLogs_NavContainer">
						<DialogButton onClick={() => this.setState({ selectedLog: undefined })} className={`MillenniumButton ${settingsClasses.SettingsDialogButton}`}>
							<IconsModule.Carat direction="left" />
							{locale.strBack}
						</DialogButton>
						{/* @ts-ignore */}
						<TextField placeholder={locale.strSearch} onChange={this.filterLogsBySearchQuery} />
					</div>

					<div className="MillenniumLogs_TextControls">
						<div className="MillenniumLogs_HeaderTextTypeContainer">
							<div className="MillenniumLogs_HeaderTextTypeCount" data-type="error" data-count={errorCount}>
								{formatString(locale.logPanelErrorCount, String(errorCount))}
							</div>
							<div className="MillenniumLogs_HeaderTextTypeCount" data-type="warning" data-count={warningCount}>
								{formatString(locale.logPanelWarningCount, String(warningCount))}
							</div>
						</div>

						<div className="MillenniumLogs_Icons">
							<IconButton name="Minus" onClick={() => this.setState({ logFontSize: logFontSize - 1 })} tooltip={locale.logPanelDecreaseFontSize} />
							<IconButton name="Add" onClick={() => this.setState({ logFontSize: logFontSize + 1 })} tooltip={locale.logPanelIncreaseFontSize} />
							<IconButton
								name={displayCopiedText ? 'Checkmark' : 'Copy'}
								onClick={this.exportToClipBoard}
								tooltip={displayCopiedText ? locale.logPanelCopiedToClipboard : locale.logPanelCopyToClipboard}
							/>
						</div>
					</div>
				</div>

				<pre className="MillenniumLogs_Text DialogInput DialogTextInputBase" style={{ fontSize: logFontSize + 'px' }}>
					{(searchQuery?.length ? searchedLogs : selectedLog?.logs)?.map((log, index) => {
						const decoded = decodeLogMessage(log.message);
						const line = decoded.endsWith('\n') ? decoded.slice(0, -1) : decoded;
						const color = log.level === LogLevel.ERROR ? '#ff4444' : log.level === LogLevel.WARNING ? '#ffc82c' : undefined;
						return (
							<span key={index} style={color ? { color } : undefined}>
								{log.timestamp && <span style={{ color: '#888', userSelect: 'text' }}>{log.timestamp} </span>}
								{log.source && <span style={{ color: '#888', userSelect: 'text' }}>[{log.source}] </span>}
								<Ansi>{line}</Ansi>
								{log.file && (
									<span style={{ color: '#888', userSelect: 'text' }}>
										{' '}
										({log.file}
										{log.line ? `:${log.line}` : ''})
									</span>
								)}
								{'\n'}
							</span>
						);
					})}
				</pre>
			</div>
		);
	}

	render() {
		const { logData, selectedLog } = this.state;

		if (logData === undefined) {
			return <SteamSpinner background="transparent" />;
		}

		if (logData.length === 0) {
			return <Placeholder icon={<IconsModule.TextCodeBlock />} header={locale.logPanelNoLogsHeader} body={locale.logPanelNoLogsBody} />;
		}

		return !selectedLog ? this.renderSelector() : this.renderViewer();
	}
}
