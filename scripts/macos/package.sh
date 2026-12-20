#!/bin/bash
set -euo pipefail

build=$1
archive=$2
payload=$(mktemp -d)
trap 'rm -rf "$payload"' EXIT

cmake --install "$build" --prefix "$payload" --component macos-runtime

for binary in "$payload"/*; do
    otool -arch all -l "$binary" | awk -v binary="${binary##*/}" '
        $1 == "cmd" { load = $2 ~ /DYLIB$/ && $2 != "LC_ID_DYLIB" }
        load && $1 == "name" && $2 !~ /^\/(usr\/lib|System\/Library)\// {
            print binary ": loads " $2 > "/dev/stderr"
            failed = 1
        }
        END { exit failed }'
done

tar -czf "$archive" -C "$payload" .
stat -f %z "$payload"/* | awk '{ size += $1 } END { print size }' > "${archive%.tar.gz}.installsize"
