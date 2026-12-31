# Millennium

[Home Page](https://steambrew.app/) • [Discord](https://steambrew.app/discord) • [Documentation](https://docs.steambrew.app/)

Open-source modding framework for creating and managing Steam Client themes and plugins.

`Windows` `macOS` `Linux` 

![Millennium Settings Page Preview](https://github.com/user-attachments/assets/97478b09-4a98-487d-96de-e5ccb6282a73)

## Installation[^1]

Installing Millennium is only a few steps. See [here](https://docs.steambrew.app/users/getting-started/installation) for a more detailed guide.

## Packaging Status[^2]

Millennium has been packaged/ported to the following external repositories. SteamClientHomebrew **only maintains select** derivatives, all other repositories and maintained by the community.  

* NixOS: https://github.com/SteamClientHomebrew/Millennium/discussions/832
* Arch Linux (AUR): https://github.com/SteamClientHomebrew/Millennium/discussions/833

Submitting an external package can be done through pull requests. 

## Building Source[^3]

Refer to [BUILDING.md](.github/docs/BUILDING.md) for build instructions for your platform. 

## Features[^3]

* Custom CSS and Themes: Inbuilt css editor with live-edit capability
  * On Linux, enable **Millennium Settings → General → Themes → Watch active theme CSS** to update styles in open client windows when a CSS file listed in `skin.json` changes. The watcher follows symlinks. Refresh Store and Community pages separately.
* Plugin support allowing full control over Steam
* Exceptionally optimized with a very minimal footprint
* Privacy friendly: blocks Steam analytics & crash reporting out of the box and has no in-built telemetry
* Fully portable
* Maintained very actively, most widespread bugs are fixed in hours.
* Yours. Use it how *you* want to.

## Language Support[^5]

### Adding a new locale

Only languages officially supported by the Steam can be added to the Millennium. 
Check the list [here](https://partner.steamgames.com/doc/store/localization/languages) in the **"Full Platform Supported Languages"** section.
Base your locale on the existing [english](./src/locales/english.json) locale, and place it among the [existing](./src/locales) locales. 
Name the file **lang.json** where *lang* is the **"API language code"** from the [supported language list](https://partner.steamgames.com/doc/store/localization/languages) 
and append the target file to the **localizationFiles** [here](./src/typescript/frontend/utils/localization-manager.ts). 

### Updating an existing locale

Compare the locale with [english.json](./src/locales/english.json) and translate any missing entries. Keep the same keys, preserve placeholders such as `{0}` and `{1}`, and retain links and commands in the translated text. Existing locales are already registered in `localizationFiles`.

### Locales are community managed

SteamClientHomebrew only maintains the english locales. If any changes are made to the english locales that wreck another language, contributors are responsible for updating them.

### Translation coverage

Translation coverage by language, relative to English. Coverage counts non-empty entries for keys in the English locale; missing entries fall back to English.

Locales that have not yet translated recent additions to the English locale fall back to English for those strings.

<picture>
  <source media="(prefers-color-scheme: dark)" srcset=".github/assets/i18n-coverage-dark.svg">
  <img alt="Localization coverage per language" src=".github/assets/i18n-coverage-light.svg">
</picture>

## Sponsors[^6]

Free code signing on Windows provided by [SignPath.io](https://signpath.io/), certificate by [SignPath Foundation](https://signpath.org/)

[^1]: Installing and using Millennium
[^2]: External repository packaging status
[^3]: Building and developing with Millennium's source code
[^4]: View Millennium feature list
[^5]: Millennium language support 
[^6]: Code signing certificate sponsorship
