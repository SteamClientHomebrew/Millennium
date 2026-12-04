# `millennium` (macOS)

```
millennium install [--from DIR]  stage the runtime and register autostart
millennium setup [--from DIR]    stage the runtime
millennium load                  request a load into Steam
millennium watch                 watch Steam launches and exits
millennium status                show the release and Steam state
millennium uninstall             remove the runtime and autostart; keep plugins and config
```

## Signing

The build signs `millennium` ad hoc with `com.apple.security.cs.debugger`.
macOS asks for authorization on the first load.

## Staging

`setup` stages the build in `runtime/release-<hash>`, clears quarantine,
and switches `current`. Steam and its replacement Helpers keep using the
loaded release. The watcher prunes old releases on Steam exit. `setup`
also prunes them when Steam is closed.

`install` registers the LaunchAgent if needed. A registration failure
leaves the release staged. An existing watcher updates on its next start.
`scripts/install.sh` links the command after a successful install.

## Loading

`load requested` confirms submission. Check the macOS log for runtime
and CEF startup.

1. `load` takes `steam_osx`'s task port and has a new thread `dlopen` the
   bootstrap (`../dylib_bootstrap.cc`). The bootstrap starts the runtime and sets
   `DYLD_INSERT_LIBRARIES` to the child hook, restarting the CEF browser if it is
   already up.
2. In the browser, the child hook (`../child_hook.c`) loads `hhx64` and
   interposes `dlsym`, so Steam's lookup of `cef_browser_host_create_browser`
   returns `hhx64`'s wrapper. Every process it lands in removes it from
   `DYLD_INSERT_LIBRARIES`, so it never spreads past steam_osx's children.
3. `hhx64` drives CEF's in-process DevTools and talks to the runtime over unix
   sockets in `~/Library/Application Support/Millennium/`
   (`src/instrumentation/loopback/macos/`). It stays off if Steam's CEF major
   differs from the one its struct layout was taken from.

A Rosetta-translated task accepts only arm64 thread state, so `load` refuses a
Steam started under Rosetta.

## Logs

```sh
log stream --info --predicate 'subsystem == "app.steambrew.millennium"'
```

## Build

`./build.sh` compiles `millennium` for this Mac and signs it ad hoc.
