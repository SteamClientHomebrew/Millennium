#!/bin/bash
set -eu

build=$1
cc=("$2")
shift 2
for arch in "$@"; do
    cc+=(-arch "$arch")
done
work=$(mktemp -d)
work=$(cd "$work" && pwd -P)
steam_pid=
trap 'if [ -n "$steam_pid" ]; then kill "$steam_pid" 2>/dev/null || true; wait "$steam_pid" || true; fi; rm -rf "$work"' EXIT
export HOME="$work" PATH="$work/bin:$PATH"
runtime="$work/Library/Application Support/Millennium/runtime"
cur="$runtime/current"

payload="$work/payload"
steam="$work/Steam.AppBundle/Steam/Contents/MacOS/steam_osx"
helper="$work/Helper"
mkdir -p "$payload" "${steam%/*}" "$work/bin"
ln -s /usr/bin/false "$work/bin/launchctl"  # leave the user's own watcher alone
cp "$build"/millennium "$build"/libmillennium_bootstrap.dylib "$build"/libmillennium_child_hook.dylib "$build"/libmillennium_luavm_* "$payload/"
"${cc[@]}" -o "$steam" "$(dirname "$0")/runtime_fixture.c"
cp "$steam" "$helper"
build_payload() {
    "${cc[@]}" -dynamiclib -x c -o "$payload/libmillennium.dylib" - <<EOF
int StartMillennium(void) { return $1; }
int StopMillennium(void) { return 0; }
EOF
    cp "$payload/libmillennium.dylib" "$payload/libmillennium_hhx64.dylib"
}

build_payload 1
/usr/bin/xattr -w com.apple.quarantine '0081;00000000;MillenniumTest;' "$payload/libmillennium.dylib"
"$build/millennium" setup --from "$payload"
if /usr/bin/xattr -p com.apple.quarantine "$cur/libmillennium.dylib" 2>/dev/null; then
    exit 1
fi
"$cur"/libmillennium_luavm_* --version

before=$(readlink "$cur")
"$build/millennium" setup --from "$payload"
test "$(readlink "$cur")" = "$before"
test "$(ls -d "$runtime"/release-* | wc -l)" -eq 1

hook="$runtime/$before/libmillennium_child_hook.dylib"
hhx64="$runtime/$before/libmillennium_hhx64.dylib"

# Put a distinct library past the old 4 KiB cutoff so truncation is visible.
inserts=/usr/lib/libz.1.dylib
while [ "${#inserts}" -lt 4096 ]; do
    inserts="$inserts:$inserts"
done
inserts="$inserts:/usr/lib/libbz2.1.0.dylib"
reply=$(DYLD_INSERT_LIBRARIES="$inserts" "$steam" "$cur/libmillennium_bootstrap.dylib" "$helper" <<< "")
test "$reply" = "$(printf '%s\n' "$hook:$inserts" "$inserts" "$hhx64")"

mkfifo "$work/requests" "$work/replies"
exec 3<>"$work/requests" 4<>"$work/replies"
"$steam" "$cur/libmillennium_bootstrap.dylib" "$helper" <&3 >&4 &
steam_pid=$!
read -r -t 10 reply <&4
test "$reply" = "$hook"

helper_release() {
    printf '\n' >&3
    read -r -t 10 reply <&4
    test "$reply" = "<unset>"
    read -r -t 10 reply <&4
    test "$reply" = "$hhx64"
}
helper_release

build_payload 2
"$build/millennium" setup --from "$payload"
after=$(readlink "$cur")
test "$after" != "$before"
helper_release

# Steam keeps the release it already runs.
reply=$("$steam" "$runtime/$before/libmillennium_bootstrap.dylib" "$helper" "$cur/libmillennium_bootstrap.dylib" <<< "q")
test "$reply" = "$hook"

cli_src="$(dirname "$0")/../../src/bootstrap/macos/cli"
"${cc[@]}" "$cli_src/millennium.c" -x c - -o "$work/watcher" <<'EOF'
#include <sys/types.h>
void watch_app_lifecycle(const char* bundle_id, void (*on_launch)(pid_t), void (*on_exit)(void))
{
    on_exit();
}
int write_agent_plist(const char* path, const char* label, const char* program)
{
    return -1;
}
EOF
"$work/watcher" watch
helper_release

printf 'q\n' >&3
wait "$steam_pid"
steam_pid=
if "$build/millennium" status | grep -Fxq 'steam:   not running'; then
    "$work/watcher" watch
    test ! -e "$runtime/$before"
    test "$(readlink "$cur")" = "$after"
fi
