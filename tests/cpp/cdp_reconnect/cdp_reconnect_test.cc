#include "millennium/plugin_loader.h"
#include "millennium/auth.h"
#include "millennium/backend_init.h"
#include "millennium/backend_mgr.h"
#include "millennium/cdp_connector.h"
#include "millennium/core_ipc.h"
#include "millennium/environment.h"
#include "millennium/ffi_binder.h"
#include "millennium/filesystem.h"
#include "millennium/http_hooks.h"
#include "millennium/life_cycle.h"
#include "millennium/millennium_lifecycle.h"
#include "millennium/millennium_updater.h"
#include "millennium/plugin_config.h"
#include "millennium/plugin_manager.h"
#include "millennium/plugin_webkit_world_mgr.h"
#include "millennium/semver.h"
#include "millennium/star_parser.h"
#include "millennium/steam_hooks.h"
#include "head/entry_point.h"
#include "instrumentation/patch_registry.h"
#include "mep/console_capture.h"
#include "mep/exception_capture.h"
#include "mep/patch_update_notifier.h"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <functional>
#include <iostream>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

using namespace std::chrono_literals;

#if defined(_WIN32) || defined(__linux__)
std::mutex g_cdp_pipe_mutex;
std::condition_variable g_cdp_pipe_cv;
int g_cdp_pipe_generation = 0;
#endif

namespace
{
void require(bool condition, const std::string& message)
{
    if (!condition) {
        throw std::runtime_error(message);
    }
}

struct lifecycle_tracker
{
    std::mutex mtx;
    std::vector<std::string> events;
    std::atomic<int> ffi_live{ 0 };
    std::atomic<int> world_live{ 0 };
    std::atomic<int> ffi_created{ 0 };
    std::atomic<int> world_created{ 0 };
    std::atomic<int> isolated_ctx_registered{ 0 };
    std::atomic<int> isolated_ctx_on_latest_ffi{ 0 };
    std::atomic<const ffi_binder*> latest_ffi{ nullptr };

    void record(std::string ev)
    {
        std::lock_guard<std::mutex> lock(mtx);
        events.push_back(std::move(ev));
    }
};

lifecycle_tracker g_tracker;

struct mock_browser
{
    std::string session_id;
    std::string script_id;
    std::mutex mtx;
    std::condition_variable cv;
    std::vector<json> sent;
    std::shared_ptr<cdp_client> client;
    std::atomic<int> reload_count{ 0 };
    std::atomic<int> remove_script_count{ 0 };
    std::atomic<int> add_script_count{ 0 };
    std::atomic<int> create_world_count{ 0 };
    std::atomic<bool> saw_stale_remove{ false };
    std::string active_script_id;

    mock_browser(std::string sid, std::string scid) : session_id(std::move(sid)), script_id(std::move(scid))
    {
        client = std::make_shared<cdp_client>([this](const std::string& payload) -> bool
        {
            const json msg = json::parse(payload);
            const std::string method = msg.value("method", "");
            const int id = msg.value("id", 0);

            {
                std::lock_guard<std::mutex> lock(mtx);
                sent.push_back(msg);
            }

            if (method == "Target.getTargets") {
                reply(id, { { "targetInfos", json::array({ { { "targetId", "shared-target-" + session_id }, { "title", "SharedJSContext" }, { "type", "page" } } }) } });
            } else if (method == "Target.attachToTarget") {
                reply(id, { { "sessionId", session_id } });
            } else if (method == "Runtime.enable" || method == "Runtime.addBinding" || method == "Page.enable" || method == "Runtime.evaluate" || method == "Fetch.enable") {
                reply(id, json::object());
            } else if (method == "Page.removeScriptToEvaluateOnNewDocument") {
                remove_script_count.fetch_add(1, std::memory_order_acq_rel);
                const std::string requested = msg.contains("params") ? msg["params"].value("identifier", "") : "";
                if (requested != active_script_id) {
                    saw_stale_remove.store(true, std::memory_order_release);
                    reply_error(id, -32000, "Script not found");
                } else {
                    active_script_id.clear();
                    reply(id, json::object());
                }
            } else if (method == "Page.addScriptToEvaluateOnNewDocument") {
                add_script_count.fetch_add(1, std::memory_order_acq_rel);
                active_script_id = script_id;
                reply(id, { { "identifier", script_id } });
            } else if (method == "Page.reload") {
                reload_count.fetch_add(1, std::memory_order_acq_rel);
                reply(id, json::object());
            } else if (method == "Page.getFrameTree") {
                reply(id, { { "frameTree", { { "frame", { { "id", "frame-1" } } } } } });
            } else if (method == "Page.createIsolatedWorld") {
                const int ctx = 10 + create_world_count.fetch_add(1, std::memory_order_acq_rel);
                reply(id, { { "executionContextId", ctx } });
            } else {
                reply(id, json::object());
            }

            cv.notify_all();
            return true;
        });
    }

    void reply(int id, const json& result)
    {
        client->handle_message(json{ { "id", id }, { "result", result } }.dump());
    }

    void reply_error(int id, int code, const std::string& message)
    {
        client->handle_message(json{ { "id", id }, { "error", { { "code", code }, { "message", message } } } }.dump());
    }

    bool wait_until(std::function<bool()> pred, std::chrono::milliseconds timeout = 5s)
    {
        std::unique_lock<std::mutex> lock(mtx);
        return cv.wait_for(lock, timeout, [&]() { return pred(); });
    }
};

std::function<void(std::shared_ptr<socket_utils::socket_t>)> g_connect_hook;
} // namespace

/* --- minimal link stubs for non-CDP subsystems referenced by plugin_loader.cc --- */

void socket_utils::connect_socket(std::shared_ptr<socket_t> socket_props)
{
    if (g_connect_hook) {
        g_connect_hook(std::move(socket_props));
#if defined(_WIN32) || defined(__linux__)
        std::lock_guard<std::mutex> lock(g_cdp_pipe_mutex);
        pipe_generation = g_cdp_pipe_generation;
#endif
    }
}

plugin_manager::plugin_manager() = default;
int plugin_manager::init() { return 0; }
std::vector<plugin_manager::plugin_t> plugin_manager::get_all_plugins()
{
    plugin_t p;
    p.plugin_name = "test-plugin";
    p.plugin_base_dir = "/plugins/test-plugin";
    p.plugin_frontend_dir = "/plugins/test-plugin/frontend.js";
    p.plugin_webkit_path = "test-plugin/webkit.js";
    return { p };
}
std::vector<plugin_manager::plugin_t> plugin_manager::get_enabled_backends() { return {}; }
std::vector<plugin_manager::plugin_t> plugin_manager::get_enabled_plugins() { return get_all_plugins(); }
std::vector<std::string> plugin_manager::get_enabled_plugin_names() { return { "test-plugin" }; }
void plugin_manager::sort_by_dependencies(std::vector<plugin_t>&) {}
void plugin_manager::remove_unrunnable(std::vector<plugin_t>&) {}
std::vector<std::string> plugin_manager::get_unmet_requirements(const std::string&) { return {}; }
std::vector<std::string> plugin_manager::get_enabled_dependents(const std::string&) { return {}; }
bool plugin_manager::is_enabled(std::string) { return true; }
bool plugin_manager::set_plugin_enabled(std::string, bool) { return true; }

network_hook_ctl::network_hook_ctl(std::shared_ptr<plugin_manager> pm) : m_plugin_manager(std::move(pm)) {}
network_hook_ctl::~network_hook_ctl() = default;
void network_hook_ctl::set_cdp_client(std::shared_ptr<cdp_client> cdp) { m_cdp = std::move(cdp); }
void network_hook_ctl::init() {}
void network_hook_ctl::register_virtual_resource(const std::string&, std::function<std::string()>) {}
void network_hook_ctl::unregister_virtual_resource(const std::string&) {}
std::string get_cdp_isolated_ctx_script() { return "/* isolated ctx */"; }

ffi_binder::ffi_binder(std::shared_ptr<cdp_client> client, std::shared_ptr<plugin_manager> pm, std::shared_ptr<ipc_main> ipc)
    : m_client(std::move(client)), m_plugin_manager(std::move(pm)), m_ipc_main(std::move(ipc))
{
    const int n = g_tracker.ffi_created.fetch_add(1, std::memory_order_acq_rel) + 1;
    g_tracker.ffi_live.fetch_add(1, std::memory_order_acq_rel);
    g_tracker.latest_ffi.store(this, std::memory_order_release);
    g_tracker.record("ffi_create_" + std::to_string(n));
}
ffi_binder::~ffi_binder()
{
    g_tracker.ffi_live.fetch_sub(1, std::memory_order_acq_rel);
    g_tracker.record("ffi_destroy");
}
void ffi_binder::init() {}
void ffi_binder::register_isolated_ctx(const std::string&, int, const std::string&)
{
    g_tracker.isolated_ctx_registered.fetch_add(1, std::memory_order_acq_rel);
    if (g_tracker.latest_ffi.load(std::memory_order_acquire) == this) {
        g_tracker.isolated_ctx_on_latest_ffi.fetch_add(1, std::memory_order_acq_rel);
    }
}

webkit_world_mgr::webkit_world_mgr(std::shared_ptr<cdp_client> client, std::shared_ptr<plugin_manager> pm, std::shared_ptr<network_hook_ctl> nhc,
                                   std::shared_ptr<plugin_webkit_store> pws)
    : m_client(std::move(client)), m_plugin_manager(std::move(pm)), m_network_hook_ctl(std::move(nhc)), m_plugin_webkit_store(std::move(pws))
{
    const int n = g_tracker.world_created.fetch_add(1, std::memory_order_acq_rel) + 1;
    g_tracker.world_live.fetch_add(1, std::memory_order_acq_rel);
    g_tracker.record("world_create_" + std::to_string(n));
}
webkit_world_mgr::~webkit_world_mgr()
{
    g_tracker.world_live.fetch_sub(1, std::memory_order_acq_rel);
    g_tracker.record("world_destroy");
}

ipc_main::javascript_evaluation_result ipc_main::evaluate_javascript_expression(std::string, bool)
{
    return javascript_evaluation_result({ json::object(), true }, true);
}
ordered_json ipc_main::process_message(json) { return ordered_json::object(); }

millennium_updater::millennium_updater() = default;
millennium_updater::~millennium_updater() = default;
void millennium_updater::set_ipc_main(std::shared_ptr<ipc_main> ipc) { m_ipc_main = std::move(ipc); }

namespace platform
{
class file_watcher
{
};
} // namespace platform

head::millennium_backend::millennium_backend(std::shared_ptr<network_hook_ctl> nhc, std::shared_ptr<plugin_manager> pm, std::shared_ptr<millennium_updater> mu)
    : m_plugin_manager(std::move(pm)), m_millennium_updater(std::move(mu)), m_network_hook_ctl(std::move(nhc))
{
}
head::millennium_backend::~millennium_backend() = default;
void head::millennium_backend::init() {}
void head::millennium_backend::set_ipc_main(std::shared_ptr<ipc_main> ipc) { m_ipc_main = std::move(ipc); }
std::weak_ptr<head::theme_webkit_mgr> head::millennium_backend::get_theme_webkit_mgr() { return {}; }
unsigned long long head::theme_webkit_mgr::add_browser_hook(const std::string&, const std::string&, network_hook_ctl::TagTypes) { return 0; }
bool head::theme_webkit_mgr::remove_browser_hook(unsigned long long) { return false; }

PluginProcess::~PluginProcess() = default;

backend_manager::backend_manager(std::shared_ptr<plugin_manager> pm, std::shared_ptr<backend_event_dispatcher> ed)
    : m_plugin_manager(std::move(pm)), m_backend_event_dispatcher(std::move(ed))
{
}
backend_manager::~backend_manager() = default;
void backend_manager::shutdown() {}
bool backend_manager::spawn_plugin(plugin_manager::plugin_t&) { return true; }
bool backend_manager::destroy_plugin(const std::string&, bool) { return true; }
bool backend_manager::is_any_backend_running(std::string) { return false; }
void backend_manager::set_child_request_handler(PluginProcess::request_handler h) { m_child_request_handler = std::move(h); }

void backend_event_dispatcher::on_all_backends_ready(event_cb callback)
{
    /* Backends are already ready in this test harness. */
    if (callback) callback();
}
void backend_event_dispatcher::backend_loaded_event_hdlr(plugin_t) {}

void backend_initializer::compat_restore_shared_js_context() {}

namespace platform
{
void wait_for_backend_load() {}
std::filesystem::path get_steam_path() { return "/steam"; }
std::filesystem::path get_install_path() { return "/millennium"; }
std::string get_millennium_preload_path() { return "preload.js"; }
std::string environment::get(std::string) { return "/plugins"; }
} // namespace platform

const std::string GetScrambledApiPathToken() { return "token"; }
std::string star_read_javascript(const std::filesystem::path&, star_js_section) { return {}; }
namespace semver
{
int cmp(const std::string&, const std::string&) { return 0; }
}
namespace plugin_config
{
result get(const std::string&, const std::string&) { return { false, nullptr }; }
result get_all(const std::string&) { return { false, nullptr }; }
result set(const notify_targets&, origin, const std::string&, const std::string&, const nlohmann::json&) { return { false, nullptr }; }
result del(const notify_targets&, origin, const std::string&, const std::string&) { return { false, nullptr }; }
} // namespace plugin_config
void patch_registry_set(const std::string&, std::vector<PatchEntry>) {}

namespace
{
struct reconnect_run_result
{
    std::shared_ptr<mock_browser> first;
    std::shared_ptr<mock_browser> second;
    int first_exceptions = 0;
    int second_exceptions = 0;
};

reconnect_run_result run_two_connections()
{
    reconnect_run_result out;
    out.first = std::make_shared<mock_browser>("session-1", "script-1");
    out.second = std::make_shared<mock_browser>("session-2", "script-2");

    auto pm = std::make_shared<plugin_manager>();
    auto updater = std::make_shared<millennium_updater>();
    auto loader = std::make_shared<plugin_loader>(pm, updater);

    g_connect_hook = [&](std::shared_ptr<socket_utils::socket_t> props)
    {
        /* 1. Initial steamwebhelper connection. */
        props->on_connect(out.first->client);
        require(out.first->wait_until([&] { return out.first->create_world_count.load() >= 1; }),
                "Initial connection did not complete frontend injection");
        require(out.first->reload_count.load() == 1, "Initial connection should trigger Page.reload once");

        out.first->client->handle_message(json{
            { "method", "Runtime.exceptionThrown" },
            { "params", { { "exceptionDetails", { { "text", "first-boom" }, { "url", "https://steamloopback.host/plugins/test-plugin/a.js" } } } } }
        }.dump());

        const auto deadline1 = std::chrono::steady_clock::now() + 2s;
        while (std::chrono::steady_clock::now() < deadline1) {
            if (!mep::exception_capture::instance().get_recent("test-plugin").empty()) break;
            std::this_thread::sleep_for(10ms);
        }
        out.first_exceptions = static_cast<int>(mep::exception_capture::instance().get_recent("test-plugin").size());

        /* Simulate steamwebhelper crash / pipe replacement (connector shuts down previous cdp_client). */
        out.first->client->shutdown();

        /* 2. Restarted steamwebhelper connection on a new CDP pipe. */
        props->on_connect(out.second->client);
        require(out.second->wait_until([&] { return out.second->create_world_count.load() >= 1; }),
                "Reconnected browser did not complete frontend injection");

        out.second->client->handle_message(json{
            { "method", "Runtime.exceptionThrown" },
            { "params", { { "exceptionDetails", { { "text", "second-boom" }, { "url", "https://steamloopback.host/plugins/test-plugin/b.js" } } } } }
        }.dump());

        const auto deadline2 = std::chrono::steady_clock::now() + 500ms;
        while (std::chrono::steady_clock::now() < deadline2) {
            if (static_cast<int>(mep::exception_capture::instance().get_recent("test-plugin").size()) > out.first_exceptions) break;
            std::this_thread::sleep_for(10ms);
        }
        out.second_exceptions = static_cast<int>(mep::exception_capture::instance().get_recent("test-plugin").size()) - out.first_exceptions;

        out.second->client->shutdown();
        millennium_lifecycle::get().terminate.notify();
    };

    loader->start_plugin_frontends();
    loader->shutdown();
    return out;
}

/** The loader must reconnect only once there is a new pipe, and stop waiting for one when Steam exits. */
void run_new_pipe()
{
#if defined(_WIN32) || defined(__linux__)
    const auto start_web_helper = []
    {
        {
            std::lock_guard<std::mutex> lock(g_cdp_pipe_mutex);
            g_cdp_pipe_generation++;
        }
        g_cdp_pipe_cv.notify_all();
    };

    std::atomic<int> connections{ 0 };
    g_connect_hook = [&](std::shared_ptr<socket_utils::socket_t>)
    {
        /* On the first start, the web helper is launched after the loader began to connect. */
        if (connections.fetch_add(1) == 0) start_web_helper();
    };

    auto loader = std::make_shared<plugin_loader>(std::make_shared<plugin_manager>(), std::make_shared<millennium_updater>());
    std::atomic<bool> stopped{ false };
    std::thread frontends([&]
    {
        loader->start_plugin_frontends();
        stopped = true;
    });

    std::this_thread::sleep_for(300ms);
    const int before_restart = connections.load();
    start_web_helper();
    std::this_thread::sleep_for(300ms);
    const int after_restart = connections.load();

    millennium_lifecycle::get().terminate.notify();
    std::this_thread::sleep_for(1s);
    if (!stopped) {
        std::cerr << "FAIL [new-pipe]: Loader kept waiting for a new pipe after terminate" << std::endl;
        std::_Exit(1);
    }
    frontends.join();
    loader->shutdown();

    require(before_restart == 1, "Loader reconnected to the old pipe");
    require(after_restart == 2, "Loader did not reconnect to the new pipe");
#endif
}
} // namespace

int main(int argc, char** argv)
{
    if (argc != 2) {
        std::cerr << "usage: millennium_cdp_reconnect_test <reload|stale-script|lifecycle|exception-capture|new-pipe>\n";
        return 2;
    }

    const std::string mode = argv[1];
    try {
        if (mode == "new-pipe") {
            run_new_pipe();
            return 0;
        }

        const auto res = run_two_connections();

        if (mode == "reload") {
            require(res.second->add_script_count.load() == 1, "Reconnected browser did not register bootstrap script");
            require(res.second->reload_count.load() == 1,
                    "Reconnected browser skipped Page.reload (m_skip_next_inject_reload stayed stale)");
        } else if (mode == "stale-script") {
            require(!res.second->saw_stale_remove.load(),
                    "Reconnected browser attempted Page.removeScriptToEvaluateOnNewDocument with stale script id");
            require(res.second->remove_script_count.load() == 0,
                    "Reconnected browser should not remove a script id from the previous browser");
        } else if (mode == "lifecycle") {
            /* Wait briefly for world_mgr task on second connection if still finishing */
            const auto deadline = std::chrono::steady_clock::now() + 2s;
            while (std::chrono::steady_clock::now() < deadline && g_tracker.world_created.load() < 2) {
                std::this_thread::sleep_for(10ms);
            }
            std::lock_guard<std::mutex> lock(g_tracker.mtx);
            auto index_of = [&](const std::string& ev) -> int
            {
                for (size_t i = 0; i < g_tracker.events.size(); ++i) {
                    if (g_tracker.events[i] == ev) return static_cast<int>(i);
                }
                return -1;
            };
            const int ffi_destroy = index_of("ffi_destroy");
            const int ffi_create_2 = index_of("ffi_create_2");
            const int world_destroy = index_of("world_destroy");
            const int world_create_2 = index_of("world_create_2");
            require(ffi_destroy >= 0 && ffi_create_2 >= 0 && ffi_destroy < ffi_create_2,
                    "Previous ffi_binder was not torn down before creating the reconnected ffi_binder");
            require(world_destroy >= 0 && world_create_2 >= 0 && world_destroy < world_create_2,
                    "Previous webkit_world_mgr was not torn down before creating the reconnected webkit_world_mgr");
            require(g_tracker.isolated_ctx_registered.load() == 2 && g_tracker.isolated_ctx_on_latest_ffi.load() == 2,
                    "Isolated CDP world registration missed or targeted a stale ffi_binder");
        } else if (mode == "exception-capture") {
            require(res.first_exceptions == 1, "Initial connection did not capture Runtime.exceptionThrown");
            require(res.second_exceptions == 1, "Reconnected browser did not capture Runtime.exceptionThrown");
        } else {
            std::cerr << "unknown mode: " << mode << "\n";
            return 2;
        }
    } catch (const std::exception& e) {
        std::cerr << "FAIL [" << mode << "]: " << e.what() << "\n";
        return 1;
    }

    return 0;
}
