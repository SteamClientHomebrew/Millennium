# macOS loader

On macOS, the `millennium` command stages the runtime and loads it into the
running Steam. It uses no launcher, opens no debug port and changes no Steam
file, so a Steam update needs nothing re-applied.

## Install

`scripts/install.sh` downloads the release for this Mac's architecture and runs
`millennium install`; `--run-id <id>` takes a CI build instead.

```sh
curl -fsSL https://raw.githubusercontent.com/SteamClientHomebrew/Millennium/main/scripts/install.sh | bash
```

## Build

Build natively with the `arm64` preset on Apple silicon or `x86_64` on Intel.

```sh
brew install ninja openssl@3 libnghttp2 brotli zstd xz
cmake --preset osx-arm64-release -DOPENSSL_ROOT_DIR="$(brew --prefix openssl@3)"
cmake --build build/osx-arm64-release --target macos_runtime
bash scripts/macos/package.sh build/osx-arm64-release millennium-darwin-arm64.tar.gz
```

## Use

```sh
build/osx-arm64-release/millennium setup   # stage the build
build/osx-arm64-release/millennium load    # load into the running Steam
```

Steam must run natively; a Steam started under Rosetta cannot be loaded into.
Commands and internals: [`cli/README.md`](../../src/bootstrap/macos/cli/README.md).
