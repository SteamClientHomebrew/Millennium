#!/usr/bin/env bash

# ==================================================
#   _____ _ _ _             _
#  |     |_| | |___ ___ ___|_|_ _ _____
#  | | | | | | | -_|   |   | | | |     |
#  |_|_|_|_|_|_|___|_|_|_|_|_|___|_|_|_|
#
# ==================================================

# Copyright (c) 2026 Project Millennium

# Permission is hereby granted, free of charge, to any person obtaining a copy
# of this software and associated documentation files (the "Software"), to deal
# in the Software without restriction, including without limitation the rights
# to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
# copies of the Software, and to permit persons to whom the Software is
# furnished to do so, subject to the following conditions:

# The above copyright notice and this permission notice shall be included in all
# copies or substantial portions of the Software.

# THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
# IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
# FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
# AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
# LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
# OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
# SOFTWARE.

# https://github.com/SteamClientHomebrew/Millennium/blob/main/scripts/uninstall.sh

readonly LIB_DIR="/usr/lib/millennium"
readonly CONFIG_DIR="${XDG_CONFIG_HOME:-${HOME}/.config}/millennium"
readonly DATA_DIR="${XDG_DATA_HOME:-${HOME}/.local/share}/millennium"
readonly STATE_DIR="${XDG_STATE_HOME:-${HOME}/.local/state}/millennium"
DRY_RUN=0
PURGE=0
HOOKS_ONLY=0
YES=0

log() { printf "%b\n" "$1"; }
warn() { printf "\033[1;33m%b\033[0m\n" "$1"; }
is_root() { [ "$(id -u)" -eq 0 ]; }

find_steam_dirs() {
    local dir resolved
    local -a seen=()
    for dir in "${HOME}/.steam/steam" "${HOME}/.local/share/Steam" "${HOME}/.var/app/com.valvesoftware.Steam/.local/share/Steam"; do
        [ -d "${dir}" ] || continue
        resolved=$(readlink -f "${dir}")
        case " ${seen[*]} " in
            *" ${resolved} "*) continue ;;
        esac
        seen+=("${resolved}")
        echo "${resolved}"
    done
}

pacman_owner() {
    command -v pacman >/dev/null || return 1
    [ -e "${LIB_DIR}" ] || return 1
    pacman -Qqo "${LIB_DIR}" 2>/dev/null | head -n1
}

steam_running() {
    pgrep -x steam >/dev/null 2>&1 || pgrep -x steamwebhelper >/dev/null 2>&1
}

confirm_uninstall() {
    [ "${YES}" -eq 1 ] && return 0
    echo -e "\n:: Proceed with uninstallation? [Y/n] \c"
    read -r proceed </dev/tty
    case "${proceed}" in
        [Nn]*) exit 1 ;;
        *) return 0 ;;
    esac
}

remove_link() {
    local link="$1"
    [ -L "${link}" ] || return 0
    case "$(readlink "${link}")" in
        *millennium*)
            if [ "${DRY_RUN}" -eq 0 ]; then
                rm -f "${link}" && log "removed ${link}"
            else
                log "[DRY RUN] Would remove ${link}"
            fi
            ;;
    esac
}

remove_path() {
    local path="$1"
    [ -e "${path}" ] || return 0
    if [ "${DRY_RUN}" -eq 0 ]; then
        rm -rf "${path}" && log "removed ${path}"
    else
        log "[DRY RUN] Would remove ${path}"
    fi
}

remove_system_files() {
    [ -e "${LIB_DIR}" ] || return 0
    if [ "${DRY_RUN}" -eq 0 ]; then
        sudo rm -rf "${LIB_DIR}" && log "removed ${LIB_DIR}"
    else
        log "[DRY RUN] Would remove ${LIB_DIR}"
    fi
}

remove_steam_hooks() {
    local steam_dir="$1"
    remove_link "${steam_dir}/ubuntu12_32/libXtst.so.6"
    remove_link "${steam_dir}/ubuntu12_64/libXtst.so.6"
    remove_link "${steam_dir}/ubuntu12_64/libmillennium_hhx64.so"
    remove_link "${steam_dir}/steamrt64/libXtst.so.6"
}

main() {
    local steam_dir
    local -a steam_dirs=()

    while [ $# -gt 0 ]; do
        case "$1" in
            --dry-run) DRY_RUN=1 ;;
            --purge)   PURGE=1 ;;
            --yes)     YES=1 ;;
            --hooks-only) HOOKS_ONLY=1 ;;
        esac
        shift
    done

    if is_root; then
        log "Do not run this script as root!"
        log "aborting uninstallation..."
        exit 1
    fi

    if [ "${DRY_RUN}" -eq 0 ] && [ "${HOOKS_ONLY}" -eq 0 ] && ! command -v sudo >/dev/null; then
        log "sudo isn't installed. Install it from your package manager." >&2
        exit 1
    fi

    local package
    if package=$(pacman_owner) && [ -n "${package}" ]; then
        warn "Millennium was installed through pacman (package: ${package})."
        warn "Remove it with your package manager instead, which also removes the Steam links:"
        warn "  sudo pacman -Rns ${package}"
        warn "To also delete your settings and plugins, or clear leftover links from a previous"
        warn "install.sh run, afterwards run: ./uninstall.sh --hooks-only [--purge]"
        [ "${HOOKS_ONLY}" -eq 1 ] || exit 1
    fi

    while IFS= read -r steam_dir; do
        steam_dirs+=("${steam_dir}")
    done < <(find_steam_dirs)

    log "\nThe following will be removed:\n"
    [ "${HOOKS_ONLY}" -eq 1 ] || log "  ${LIB_DIR}"
    for steam_dir in "${steam_dirs[@]}"; do
        log "  Millennium hooks in ${steam_dir}"
    done
    if [ "${PURGE}" -eq 1 ]; then
        log "  ${CONFIG_DIR}"
        log "  ${DATA_DIR}  (plugins)"
        log "  ${STATE_DIR}  (logs)"
        for steam_dir in "${steam_dirs[@]}"; do
            log "  ${steam_dir}/millennium  (themes)"
        done
    else
        log "\nYour settings, plugins and logs will be kept. Use --purge to remove them as well."
    fi

    confirm_uninstall

    if steam_running; then
        warn "Steam is currently running. Close it for the uninstall to take full effect."
    fi

    log "removing millennium..."
    for steam_dir in "${steam_dirs[@]}"; do
        remove_steam_hooks "${steam_dir}"
    done
    [ "${HOOKS_ONLY}" -eq 1 ] || remove_system_files

    if [ "${PURGE}" -eq 1 ]; then
        remove_path "${CONFIG_DIR}"
        remove_path "${DATA_DIR}"
        remove_path "${STATE_DIR}"
        for steam_dir in "${steam_dirs[@]}"; do
            remove_path "${steam_dir}/millennium"
        done
    fi

    log "done.\n"
    log "Millennium has been uninstalled. Restart Steam to apply."
}

main "$@"
