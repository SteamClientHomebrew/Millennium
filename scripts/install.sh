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

# https://github.com/SteamClientHomebrew/Millennium/blob/main/scripts/install.sh

# MILLENNIUM_REPO points the installer at a fork, for its releases and CI runs.
readonly GITHUB_ACCOUNT="${MILLENNIUM_REPO:-SteamClientHomebrew/Millennium}"
readonly RELEASES_URI="https://api.github.com/repos/${GITHUB_ACCOUNT}/releases"
readonly DOWNLOAD_URI="https://github.com/${GITHUB_ACCOUNT}/releases/download"
readonly NIGHTLY_URI="https://nightly.link/${GITHUB_ACCOUNT}/actions/runs"
DRY_RUN=0
RUN_ID=""
BETA=0
YES=0

log() { printf "%b\n" "$1"; }
warn() { printf "\033[1;33m%b\033[0m\n" "$1"; }
is_root() { [ "$(id -u)" -eq 0 ]; }
format_size() {
    echo "$1" | awk '{ split("B KB MB GB TB PB", v); s=1; while ($1 > 1024) { $1 /= 1024; s++ } printf "%.2f %s\n", $1, v[s] }'
}

verify_platform() {
    case $(uname -sm) in
        "Linux x86_64") echo "linux-x86_64" ;;
        # Steam runs natively, so a shell under Rosetta still needs the arm64 build.
        Darwin*) [ "$(sysctl -in hw.optional.arm64)" = 1 ] && echo "darwin-arm64" || echo "darwin-x86_64" ;;
        *) log "Unsupported platform $(uname -sm). Millennium supports Linux x86_64 and macOS."; exit 1 ;;
    esac
}

is_macos() { [[ "${target}" == darwin-* ]]; }

check_dependencies() {
    log "resolving dependencies..."
    local deps=(curl tar jq)
    is_macos || deps+=(sudo)
    [ -n "${RUN_ID}" ] && deps+=(unzip)
    for cmd in "${deps[@]}"; do
        command -v "${cmd}" >/dev/null || {
            log "${cmd} isn't installed. Install it from your package manager." >&2
            exit 1
        }
    done
}

is_debian_based() {
    [ -f /etc/os-release ] || return 1
    local id id_like
    id=$(. /etc/os-release && echo "${ID:-}")
    id_like=$(. /etc/os-release && echo "${ID_LIKE:-}")
    case "${id} ${id_like}" in
        *debian*|*ubuntu*) return 0 ;;
        *) return 1 ;;
    esac
}

check_ssl_i386() {
    is_debian_based || return 0
    dpkg -s libssl-dev:i386 &>/dev/null && return 0
    warn "missing dependency: libssl-dev:i386"
    warn "  install it with: sudo dpkg --add-architecture i386 && sudo apt-get update && sudo apt-get install libssl-dev:i386"
    exit 1
}

fetch_release_info() {
    local page=1 per_page=100 response tag size
    local filter
    [ "${BETA}" -eq 1 ] && filter='.[]' || filter='.[] | select(.prerelease == false)'

    while :; do
        response=$(curl -fsSL \
            -H 'Accept: application/vnd.github.v3+json' \
            "${RELEASES_URI}?per_page=${per_page}&page=${page}") || return 1

        [ "$(echo "${response}" | jq 'length')" -eq 0 ] && break

        tag=$(echo "${response}" | jq -r "${filter} | .tag_name" | head -n1)

        if [ -n "${tag}" ] && [ "${tag}" != "null" ]; then
            size=$(echo "${response}" | jq -r "
                .[]
                | select(.tag_name == \"${tag}\")
                | .assets[]
                | select(.name == \"millennium-v${tag#v}-${target}.tar.gz\")
                | .size
            ")
            echo "${tag#v}:${size:-0}"
            return 0
        fi

        page=$((page + 1))
    done

    log "No releases found."
    return 1
}

fetch_artifact_from_run() {
    local run_id="$1"
    local dest_dir="$2"
    local artifact="millennium-linux"
    is_macos && artifact="millennium-${target}"
    local zip_url="${NIGHTLY_URI}/${run_id}/${artifact}.zip"
    local zip_file="${dest_dir}.zip"

    mkdir -p "${dest_dir}"
    log "downloading from nightly.link (no auth required)..."
    if ! curl --fail --location --output "${zip_file}" "${zip_url}"; then
        log "Download failed. Check that run ${run_id} exists, is from a public repo, and has a '${artifact}' artifact."
        return 1
    fi

    unzip -q "${zip_file}" -d "${dest_dir}" || return 1
    rm -f "${zip_file}"

    # The macOS artifact wraps the release tarball, which keeps the executable bits.
    if is_macos; then
        tar xzf "${dest_dir}/${artifact}.tar.gz" -C "${dest_dir}" || return 1
        rm -f "${dest_dir}/${artifact}".*
    fi
}

confirm_installation() {
    [ "${YES}" -eq 1 ] && return 0
    echo -e "\n:: Proceed with installation? [Y/n] \c"
    read -r proceed </dev/tty
    case "${proceed}" in
        [Nn]*) exit 1 ;;
        *) return 0 ;;
    esac
}

download_package() {
    local url="$1"
    local dest="$2"
    if ! curl --fail --location --output "${dest}" "${url}"; then
        log "Download failed for ${url}"
        return 1
    fi
}

extract_package() {
    local tar_file="$1"
    local extract_dir="$2"
    mkdir -p "${extract_dir}" || return 1
    tar xzf "${tar_file}" -C "${extract_dir}"
}

# macOS has a BSD sha256sum, which lacks --status, or none before macOS 14.
verify_checksum() {
    if command -v sha256sum >/dev/null; then
        sha256sum -c -
    else
        shasum -a 256 -c -
    fi >/dev/null
}

# /usr/local/bin belongs to root on Apple silicon; ask for the password only to make this link.
link_command() {
    local cli="${HOME}/Library/Application Support/Millennium/runtime/current/millennium"
    local link="/usr/local/bin/millennium"
    [ "$(readlink "${link}")" = "${cli}" ] && return 0
    ln -sf "${cli}" "${link}" 2>/dev/null && return 0
    log "linking ${link} (sudo)..."
    sudo mkdir -p "${link%/*}" && sudo ln -sf "${cli}" "${link}" || warn "could not link ${link}; run ${cli} by path"
}

install_millennium() {
    local extract_path="$1"

    if [ "${DRY_RUN}" -eq 1 ]; then
        is_macos && log "[DRY RUN] Would run ${extract_path}/millennium install" \
                 || log "[DRY RUN] Would copy files from ${extract_path} to /"
    elif is_macos; then
        "${extract_path}/millennium" install --from "${extract_path}" || return 1
        link_command
    else
        sudo cp -r "${extract_path}"/* / || true
    fi
}

post_install() {
    sudo chmod +x /usr/lib/millennium/libmillennium_pvs64 2>/dev/null || true
    sudo chmod +x /usr/lib/millennium/libmillennium_luavm_x86 2>/dev/null || true
    sudo chmod +x /usr/lib/millennium/libmillennium_luavm_x64 2>/dev/null || true

    log "installing for '${USER}'"

    beta_file="${HOME}/.steam/steam/package/beta"
    rt3_marker="${HOME}/.steam/steam/.steam-enable-steamrt64-client"

    # make sure to force steam stable for the first install.
    # if the user wants beta they can set it after install.
    # normally its fine, but many users forget they have it enabled on first install,
    # and then face issues.
    # users already on the SteamRT3 client need the beta channel: do not push them back to stable.
    if [ -f "${beta_file}" ] && [ ! -e "${rt3_marker}" ]; then
        log "removing beta '$(cat "${beta_file}")' in favor for stable."
        rm "${beta_file}"
    fi

    # create symlinks for millenniums preload bootstraps.
    mkdir -p "${HOME}/.steam/steam/ubuntu12_32" "${HOME}/.steam/steam/ubuntu12_64" "${HOME}/.steam/steam/steamrt64"
    ln -sf /usr/lib/millennium/libmillennium_bootstrap_x86.so   "${HOME}/.steam/steam/ubuntu12_32/libXtst.so.6"
    ln -sf /usr/lib/millennium/libmillennium_bootstrap_hhx64.so "${HOME}/.steam/steam/ubuntu12_64/libXtst.so.6"
    ln -sf /usr/lib/millennium/libmillennium_hhx64.so           "${HOME}/.steam/steam/ubuntu12_64/libmillennium_hhx64.so"
    # SteamRT3 runs the client inside a pressure-vessel container, so the link resolves through /run/host.
    ln -sf /run/host/usr/lib/millennium/libmillennium_bootstrap_x64.so "${HOME}/.steam/steam/steamrt64/libXtst.so.6"
}

cleanup() {
    local dir="$1"
    log "cleaning up..."
    rm -rf "${dir}"
}

main() {
    local target release_info tag size download_uri install_dir extract_path tar_file

    # Parse arguments
    while [ $# -gt 0 ]; do
        case "$1" in
            --dry-run)    DRY_RUN=1 ;;
            --beta)       BETA=1 ;;
            --yes)        YES=1 ;;
            --run-id)     shift; RUN_ID="$1" ;;
            --run-id=*)   RUN_ID="${1#*=}" ;;
        esac
        shift
    done

    if is_root; then
        log "Do not run this script as root!"
        log "aborting installation..."
        exit
    fi

    target=$(verify_platform)
    check_dependencies
    check_ssl_i386

    if [ "${DRY_RUN}" -eq 1 ]; then
        install_dir="./dry-run"
        rm -rf "${install_dir}"
        mkdir -p "${install_dir}" || exit 1
    else
        install_dir=$(mktemp -d) || exit 1
    fi
    trap 'rm -rf "${install_dir}"' EXIT
    extract_path="${install_dir}/files"

    if [ -n "${RUN_ID}" ]; then
        log "\nInstalling from GitHub Actions run ${RUN_ID}\n"
        confirm_installation
        log "receiving packages..."

        log "(1/2) Downloading and unpacking artifact from run ${RUN_ID}..."
        fetch_artifact_from_run "${RUN_ID}" "${extract_path}" || exit 1
        log "(2/2) Installing millennium..."
    else
        release_info=$(fetch_release_info)
        tag="${release_info%%:*}"
        size=$(format_size "${release_info##*:}")

        install_size_uri="${DOWNLOAD_URI}/v${tag}/millennium-v${tag}-${target}.installsize"
        download_uri="${DOWNLOAD_URI}/v${tag}/millennium-v${tag}-${target}.tar.gz"
        sha256_uri="${DOWNLOAD_URI}/v${tag}/millennium-v${tag}-${target}.sha256"

        sha256digest=$(curl -sL "${sha256_uri}")
        installed_size=$(format_size "$(curl -sL "${install_size_uri}")")

        log "\nPackages (1) millennium@${tag}-${target#*-}\n"
        log "Total Download Size:  $(printf "%10s\n" "${size}")"
        log "Total Installed Size: $(printf "%10s\n" "${installed_size}")"

        confirm_installation
        log "receiving packages..."

        tar_file="${install_dir}/millennium-v${tag}-${target}.tar.gz"

        log "(1/4) Downloading millennium-v${tag}-${target}.tar.gz..."
        download_package "${download_uri}" "${tar_file}" || exit 1
        log "(2/4) Verifying checksums..."
        if (cd "${install_dir}" && echo "${sha256digest}" | verify_checksum); then
            echo -ne "\033[1A"
            log "(2/4) Verifying checksums... OK"
        else
            log "(2/4) Verifying checksums... FAILED" >&2
            exit 1
        fi
        log "(3/4) Unpacking millennium-v${tag}-${target}.tar.gz..."
        extract_package "${tar_file}" "${extract_path}" || { log "Failed to unpack ${tar_file}" >&2; exit 1; }
        log "(4/4) Installing millennium..."
    fi

    if ! install_millennium "${extract_path}"; then
        cleanup "${install_dir}"
        return 1
    fi

    if ! is_macos; then
        log ":: Running post-install scripts..."
        log "(1/1) Setting up shared object preloader hook..."
        post_install
    fi

    cleanup "${install_dir}"

    log "done.\n"
    log "You can now start Steam."
    log "https://docs.steambrew.app/users/getting-started/installation#post-installation"
}

main "$@"
