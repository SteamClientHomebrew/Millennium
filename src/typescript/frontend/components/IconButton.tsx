import { DialogButton, IconsModule, joinClassNames } from '@steambrew/sdk';
import React, { createElement, MouseEvent } from 'react';
import { DesktopTooltip } from './SteamComponents';
import { settingsClasses } from '../utils/classes';

interface IconButtonProps {
	/**
	 * Button's class name.
	 * @default "MillenniumButton MillenniumIconButton MenuBarEditor_IconButton"
	 */
	className?: string;

	/**
	 * Is the button disabled? Tooltip will be shown regardless of its value.
	 */
	disabled?: boolean;

	/**
	 * Icon name from {@link IconsModule}.
	 */
	name: string;

	onClick: (ev?: MouseEvent) => void;

	/**
	 * Localization token for the tooltip.
	 */
	tooltip?: string;
}


interface IconButtonWithTextProps extends IconButtonProps {
    text?: string;
}

export function IconButton(props: IconButtonProps) {
	const { disabled, name, onClick, tooltip } = props;
	const className = joinClassNames('MillenniumButton', 'MillenniumIconButton', settingsClasses.SettingsDialogButton, props.className ?? '');
	const iconComp = IconsModule[name as keyof typeof IconsModule] ?? 'span';
	const icon = createElement(iconComp as React.ElementType);

	/**
	 * An element, not a component declared in here: a component declared during render is a new type on every
	 * render, so React would unmount and remount the button each time the parent re-renders. Anything anchored
	 * to the old node, such as a context menu, is then left pointing at a detached element.
	 */
	const button = (
		<DialogButton className={className} disabled={disabled} onClick={onClick} data-icon-name={name}>
			{icon}
		</DialogButton>
	);

	if (!tooltip) {
		return button;
	}

	return (
		<DesktopTooltip toolTipContent={tooltip}>
			{button}
		</DesktopTooltip>
	);
}

export function IconButtonWithText(props: IconButtonWithTextProps) {
	const { disabled, name, onClick, tooltip, text } = props;
	const className = joinClassNames('MillenniumButton', 'MillenniumIconButton', 'MillenniumIconButtonWithText', settingsClasses.SettingsDialogButton, props.className ?? '');
	const iconComp = IconsModule[name as keyof typeof IconsModule] ?? 'span';
	const icon = createElement(iconComp as React.ElementType);

	/** An element, not a component: see IconButton above. */
	const button = (
		<DialogButton className={className} disabled={disabled} onClick={onClick} data-icon-name={name}>
            {icon}
			{text}
		</DialogButton>
	);

	if (!tooltip) {
		return button;
	}

	return (
		<DesktopTooltip toolTipContent={tooltip}>
			{button}
		</DesktopTooltip>
	);
}
