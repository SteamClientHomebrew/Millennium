#!/bin/bash
set -eu

build=$1
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
export HOME="$work" PATH="$work/bin:$PATH"
runtime="$HOME/Library/Application Support/Millennium/runtime"
plist="$HOME/Library/LaunchAgents/com.millennium.loader.plist"
export runtime agent_state="$work/agent"
mkdir "$work/bin"

cat > "$work/bin/launchctl" <<'EOF'
#!/bin/sh
case "$1" in
    print) test -f "$agent_state" ;;
    kickstart) [ "${fail_kickstart:-0}" = 0 ] && readlink "$runtime/current" > "$agent_state" ;;
    bootstrap) [ "${fail_bootstrap:-0}" = 0 ] && touch "$agent_state" ;;
    bootout) rm -f "$agent_state" ;;
esac
EOF
chmod +x "$work/bin/launchctl"

run_cli() {
    /usr/bin/sandbox-exec -p '(version 1) (allow default) (deny file-write* (literal "/usr/local/bin/millennium"))' \
        "$build/millennium" "$@"
}

if fail_bootstrap=1 run_cli install --from "$build" >"$work/output" 2>&1; then
    cat "$work/output" >&2
    exit 1
fi
grep -F 'could not register the LaunchAgent' "$work/output"
if grep -F 'millennium: installed' "$work/output"; then
    exit 1
fi
test ! -e "$plist"

run_cli setup --from "$build"
test ! -e "$agent_state"
run_cli install --from "$build"
before=$(readlink "$runtime/current")
update="$work/update"
mkdir "$update"
cp "$build/millennium" "$build"/{libmillennium,libmillennium_bootstrap,libmillennium_child_hook,libmillennium_hhx64}.dylib "$build"/libmillennium_luavm_* "$update/"
cp "$build/millennium" "$update/libmillennium_luavm_fixture"

printf '#!/bin/sh\nexit 1\n' > "$work/bin/xattr"
chmod +x "$work/bin/xattr"
if run_cli install --from "$update" >"$work/output" 2>&1; then
    cat "$work/output" >&2
    exit 1
fi
grep -F 'could not clear quarantine' "$work/output"
test "$(readlink "$runtime/current")" = "$before"
rm "$work/bin/xattr"

fail_bootstrap=1 run_cli install --from "$update"
test "$(readlink "$runtime/current")" != "$before"
test "$(cat "$agent_state")" = "$(readlink "$runtime/current")"
run_cli setup --from "$build"
test "$(cat "$agent_state")" = "$before"
for command in setup install; do
    if fail_kickstart=1 run_cli "$command" --from "$build" >"$work/output" 2>&1; then
        cat "$work/output" >&2
        exit 1
    fi
    grep -F 'could not restart the watcher' "$work/output"
    test -e "$plist"
done
cmp "$build/millennium" "$runtime/current/millennium"
mkdir "$runtime/v3.5.0"
run_cli uninstall
test ! -e "$runtime"
