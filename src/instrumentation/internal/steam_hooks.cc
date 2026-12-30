/**
 * ==================================================
 *   _____ _ _ _             _
 *  |     |_| | |___ ___ ___|_|_ _ _____
 *  | | | | | | | -_|   |   | | | |     |
 *  |_|_|_|_|_|_|___|_|_|_|_|_|___|_|_|_|
 *
 * ==================================================
 *
 * Copyright (c) 2026 Project Millennium
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in all
 * copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 * AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
 * SOFTWARE.
 */

#include <atomic>
#include <condition_variable>
#include <mutex>
#include <string>
#include <string_view>

#ifdef __linux__
#include <dlfcn.h>
#include <fcntl.h>
#include <linux/limits.h>
#include <pthread.h>
#include <sys/eventfd.h>
#include <sys/stat.h>
#include <unistd.h>
#endif
#include "millennium/filesystem.h" // IWYU pragma: keep
#include "millennium/logger.h"
#include "millennium/steam_hooks.h"
#include "millennium/cmdline_api.h"
#include "millennium/cmdline_parser.h"
#include "millennium/millennium_lifecycle.h"
#include "instrumentation/loopback_ipc.h"

std::mutex g_cdp_pipe_mutex;
std::condition_variable g_cdp_pipe_cv;
std::atomic<bool> g_cdp_pipes_ready{ false };
int g_cdp_pipe_generation = 0;

#ifdef _WIN32
#include <algorithm>
#include <cstring>
#include <cwchar>
#include <cwctype>
#include <iterator>
#include <optional>
#include <sstream>
#include <thread>
HANDLE g_cdp_pipe_read = INVALID_HANDLE_VALUE;
HANDLE g_cdp_pipe_write = INVALID_HANDLE_VALUE;
HANDLE g_cdp_child_read = INVALID_HANDLE_VALUE;
HANDLE g_cdp_child_write = INVALID_HANDLE_VALUE;
static HANDLE g_lb_child_read = INVALID_HANDLE_VALUE;
static HANDLE g_lb_child_write = INVALID_HANDLE_VALUE;
static std::thread g_pipe_drain_thread;
static std::atomic<bool> g_pipe_drain_stop{ false };
static std::mutex g_pipe_drain_mutex;
#elif __linux__
int g_cdp_pipe_read_fd = -1;
int g_cdp_pipe_write_fd = -1;
int g_cdp_pipe_change_efd = -1;
#endif

#ifdef __linux__
static std::string g_pv_shim_dir;
static std::string g_cdp_cmd_fifo;
static std::string g_cdp_resp_fifo;
static std::string g_lb_ipc_cmd_fifo;
static std::string g_lb_ipc_resp_fifo;

static std::string find_pvs64_binary()
{
#ifdef __PVS64_OUTPUT_ABSPATH__
    return __PVS64_OUTPUT_ABSPATH__;
#else
    return (platform::get_millennium_bin_path() / "libmillennium_pvs64").string();
#endif
}

static void cleanup_pv_shim()
{
    if (g_pv_shim_dir.empty()) {
        return;
    }

    unlink((g_pv_shim_dir + "/bin/pressure-vessel-unruntime").c_str());
    rmdir((g_pv_shim_dir + "/bin").c_str());

    /* fifo's live inside shim_dir; unlink in case pv-shim didn't. */
    if (!g_cdp_cmd_fifo.empty()) {
        unlink(g_cdp_cmd_fifo.c_str());
        g_cdp_cmd_fifo.clear();
    }

    if (!g_cdp_resp_fifo.empty()) {
        unlink(g_cdp_resp_fifo.c_str());
        g_cdp_resp_fifo.clear();
    }

    if (!g_lb_ipc_cmd_fifo.empty()) {
        unlink(g_lb_ipc_cmd_fifo.c_str());
        g_lb_ipc_cmd_fifo.clear();
    }

    if (!g_lb_ipc_resp_fifo.empty()) {
        unlink(g_lb_ipc_resp_fifo.c_str());
        g_lb_ipc_resp_fifo.clear();
    }

    rmdir(g_pv_shim_dir.c_str());
    g_pv_shim_dir.clear();
}

static bool create_pv_shim()
{
    cleanup_pv_shim();

    int command_fd = -1;
    int response_fd = -1;
    int lb_cmd_fd = -1;
    int lb_resp_fd = -1;

    char tmp[] = "/tmp/.millennium-pv-XXXXXX";
    const char* mkd_temp_directory = mkdtemp(tmp);

    if (!mkd_temp_directory) {
        LOG_ERROR("create_pv_shim: mkdtemp failed (errno {})", errno);
        return false;
    }

    std::string shim_directory = mkd_temp_directory;
    std::string binary_directory = shim_directory + "/bin";
    std::string command_fifo_directory = shim_directory + "/cmd.fifo";
    std::string response_fifo_directory = shim_directory + "/resp.fifo";
    std::string lb_cmd_fifo_path = shim_directory + "/lb-cmd.fifo";
    std::string lb_resp_fifo_path = shim_directory + "/lb-resp.fifo";

    if (mkdir(binary_directory.c_str(), 0755) < 0) {
        goto cleanup;
    }

    if (mkfifo(command_fifo_directory.c_str(), 0600) < 0 || mkfifo(response_fifo_directory.c_str(), 0600) < 0 || mkfifo(lb_cmd_fifo_path.c_str(), 0600) < 0 ||
        mkfifo(lb_resp_fifo_path.c_str(), 0600) < 0) {
        LOG_ERROR("create_pv_shim: mkfifo failed (errno {})", errno);
        goto cleanup;
    }

    command_fd = open(command_fifo_directory.c_str(), O_RDWR | O_CLOEXEC);
    response_fd = open(response_fifo_directory.c_str(), O_RDWR | O_CLOEXEC);
    lb_cmd_fd = open(lb_cmd_fifo_path.c_str(), O_RDWR | O_CLOEXEC);
    lb_resp_fd = open(lb_resp_fifo_path.c_str(), O_RDWR | O_CLOEXEC);

    if (command_fd < 0 || response_fd < 0 || lb_cmd_fd < 0 || lb_resp_fd < 0) {
        LOG_ERROR("create_pv_shim: open FIFO failed (errno {})", errno);
        goto cleanup;
    }

    g_cdp_pipe_write_fd = command_fd;
    g_cdp_pipe_read_fd = response_fd;
    g_cdp_cmd_fifo = command_fifo_directory;
    g_cdp_resp_fifo = response_fifo_directory;
    g_lb_ipc_cmd_fifo = lb_cmd_fifo_path;
    g_lb_ipc_resp_fifo = lb_resp_fifo_path;

    register_loopback_conn(lb_cmd_fd, lb_resp_fd);

    {
        std::string pvs64 = find_pvs64_binary();
        if (pvs64.empty()) {
            LOG_ERROR("create_pv_shim: libmillennium_pvs64 binary not found");
            goto cleanup;
        }

        std::string shim_bin = binary_directory + "/pressure-vessel-unruntime";

        if (symlink(pvs64.c_str(), shim_bin.c_str()) < 0) {
            LOG_ERROR("create_pv_shim: symlink {} → {} failed (errno {})", pvs64, shim_bin, errno);
            goto cleanup;
        }
    }
    g_pv_shim_dir = shim_directory;
    return true;

cleanup:
    if (command_fd >= 0) close(command_fd);
    if (response_fd >= 0) close(response_fd);
    if (lb_cmd_fd >= 0) close(lb_cmd_fd);
    if (lb_resp_fd >= 0) close(lb_resp_fd);

    unlink(command_fifo_directory.c_str());
    unlink(response_fifo_directory.c_str());
    unlink(lb_cmd_fifo_path.c_str());
    unlink(lb_resp_fifo_path.c_str());
    rmdir(binary_directory.c_str());
    rmdir(mkd_temp_directory);

    return false;
}
#endif /* __linux__ */

#ifdef _WIN32
static void stop_pipe_drain_locked()
{
    g_pipe_drain_stop = true;
    if (g_pipe_drain_thread.joinable()) {
        HANDLE hThread = reinterpret_cast<HANDLE>(g_pipe_drain_thread.native_handle());
        /**
         * the drain thread may not have entered ReadFile yet when we call
         * CancelSynchronousIo, in which case it silently does nothing and the
         * thread would otherwise block forever once it does call ReadFile.
         * keep retrying until the thread has actually exited, but give up
         * after a bounded amount of time so shutdown can't hang forever.
         */
        constexpr int kMaxWaitMs = 15000;
        int waited_ms = 0;
        while (WaitForSingleObject(hThread, 0) == WAIT_TIMEOUT && waited_ms < kMaxWaitMs) {
            CancelSynchronousIo(hThread);
            Sleep(1);
            waited_ms++;
        }

        if (WaitForSingleObject(hThread, 0) == WAIT_TIMEOUT) {
            logger.warn("stop_pipe_drain: CDP pipe drain thread did not exit within {}ms, detaching.", kMaxWaitMs);
            g_pipe_drain_thread.detach();
        } else {
            g_pipe_drain_thread.join();
        }
    }
}

void stop_pipe_drain()
{
    std::lock_guard<std::mutex> lock(g_pipe_drain_mutex);
    stop_pipe_drain_locked();
}
#endif

const char* Plat_HookedCreateSimpleProcess(const char* cmd, bool* matched = nullptr)
{
    if (matched) *matched = false;

    if (!cmd) {
        LOG_ERROR("Plat_HookedCreateSimpleProcess: received null cmd");
        return cmd;
    }

    logger.log("Plat_HookedCreateSimpleProcess: cmd = {}", cmd);
    command cmd_line(cmd);

    const char* target_executable =
#ifdef _WIN32
        "steamwebhelper.exe";
#elif __linux__
        "steamwebhelper.sh";
#elif __APPLE__
        "Steam Helper";
#endif

    const std::string_view executable = cmd_line.executable();

    bool is_webhelper_target = executable == target_executable;
#if defined(MILLENNIUM_LINUX_X64)
    /** The SteamRT3 client launches the webhelper ELF directly, not the shell wrapper. */
    is_webhelper_target = is_webhelper_target || executable == "steamwebhelper";
#endif

    if (!is_webhelper_target) {
        logger.log("dispatching: {}", cmd_line.exec);
        return cmd;
    }

    /**
     * CEF relaunches same bin for internal GPU/renderer/utility
     * Only the top-level browser process launch should get
     * CDP/loopback pipe setup below; subprocess relaunches never carry "--type="
     */
    for (const auto& param : cmd_line.params) {
        if (param.compare(0, 7, "--type=") == 0) {
            logger.log("dispatching subprocess relaunch: {}", cmd);
            return cmd;
        }
    }

    if (matched) *matched = true;

    if (!millennium_lifecycle::get().backends_loaded.flag.load()) {
        millennium_lifecycle::get().backends_loaded.wait();
    }

    bool is_developer_mode = CommandLineArguments::has_argument("-dev");

    cmd_line.ensure_param("--enable-unsafe-extension-debugging");
    cmd_line.ensure_param("--disable-blink-features", "AutomationControlled");

    if (is_developer_mode) {
        cmd_line.ensure_param("--remote-allow-origins", "http://127.0.0.1:" DEFAULT_DEVTOOLS_PORT ",http://localhost:" DEFAULT_DEVTOOLS_PORT);
        cmd_line.ensure_param("--remote-debugging-address", "127.0.0.1");
        cmd_line.ensure_param("--remote-debugging-port", DEFAULT_DEVTOOLS_PORT);
    }

#ifdef _WIN32
    {
        stop_pipe_drain();
        if (g_cdp_pipe_read != INVALID_HANDLE_VALUE) {
            CloseHandle(g_cdp_pipe_read);
            g_cdp_pipe_read = INVALID_HANDLE_VALUE;
        }
        if (g_cdp_pipe_write != INVALID_HANDLE_VALUE) {
            CloseHandle(g_cdp_pipe_write);
            g_cdp_pipe_write = INVALID_HANDLE_VALUE;
        }
        if (g_cdp_child_read != INVALID_HANDLE_VALUE) {
            CloseHandle(g_cdp_child_read);
            g_cdp_child_read = INVALID_HANDLE_VALUE;
        }
        if (g_cdp_child_write != INVALID_HANDLE_VALUE) {
            CloseHandle(g_cdp_child_write);
            g_cdp_child_write = INVALID_HANDLE_VALUE;
        }

        SECURITY_ATTRIBUTES sa = { sizeof(sa), nullptr, TRUE };

        HANDLE hChildRead = INVALID_HANDLE_VALUE, hParentWrite = INVALID_HANDLE_VALUE;
        HANDLE hParentRead = INVALID_HANDLE_VALUE, hChildWrite = INVALID_HANDLE_VALUE;

        bool pipes_ok = CreatePipe(&hChildRead, &hParentWrite, &sa, 0) && CreatePipe(&hParentRead, &hChildWrite, &sa, 0);

        if (pipes_ok) {
            /** keep only child-side handles inheritable */
            SetHandleInformation(hParentWrite, HANDLE_FLAG_INHERIT, 0);
            SetHandleInformation(hParentRead, HANDLE_FLAG_INHERIT, 0);

            cmd_line.ensure_param("--remote-debugging-pipe");
            cmd_line.ensure_param("--remote-debugging-io-pipes", std::format("{},{}", reinterpret_cast<uintptr_t>(hChildRead), reinterpret_cast<uintptr_t>(hChildWrite)).c_str());

            g_cdp_pipe_read = hParentRead;
            g_cdp_pipe_write = hParentWrite;
            g_cdp_child_read = hChildRead;
            g_cdp_child_write = hChildWrite;

            logger.log("CDP pipes created (child read={}, child write={}, parent read={}, parent write={})", reinterpret_cast<uintptr_t>(hChildRead),
                       reinterpret_cast<uintptr_t>(hChildWrite), reinterpret_cast<uintptr_t>(hParentRead), reinterpret_cast<uintptr_t>(hParentWrite));

            {
                std::lock_guard<std::mutex> drain_lock(g_pipe_drain_mutex);
                stop_pipe_drain_locked();
                g_pipe_drain_stop = false;
                g_pipe_drain_thread = std::thread([hRead = hParentRead]()
                {
                    char buf[4096];
                    DWORD bytesRead = 0;
                    while (!g_pipe_drain_stop.load(std::memory_order_acquire)) {
                        if (!ReadFile(hRead, buf, sizeof(buf), &bytesRead, nullptr)) break;
                    }
                    logger.log("CDP pipe drain thread exited.");
                });
            }

            {
                std::lock_guard<std::mutex> lock(g_cdp_pipe_mutex);
                g_cdp_pipe_generation++;
                g_cdp_pipes_ready = true;
            }
            g_cdp_pipe_cv.notify_all();
        } else {
            LOG_ERROR("Failed to create CDP pipes (error {}), falling back to port-only debugging.", GetLastError());
            if (hChildRead != INVALID_HANDLE_VALUE) CloseHandle(hChildRead);
            if (hParentWrite != INVALID_HANDLE_VALUE) CloseHandle(hParentWrite);
        }

        /* loopback IPC pipes: host writes patch lists, reads log/patch_event */
        {
            HANDLE hLbChildRead = INVALID_HANDLE_VALUE, hLbParentWrite = INVALID_HANDLE_VALUE;
            HANDLE hLbParentRead = INVALID_HANDLE_VALUE, hLbChildWrite = INVALID_HANDLE_VALUE;
            SECURITY_ATTRIBUTES sa2 = { sizeof(sa2), nullptr, TRUE };

            bool lb_ok = CreatePipe(&hLbChildRead, &hLbParentWrite, &sa2, 0) && CreatePipe(&hLbParentRead, &hLbChildWrite, &sa2, 0);

            if (lb_ok) {
                SetHandleInformation(hLbParentWrite, HANDLE_FLAG_INHERIT, 0);
                SetHandleInformation(hLbParentRead, HANDLE_FLAG_INHERIT, 0);

                cmd_line.ensure_param("--millennium-loopback-ipc-handles",
                                      std::format("{},{}", reinterpret_cast<uintptr_t>(hLbChildRead), reinterpret_cast<uintptr_t>(hLbChildWrite)).c_str());

                g_lb_child_read = hLbChildRead;
                g_lb_child_write = hLbChildWrite;

                register_loopback_conn(hLbParentWrite, hLbParentRead);
            } else {
                LOG_ERROR("Failed to create loopback IPC pipes (error {}).", GetLastError());
                if (hLbChildRead != INVALID_HANDLE_VALUE) CloseHandle(hLbChildRead);
                if (hLbParentWrite != INVALID_HANDLE_VALUE) CloseHandle(hLbParentWrite);
            }
        }
    }
#elif __linux__
    {
        cmd_line.ensure_param("--remote-debugging-pipe");

        if (create_pv_shim()) {
            cmd_line.ensure_param("--millennium-loopback-ipc-fds", "5,6");
            cmd_line.params.insert(cmd_line.params.begin(), cmd_line.exec);
#if defined(MILLENNIUM_LINUX_X64)
            /**
             * The SteamRT3 client already runs inside its pressure-vessel container, so there is
             * no pressure-vessel stage in front of the webhelper to impersonate. libmillennium_pvs64
             * reopens the FIFOs on fds 3-6 and execs the command directly.
             *
             * The shim lives beside this library. On an FHS layout that is /usr/lib/millennium,
             * which only exists on the host, so translate it through /run/host when needed.
             */
            std::string pvs64 = find_pvs64_binary();
            if (access(pvs64.c_str(), X_OK) != 0) {
                std::string host_path = "/run/host" + pvs64;
                if (access(host_path.c_str(), X_OK) == 0) pvs64 = host_path;
            }

            cmd_line.params.insert(cmd_line.params.begin(), pvs64);
            cmd_line.params.insert(cmd_line.params.begin(), "PRESSURE_VESSEL_PREFIX=" + g_pv_shim_dir);
            cmd_line.params.insert(cmd_line.params.begin(), "MILLENNIUM_PVS64_DIRECT_EXEC=1");
#else
            cmd_line.params.insert(cmd_line.params.begin(), "PRESSURE_VESSEL_PREFIX=" + g_pv_shim_dir);
#endif
            cmd_line.exec = "/usr/bin/env";

            if (g_cdp_pipe_change_efd < 0) {
                g_cdp_pipe_change_efd = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
            } else {
                /** signal pipe_read_loop to exit, a new pipe has replaced the old one */
                const uint64_t val = 1;
                [[maybe_unused]] ssize_t _ = write(g_cdp_pipe_change_efd, &val, sizeof(val));
            }
        }
        {
            std::lock_guard<std::mutex> lock(g_cdp_pipe_mutex);
            g_cdp_pipe_generation++;
            g_cdp_pipes_ready = true;
        }
        g_cdp_pipe_cv.notify_all();
    }
#endif

    static thread_local std::string result;
    result = cmd_line.build();
    return result.c_str();
}

#ifdef _WIN32
#define SNARE_STATIC
#define SNARE_IMPLEMENTATION
#include <libsnare.h>

#include "millennium/argp_win32.h"
#include "millennium/logger.h"
#include "millennium/plat_msg.h"

#define LDR_DLL_NOTIFICATION_REASON_LOADED 1
#define LDR_DLL_NOTIFICATION_REASON_UNLOADED 2

LdrRegisterDllNotification_t LdrRegisterDllNotification = nullptr;
LdrUnregisterDllNotification_t LdrUnregisterDllNotification = nullptr;
PVOID g_notification_cookie = nullptr;

using CreateProcessInternalW_t = BOOL(WINAPI*)(HANDLE, LPCWSTR, LPWSTR, LPSECURITY_ATTRIBUTES, LPSECURITY_ATTRIBUTES, BOOL, DWORD, LPVOID, LPCWSTR, LPSTARTUPINFOW,
                                               LPPROCESS_INFORMATION, PHANDLE);

static snare_inline_t g_rdcw_hook = nullptr;
static snare_inline_t g_create_process_internal_hook = nullptr;

static std::string wide_to_utf8(const wchar_t* wide)
{
    if (!wide) return {};
    int len = WideCharToMultiByte(CP_UTF8, 0, wide, -1, nullptr, 0, nullptr, nullptr);
    if (len <= 0) return {};
    std::string out(static_cast<size_t>(len - 1), '\0');
    WideCharToMultiByte(CP_UTF8, 0, wide, -1, out.data(), len, nullptr, nullptr);
    return out;
}

static std::wstring utf8_to_wide(const std::string& utf8)
{
    if (utf8.empty()) return {};
    int len = MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), -1, nullptr, 0);
    if (len <= 0) return {};
    std::wstring out(static_cast<size_t>(len - 1), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), -1, out.data(), len);
    return out;
}

/**
 * Windows applies these compatibility layers with AcGenral.dll, which loads version.dll from System32 before
 * the web helper's own imports are resolved, so our version.dll next to the web helper is never loaded.
 */
static bool is_hook_blocking_layer(const std::wstring& layer)
{
    /** the first one is "Disable fullscreen optimizations" */
    constexpr const wchar_t* blocking_layers[] = { L"DisableDXMaximizedWindowedMode", L"DXAllowModeChangeOnLaunchL", L"DXAllowModeChangeOnLaunchM",
                                                   L"DXAllowModeChangeOnLaunchH" };

    return std::any_of(std::begin(blocking_layers), std::end(blocking_layers), [&](const wchar_t* name) { return _wcsicmp(layer.c_str(), name) == 0; });
}

/**
 * Layers can also be stored in the registry for the web helper itself. Windows adds those when the process
 * starts, unless __COMPAT_LAYER begins with "!".
 *
 * Returns the stored layers that can be kept, or nothing if none of the stored ones block the hook.
 */
static std::optional<std::wstring> stored_layers_to_keep(const std::wstring& executable)
{
    bool blocked = false;
    std::wstring kept;

    for (HKEY root : { HKEY_CURRENT_USER, HKEY_LOCAL_MACHINE }) {
        wchar_t value[1024];
        DWORD size = sizeof(value);
        if (RegGetValueW(root, L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\AppCompatFlags\\Layers", executable.c_str(), RRF_RT_REG_SZ, nullptr, value, &size) !=
            ERROR_SUCCESS)
            continue;

        std::wistringstream layers(value);
        for (std::wstring layer; layers >> layer;) {
            if (is_hook_blocking_layer(layer)) {
                blocked = true;
            } else if (std::iswalpha(layer.front())) { /** skips flags like "~", they aren't layers */
                kept.append(L" ").append(layer);
            }
        }
    }

    if (!blocked) return std::nullopt;
    return kept;
}

/**
 * The web helper gets layers from two places: it inherits the ones set on steam.exe through __COMPAT_LAYER,
 * and it can have its own in the registry.
 *
 * Returns a copy of the environment that starts it without the layers that block our hook, or nothing if
 * there are none. Other layers are kept.
 */
static std::optional<std::wstring> environment_without_blocking_layers(const std::wstring& executable, LPVOID lpEnvironment, DWORD dwCreationFlags)
{
    constexpr std::wstring_view variable = L"__COMPAT_LAYER=";

    std::wstring block;
    const auto copy_block = [&block](const wchar_t* env)
    {
        const wchar_t* end = env;
        while (*end) end += std::wcslen(end) + 1;
        block.assign(env, end);
    };

    if (!lpEnvironment) {
        LPWCH inherited = GetEnvironmentStringsW();
        if (!inherited) return std::nullopt;
        copy_block(inherited);
        FreeEnvironmentStringsW(inherited);
    } else if (dwCreationFlags & CREATE_UNICODE_ENVIRONMENT) {
        copy_block(static_cast<const wchar_t*>(lpEnvironment));
    } else {
        const char* env = static_cast<const char*>(lpEnvironment);
        const char* end = env;
        while (*end) end += std::strlen(end) + 1;

        const int size = static_cast<int>(end - env);
        block.resize(static_cast<size_t>(size));
        block.resize(static_cast<size_t>(MultiByteToWideChar(CP_ACP, 0, env, size, block.data(), size)));
    }

    std::wstring result;
    std::wstring kept;
    bool removed = false;

    for (size_t pos = 0; pos < block.size();) {
        const std::wstring entry = block.c_str() + pos;
        pos += entry.size() + 1;

        if (_wcsnicmp(entry.c_str(), variable.data(), variable.size()) != 0) {
            result.append(entry).push_back(L'\0');
            continue;
        }

        std::wistringstream layers(entry.substr(variable.size()));
        for (std::wstring layer; layers >> layer;) {
            if (is_hook_blocking_layer(layer)) {
                removed = true;
                continue;
            }
            if (!kept.empty()) kept += L' ';
            kept += layer;
        }
    }

    if (const auto stored = stored_layers_to_keep(executable); stored && !kept.starts_with(L'!')) {
        if (!kept.empty()) kept.insert(0, L" ");
        kept = L"!" + kept + *stored;
        removed = true;
    }

    if (!removed) return std::nullopt;
    if (!kept.empty()) result.append(variable).append(kept).push_back(L'\0');

    /** an environment block ends with an empty string, and an empty block still needs two terminators */
    if (result.empty()) result.push_back(L'\0');
    result.push_back(L'\0');
    return result;
}

BOOL WINAPI hooked_create_process_internal_w(HANDLE hUserToken, LPCWSTR lpApplicationName, LPWSTR lpCommandLine, LPSECURITY_ATTRIBUTES lpProcessAttributes,
                                             LPSECURITY_ATTRIBUTES lpThreadAttributes, BOOL bInheritHandles, DWORD dwCreationFlags, LPVOID lpEnvironment,
                                             LPCWSTR lpCurrentDirectory, LPSTARTUPINFOW lpStartupInfo, LPPROCESS_INFORMATION lpProcessInformation, PHANDLE hNewToken)
{
    auto orig = reinterpret_cast<CreateProcessInternalW_t>(snare_inline_get_trampoline(g_create_process_internal_hook));

    static thread_local std::wstring rewritten_cmd_line;

    if (lpCommandLine && std::wcsstr(lpCommandLine, L"steamwebhelper") != nullptr) {
        std::string narrow_cmd = wide_to_utf8(lpCommandLine);
        bool matched = false;
        const char* rewritten = Plat_HookedCreateSimpleProcess(narrow_cmd.c_str(), &matched);

        if (matched) {
            rewritten_cmd_line = utf8_to_wide(rewritten);
            LPWSTR effective_cmd_line = rewritten_cmd_line.data();

            logger.log("CreateProcessInternalW hook fired for steamwebhelper (bInheritHandles: {} -> TRUE, dwCreationFlags: 0x{:X})", bInheritHandles, dwCreationFlags);

            auto environment = environment_without_blocking_layers(utf8_to_wide(command(narrow_cmd.c_str()).exec), lpEnvironment, dwCreationFlags);
            if (environment) {
                logger.log("Starting steamwebhelper without the fullscreen compatibility layers, they would keep the webhelper hook from loading");
                lpEnvironment = environment->data();
                dwCreationFlags |= CREATE_UNICODE_ENVIRONMENT;
            }

            std::vector<HANDLE> inherit_handles;
            if (g_cdp_child_read != INVALID_HANDLE_VALUE) inherit_handles.push_back(g_cdp_child_read);
            if (g_cdp_child_write != INVALID_HANDLE_VALUE) inherit_handles.push_back(g_cdp_child_write);
            if (g_lb_child_read != INVALID_HANDLE_VALUE) inherit_handles.push_back(g_lb_child_read);
            if (g_lb_child_write != INVALID_HANDLE_VALUE) inherit_handles.push_back(g_lb_child_write);

            SIZE_T attr_size = 0;
            InitializeProcThreadAttributeList(nullptr, 1, 0, &attr_size);
            auto attr_buf = std::make_unique<char[]>(attr_size);
            auto attr_list = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(attr_buf.get());

            bool attr_init_ok = InitializeProcThreadAttributeList(attr_list, 1, 0, &attr_size);
            if (attr_init_ok &&
                UpdateProcThreadAttribute(attr_list, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, inherit_handles.data(), inherit_handles.size() * sizeof(HANDLE), nullptr, nullptr)) {
                STARTUPINFOEXW siex{};
                siex.StartupInfo = *lpStartupInfo;
                siex.StartupInfo.cb = sizeof(STARTUPINFOEXW);
                siex.lpAttributeList = attr_list;

                BOOL result = orig(hUserToken, lpApplicationName, effective_cmd_line, lpProcessAttributes, lpThreadAttributes, TRUE, dwCreationFlags | EXTENDED_STARTUPINFO_PRESENT,
                                   lpEnvironment, lpCurrentDirectory, reinterpret_cast<LPSTARTUPINFOW>(&siex), lpProcessInformation, hNewToken);

                DeleteProcThreadAttributeList(attr_list);

                if (g_cdp_child_read != INVALID_HANDLE_VALUE) {
                    CloseHandle(g_cdp_child_read);
                    g_cdp_child_read = INVALID_HANDLE_VALUE;
                }
                if (g_cdp_child_write != INVALID_HANDLE_VALUE) {
                    CloseHandle(g_cdp_child_write);
                    g_cdp_child_write = INVALID_HANDLE_VALUE;
                }
                if (g_lb_child_read != INVALID_HANDLE_VALUE) {
                    CloseHandle(g_lb_child_read);
                    g_lb_child_read = INVALID_HANDLE_VALUE;
                }
                if (g_lb_child_write != INVALID_HANDLE_VALUE) {
                    CloseHandle(g_lb_child_write);
                    g_lb_child_write = INVALID_HANDLE_VALUE;
                }
                return result;
            }

            if (attr_init_ok) DeleteProcThreadAttributeList(attr_list);
            LOG_ERROR("Failed to build PROC_THREAD_ATTRIBUTE_HANDLE_LIST (error {}), falling back to full inherit.", GetLastError());

            BOOL result = orig(hUserToken, lpApplicationName, effective_cmd_line, lpProcessAttributes, lpThreadAttributes, TRUE, dwCreationFlags, lpEnvironment, lpCurrentDirectory,
                               lpStartupInfo, lpProcessInformation, hNewToken);
            if (g_cdp_child_read != INVALID_HANDLE_VALUE) {
                CloseHandle(g_cdp_child_read);
                g_cdp_child_read = INVALID_HANDLE_VALUE;
            }
            if (g_cdp_child_write != INVALID_HANDLE_VALUE) {
                CloseHandle(g_cdp_child_write);
                g_cdp_child_write = INVALID_HANDLE_VALUE;
            }
            if (g_lb_child_read != INVALID_HANDLE_VALUE) {
                CloseHandle(g_lb_child_read);
                g_lb_child_read = INVALID_HANDLE_VALUE;
            }
            if (g_lb_child_write != INVALID_HANDLE_VALUE) {
                CloseHandle(g_lb_child_write);
                g_lb_child_write = INVALID_HANDLE_VALUE;
            }
            return result;
        }
    }

    return orig(hUserToken, lpApplicationName, lpCommandLine, lpProcessAttributes, lpThreadAttributes, bInheritHandles, dwCreationFlags, lpEnvironment, lpCurrentDirectory,
                lpStartupInfo, lpProcessInformation, hNewToken);
}

static std::once_flag g_create_process_hook_once;

VOID install_create_process_hook()
{
    std::call_once(g_create_process_hook_once, [&]()
    {
        HMODULE kernelbase = GetModuleHandleW(L"kernelbase.dll");
        FARPROC cpi_proc = kernelbase ? GetProcAddress(kernelbase, "CreateProcessInternalW") : nullptr;
        if (!cpi_proc) {
            HMODULE kernel32 = GetModuleHandleW(L"kernel32.dll");
            cpi_proc = kernel32 ? GetProcAddress(kernel32, "CreateProcessInternalW") : nullptr;
        }

        if (cpi_proc) {
            g_create_process_internal_hook = snare_inline_new(reinterpret_cast<void*>(cpi_proc), reinterpret_cast<void*>(&hooked_create_process_internal_w));
            if (g_create_process_internal_hook) {
                int hook_result = snare_inline_install(g_create_process_internal_hook);
                if (hook_result < 0) {
                    LOG_ERROR("CreateProcessInternalW hook install failed (snare returned {})", hook_result);
                } else {
                    logger.log("CreateProcessInternalW hook installed successfully");
                }
            } else {
                LOG_ERROR("CreateProcessInternalW hook creation failed (snare_inline_new returned null)");
            }
        } else {
            platform::messagebox::show("Millennium", "Failed to resolve CreateProcessInternalW from kernelbase.dll or kernel32.dll", platform::messagebox::error);
        }
    });
}

/**
 * Millennium uses dll_notification_callback to hook when steamclient.dll unloaded
 * This signifies the Steam Client is unloading.
 * The reason it is done this way is to prevent windows loader lock from deadlocking or destroying parts of Millennium.
 * When we are running inside the callback, we are inside the loader lock (so windows can't continue loading/unloading dlls)
 */
VOID handle_steam_unload()
{
    millennium_lifecycle::get().disconnect_frontend.store(true);
    logger.warn("Terminate condition variable signaled, exiting...");
}

VOID handle_steam_load()
{
    logger.log("[dll_notification_callback] Notified that Steam UI has loaded, notifying main thread...");
    millennium_lifecycle::get().steam_ui_loaded.notify();
}

VOID CALLBACK dll_notification_callback(ULONG notification_reason, PLDR_DLL_NOTIFICATION_DATA notification_data, [[maybe_unused]] PVOID context)
{
    std::wstring_view base_dll_name(notification_data->BaseDllName->Buffer, notification_data->BaseDllName->Length / sizeof(WCHAR));

    /** hook Steam load */
    if (notification_reason == LDR_DLL_NOTIFICATION_REASON_LOADED && base_dll_name == L"steamui.dll") {
        handle_steam_load();
        return;
    }

    /** hook Steam unload */
    if (notification_reason == LDR_DLL_NOTIFICATION_REASON_UNLOADED && base_dll_name == L"steamclient64.dll") {
        logger.log("[dll_notification_callback] Notified that steamclient64.dll has unloaded, handling Steam unload...");
        handle_steam_unload();
        return;
    }
}

void handle_already_loaded(LPCWSTR dll_name)
{
    HMODULE module = GetModuleHandleW(dll_name);

    if (!module) {
        return;
    }

    LDR_DLL_NOTIFICATION_DATA notif_data = {};
    UNICODE_STRING unicode_dll_name = {};
    unicode_dll_name.Buffer = const_cast<PWSTR>(dll_name);
    unicode_dll_name.Length = static_cast<USHORT>(wcslen(dll_name) * sizeof(WCHAR));
    notif_data.BaseDllName = &unicode_dll_name;
    notif_data.DllBase = module;
    dll_notification_callback(LDR_DLL_NOTIFICATION_REASON_LOADED, &notif_data, nullptr);
}

/**
 * Hook and disable ReadDirectoryChangesW to prevent the Steam client from monitoring changes
 * to the steamui dir, which is incredibly fucking annoying during development.
 *
 * Calls that originate from Millennium (e.g. file_watcher) are passed through to the real API.
 */
BOOL WINAPI hooked_read_directory_changes_w(HANDLE hDirectory, LPVOID lpBuffer, DWORD nBufferLength, BOOL bWatchSubtree, DWORD dwNotifyFilter, LPDWORD lpBytesReturned,
                                            LPOVERLAPPED lpOverlapped, LPOVERLAPPED_COMPLETION_ROUTINE lpCompletionRoutine)
{
    auto orig = reinterpret_cast<decltype(&ReadDirectoryChangesW)>(snare_inline_get_trampoline(g_rdcw_hook));
    const auto invoke_original = [&]()
    {
        return orig(hDirectory, lpBuffer, nBufferLength, bWatchSubtree, dwNotifyFilter, lpBytesReturned, lpOverlapped, lpCompletionRoutine);
    };

    wchar_t dir_path[MAX_PATH] = {};
    if (GetFinalPathNameByHandleW(hDirectory, dir_path, MAX_PATH, FILE_NAME_NORMALIZED)) {
        std::error_code ec;
        std::filesystem::path watched = std::filesystem::canonical(std::filesystem::path(dir_path), ec);
        if (ec) return invoke_original();
        std::filesystem::path steamui = std::filesystem::canonical(platform::get_steam_path() / "steamui", ec);
        if (ec) return invoke_original();

        /* block calls to listen to the steamui folder */
        if (watched == steamui) {
            if (lpBytesReturned) *lpBytesReturned = 0;
            return TRUE;
        }
    }

    return invoke_original();
}

void register_dll_notifications()
{
    HMODULE ntdll_module = GetModuleHandleA("ntdll.dll");
    if (!ntdll_module) {
        return;
    }

    LdrRegisterDllNotification = reinterpret_cast<LdrRegisterDllNotification_t>((void*)GetProcAddress(ntdll_module, "LdrRegisterDllNotification"));
    LdrUnregisterDllNotification = reinterpret_cast<LdrUnregisterDllNotification_t>((void*)GetProcAddress(ntdll_module, "LdrUnregisterDllNotification"));

    if (!LdrRegisterDllNotification || !LdrUnregisterDllNotification) {
        return;
    }

    LdrRegisterDllNotification(0, dll_notification_callback, nullptr, &g_notification_cookie);

    // Check modules that were already loaded before the notification was registered.
    handle_already_loaded(L"steamui.dll");
    install_create_process_hook();
}

/**
 * Called from the background thread. By the time this runs, register_dll_notifications()
 * has already been called from DllMain, so the CreateProcessInternalW hook is guaranteed
 * to be in place.
 */
bool initialize_steam_hooks()
{
    const auto start_time = std::chrono::system_clock::now();
    logger.log("Waiting for Steam UI to load...");

    /** wait for steamui.dll to load (which signifies Steam is actually starting and not updating/verifying files) */
    millennium_lifecycle::get().steam_ui_loaded.wait();

    const auto end_time = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now() - start_time).count();
    logger.log("Steam UI loaded in {} ms, continuing Millennium startup...", end_time);

    /** only hook if developer mode is enabled */
    if (CommandLineArguments::has_argument("-dev")) {
        g_rdcw_hook = snare_inline_new(reinterpret_cast<void*>(&ReadDirectoryChangesW), reinterpret_cast<void*>(&hooked_read_directory_changes_w));
        if (g_rdcw_hook) snare_inline_install(g_rdcw_hook);
    }

    return g_notification_cookie != nullptr;
}

void uninitialize_steam_hooks()
{
    stop_pipe_drain();
    if (g_rdcw_hook) {
        snare_inline_remove(g_rdcw_hook);
        snare_inline_free(g_rdcw_hook);
        g_rdcw_hook = nullptr;
    }
    if (g_create_process_internal_hook) {
        snare_inline_remove(g_create_process_internal_hook);
        snare_inline_free(g_create_process_internal_hook);
        g_create_process_internal_hook = nullptr;
    }
}
#elif __linux__
#include "millennium/logger.h"

#include <dlfcn.h>
#include <string>
#define SNARE_STATIC
#define SNARE_IMPLEMENTATION
#include <libsnare.h>
#include <stdlib.h>

static snare_inline create_hook;

extern "C" int hooked_create_simple_process(const char* commandLine, unsigned char flags, char** environmentBlock, const char* currentDirectory)
{
    commandLine = Plat_HookedCreateSimpleProcess(commandLine);
    auto orig = reinterpret_cast<int (*)(const char* commandLine, unsigned char flags, char** environmentBlock, const char* currentDirectory)>(create_hook.get_trampoline());
    int result = orig(commandLine, flags, environmentBlock, currentDirectory);

    logger.log("[hooked_create_simple_process]: {}", commandLine);
    return result;
}

static void* get_module_handle(const char* libneedle, const char* symbol)
{
    void* handle = dlopen(libneedle, RTLD_NOW | RTLD_NOLOAD);
    if (handle) {
        void* s = dlsym(handle, symbol);
        dlclose(handle);
        if (s) return s;
    }

    void* s2 = dlsym(RTLD_DEFAULT, symbol);
    if (s2) return s2;

    return nullptr;
}

bool initialize_steam_hooks()
{
    const char* libneedle = "libtier0_s.so";
    const char* symbol = "CreateSimpleProcess";

    void* target = get_module_handle(libneedle, symbol);
    if (!target) {
        LOG_ERROR("Failed to locate symbol '{}'", symbol);
        return false;
    }

    logger.log("Located {} at address {}", symbol, target);
    const bool success = create_hook.install(target, (void*)hooked_create_simple_process);
    logger.log("Hook install success?: {}", success);
    return true;
}
#elif defined(__APPLE__)
// The bootstrap installs the Steam Helper hook before the runtime loads.
bool initialize_steam_hooks()
{
    return true;
}
#endif

void platform::wait_for_backend_load()
{
    logger.log("__backend_load was called!");
    millennium_lifecycle::get().backends_loaded.notify();
}

bool platform::initialize_steam_hooks()
{
#if defined(_WIN32) || defined(__linux__) || defined(__APPLE__)
    return ::initialize_steam_hooks();
#else
    return false;
#endif
}
