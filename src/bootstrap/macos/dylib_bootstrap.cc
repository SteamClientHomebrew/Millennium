#include <dlfcn.h>
#include <libgen.h>
#include <libproc.h>
#include <limits.h>
#include <mach-o/dyld.h>
#include <os/log.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <string>

typedef int (*millennium_entry_t)(void);

static void* g_millennium_handle = nullptr;
static os_log_t g_log;

static bool is_steam_main_process()
{
    char path[PATH_MAX];
    uint32_t size = sizeof(path);
    if (_NSGetExecutablePath(path, &size) != 0) return false;
    const char* name = strrchr(path, '/');
    name = name ? name + 1 : path;
    return strcmp(name, "steam_osx") == 0;
}

// A browser that started before the bootstrap needs a restart to pick up the hook.
// Only the browser Helper is a direct child of steam_osx.
static void relaunch_cef_browser()
{
    pid_t children[256];
    const int count = proc_listchildpids(getpid(), children, sizeof(children));
    char path[PROC_PIDPATHINFO_MAXSIZE];
    for (int index = 0; index < count; ++index) {
        if (proc_pidpath(children[index], path, sizeof(path)) <= 0) continue;
        if (strstr(path, "Steam Helper.app/Contents/MacOS/Steam Helper")) {
            os_log(g_log, "restarting the CEF browser (pid %d) so it loads the child hook", children[index]);
            kill(children[index], SIGKILL);
            return;
        }
    }
}

__attribute__((constructor)) static void bootstrap_init()
{
    if (!is_steam_main_process()) return;
    // A restarted watcher also loads into a Steam that already runs Millennium.
    if (dlsym(RTLD_DEFAULT, "StartMillennium")) return;
    g_log = os_log_create("app.steambrew.millennium", "bootstrap");

    // Resolve "current" once. An update can switch it while Steam starts.
    Dl_info info;
    char self[PATH_MAX];
    if (!dladdr((void*)bootstrap_init, &info) || !realpath(info.dli_fname, self)) {
        os_log_error(g_log, "could not locate the bootstrap library");
        return;
    }
    const std::string release = std::string(dirname(self)) + '/';
    const auto sibling = [&release](const char* name) -> std::string
    {
        char path[PATH_MAX];
        return realpath((release + name).c_str(), path) ? path : "";
    };
    const std::string runtime = sibling(__MILLENNIUM_OUTPUT_NAME__);
    std::string inserts = sibling(__MILLENNIUM_CHILD_HOOK_OUTPUT_NAME__);
    const std::string helper_hook = sibling(__MILLENNIUM_HOOK_HELPER_OUTPUT_NAME__);
    if (runtime.empty() || inserts.empty() || helper_hook.empty()) {
        os_log_error(g_log, "the staged runtime is incomplete; run `millennium setup`");
        return;
    }

    // Load our hook first so it can remove itself before other libraries copy the list.
    if (const char* existing = getenv("DYLD_INSERT_LIBRARIES"); existing && *existing) {
        inserts += ':';
        inserts += existing;
    }
    setenv("DYLD_INSERT_LIBRARIES", inserts.c_str(), 1);
    setenv("MILLENNIUM_RUNTIME_PATH", runtime.c_str(), 1);
    setenv("MILLENNIUM_HOOK_HELPER_PATH", helper_hook.c_str(), 1);

    // CDP and loopback run over unix sockets the runtime listens on and hhx64 connects to.
    if (const char* home = getenv("HOME"); home && home[0]) {
        const std::string dir = std::string(home) + "/Library/Application Support/Millennium/";
        setenv("MILLENNIUM_CDP_SOCKET", (dir + "cdp.sock").c_str(), 1);
        setenv("MILLENNIUM_LOOPBACK_SOCKET", (dir + "loopback.sock").c_str(), 1);
    }

    g_millennium_handle = dlopen(runtime.c_str(), RTLD_NOW | RTLD_GLOBAL);
    if (!g_millennium_handle) {
        os_log_error(g_log, "could not load the runtime: %{public}s", dlerror());
        return;
    }

    auto start = (millennium_entry_t)dlsym(g_millennium_handle, "StartMillennium");
    if (!start || start() < 0) {
        os_log_error(g_log, "the runtime failed to start");
        dlclose(g_millennium_handle);
        g_millennium_handle = nullptr;
        return;
    }

    relaunch_cef_browser();
}

__attribute__((destructor)) static void bootstrap_cleanup()
{
    if (!g_millennium_handle) return;
    if (auto stop = (millennium_entry_t)dlsym(g_millennium_handle, "StopMillennium")) stop();
    dlclose(g_millennium_handle);
    g_millennium_handle = nullptr;
}
