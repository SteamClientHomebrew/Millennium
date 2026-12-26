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

`install` registers the LaunchAgent if needed. A registration or restart
failure leaves the release staged. `setup` and `install` restart an
existing watcher, which cannot load into Steam once its release is pruned.
`scripts/install.sh` links the command after a successful install.

## Loading

`load requested` confirms submission. Check the macOS log for runtime
and CEF startup.

1. `load` uses the task port of `steam_osx` to load the bootstrap
   (`../dylib_bootstrap.cc`) on a new thread. The bootstrap puts the child hook
   first in `DYLD_INSERT_LIBRARIES` and keeps the other entries in order.
   It starts the runtime and restarts the CEF browser if it's already running.
2. In each child process, the hook (`../child_hook.c`) removes itself from
   `DYLD_INSERT_LIBRARIES`. In the browser it also loads `hhx64` and interposes
   `dlsym` so Steam gets the `hhx64` wrapper for `cef_browser_host_create_browser`.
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
