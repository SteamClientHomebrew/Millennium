#ifndef GIT_COMMIT_HASH
#define GIT_COMMIT_HASH "test"
#endif

#include <catch2/catch_test_macros.hpp>
#include "millennium/cdp_api.h"
#include "millennium/encoding.h"
#include "millennium/http_hooks.h"
#include "millennium/plugin_manager.h"
#include "millennium/plugin_webkit_store.h"
#include "millennium/plugin_webkit_world_mgr.h"

#include <atomic>
#include <condition_variable>
#include <mutex>
#include <regex>
#include <string>
#include <vector>

using namespace std::chrono_literals;

namespace
{
struct mock_cdp_env
{
    std::mutex mtx;
    std::condition_variable cv;
    std::vector<json> sent;
    std::shared_ptr<cdp_client> client;

    explicit mock_cdp_env(std::function<void(const json&, cdp_client&)> auto_reply = nullptr)
    {
        client = std::make_shared<cdp_client>([this, auto_reply](const std::string& payload)
        {
            json msg = json::parse(payload);
            {
                std::lock_guard<std::mutex> lock(mtx);
                sent.push_back(msg);
            }
            cv.notify_all();
            if (auto_reply) auto_reply(msg, *client);
            return true;
        });
    }

    ~mock_cdp_env() { client->shutdown(); }

    bool wait_until(std::function<bool(const std::vector<json>&)> predicate, std::chrono::milliseconds timeout = 2s)
    {
        std::unique_lock<std::mutex> lock(mtx);
        return cv.wait_for(lock, timeout, [&]() { return predicate(sent); });
    }
};

struct cdp_shutdown_guard
{
    std::shared_ptr<cdp_client> cdp;
    ~cdp_shutdown_guard() { cdp->shutdown(); }
};
} // namespace

TEST_CASE("network_hook_ctl routes session-scoped Fetch commands and handles errors safely", "[cdp][fetch]")
{
    std::atomic<bool> fail_body_read{ false };
    mock_cdp_env env([&](const json& msg, cdp_client& cdp)
    {
        const std::string method = msg.value("method", "");
        const int id = msg.value("id", 0);
        if (method == "Fetch.enable") {
            cdp.handle_message(json{ { "id", id }, { "result", json::object() } }.dump());
        } else if (method == "Fetch.getResponseBody") {
            if (fail_body_read.load()) {
                cdp.handle_message(json{ { "id", id }, { "error", { { "code", -32000 }, { "message", "body unavailable" } } } }.dump());
            } else {
                cdp.handle_message(json{
                    { "id", id },
                    { "result", { { "body", "<html><head><title>Steam</title></head><body>ok</body></html>" }, { "base64Encoded", false } } }
                }.dump());
            }
        }
    });

    network_hook_ctl hooks(nullptr);
    cdp_shutdown_guard shutdown_before_hooks{ env.client };
    hooks.set_cdp_client(env.client);
    hooks.register_virtual_resource("https://millennium.ftp/test-token/millennium.js", []() { return "export default {};"; });
    hooks.add_hook({ "Steam-Enhanced/core/core.js", std::regex("https://(store|checkout)\\.steampowered\\.com/.*"), network_hook_ctl::JAVASCRIPT });
    hooks.add_hook({ "Steam-Enhanced/web/checkout/page.css", std::regex("https://checkout\\.steampowered\\.com/.*"), network_hook_ctl::STYLESHEET });
    hooks.init();

    REQUIRE(env.wait_until([](const std::vector<json>& msgs)
    {
        for (const auto& msg : msgs) {
            if (msg.value("method", "") == "Fetch.enable" && !msg.contains("sessionId")) return true;
        }
        return false;
    }));

    // 1. Overlapping requestIds across two simultaneous sessions route back to their own sessions
    hooks.enable_for_session("sess-store");
    hooks.enable_for_session("sess-community");

    for (const char* sid : { "sess-store", "sess-community" }) {
        env.client->handle_message(json{
            { "method", "Fetch.requestPaused" },
            { "sessionId", sid },
            { "params", { { "requestId", "shared-req-1" }, { "request", { { "url", "https://millennium.ftp/test-token/millennium.js" } } }, { "resourceType", "Script" } } }
        }.dump());
    }

    REQUIRE(env.wait_until([](const std::vector<json>& msgs)
    {
        bool store_ok = false, community_ok = false;
        for (const auto& msg : msgs) {
            if (msg.value("method", "") != "Fetch.fulfillRequest" || msg["params"].value("requestId", "") != "shared-req-1") continue;
            if (msg.value("sessionId", "") == "sess-store") store_ok = true;
            if (msg.value("sessionId", "") == "sess-community") community_ok = true;
        }
        return store_ok && community_ok;
    }));

    // 2. Checkout document injects CSS only (never JS) on the originating session
    env.client->handle_message(json{
        { "method", "Fetch.requestPaused" },
        { "sessionId", "sess-store" },
        { "params", {
            { "requestId", "req-checkout" }, { "request", { { "url", "https://checkout.steampowered.com/cart/" } } },
            { "resourceType", "Document" }, { "responseStatusCode", 200 }, { "responseStatusText", "OK" }, { "responseHeaders", json::array() }
        } }
    }.dump());

    REQUIRE(env.wait_until([](const std::vector<json>& msgs)
    {
        for (const auto& msg : msgs) {
            if (msg.value("method", "") != "Fetch.fulfillRequest" || msg["params"].value("requestId", "") != "req-checkout") continue;
            const std::string decoded = Base64Decode(msg["params"].value("body", ""));
            return msg.value("sessionId", "") == "sess-store" &&
                   decoded.find("Steam-Enhanced/web/checkout/page.css") != std::string::npos &&
                   decoded.find("Steam-Enhanced/core/core.js") == std::string::npos;
        }
        return false;
    }));

    // 3. Body-read failure, network error, redirect, and browser-level (root) events resume cleanly
    fail_body_read.store(true);
    env.client->handle_message(json{
        { "method", "Fetch.requestPaused" }, { "sessionId", "sess-store" },
        { "params", { { "requestId", "req-body-err" }, { "request", { { "url", "https://store.steampowered.com/" } } }, { "resourceType", "Document" }, { "responseStatusCode", 200 }, { "responseStatusText", "OK" }, { "responseHeaders", json::array() } } }
    }.dump());
    env.client->handle_message(json{
        { "method", "Fetch.requestPaused" }, { "sessionId", "sess-store" },
        { "params", { { "requestId", "req-net-err" }, { "request", { { "url", "https://store.steampowered.com/" } } }, { "resourceType", "Document" }, { "responseErrorReason", "InternetDisconnected" } } }
    }.dump());
    env.client->handle_message(json{
        { "method", "Fetch.requestPaused" }, { "sessionId", "sess-store" },
        { "params", { { "requestId", "req-redir" }, { "request", { { "url", "https://store.steampowered.com/" } } }, { "resourceType", "Document" }, { "responseStatusCode", 302 }, { "responseStatusText", "Found" } } }
    }.dump());
    env.client->handle_message(json{
        { "method", "Fetch.requestPaused" },
        { "params", { { "requestId", "req-root-1" }, { "request", { { "url", "https://steamcommunity.com/" } } }, { "resourceType", "Document" }, { "responseStatusCode", 200 }, { "responseStatusText", "OK" }, { "responseHeaders", json::array() } } }
    }.dump());

    REQUIRE(env.wait_until([](const std::vector<json>& msgs)
    {
        bool body_ok = false, net_ok = false, redir_ok = false, root_ok = false;
        for (const auto& msg : msgs) {
            if (msg.value("method", "") != "Fetch.continueResponse") continue;
            const std::string rid = msg["params"].value("requestId", "");
            if (rid == "req-body-err" && msg.value("sessionId", "") == "sess-store") body_ok = true;
            if (rid == "req-net-err" && msg.value("sessionId", "") == "sess-store") net_ok = true;
            if (rid == "req-redir" && msg.value("sessionId", "") == "sess-store") redir_ok = true;
            if (rid == "req-root-1" && !msg.contains("sessionId")) root_ok = true;
        }
        return body_ok && net_ok && redir_ok && root_ok;
    }));
}

#ifdef __APPLE__
TEST_CASE("webkit_world_mgr manages macOS session Fetch across attach, retry, third-party, and checkout navigation", "[cdp][fetch][webkit]")
{
    std::atomic<int> attach_counter{ 0 };
    std::atomic<bool> fail_first_fetch_enable{ true };

    mock_cdp_env env([&](const json& msg, cdp_client& cdp)
    {
        const std::string method = msg.value("method", "");
        const std::string sid = msg.value("sessionId", "");
        const int id = msg.value("id", 0);
        if (method == "Target.attachToTarget") {
            const std::string new_sid = "sess-" + std::to_string(++attach_counter);
            cdp.handle_message(json{ { "id", id }, { "result", { { "sessionId", new_sid } } } }.dump());
        } else if (method == "Page.getFrameTree") {
            json frame = { { "id", "frame-" + sid } };
            if (sid == "sess-nested") frame["parentId"] = "frame-parent";
            cdp.handle_message(json{ { "id", id }, { "result", { { "frameTree", { { "frame", frame } } } } } }.dump());
        } else if (method == "Fetch.enable" && msg.contains("sessionId") && fail_first_fetch_enable.exchange(false)) {
            cdp.handle_message(json{ { "id", id }, { "error", { { "code", -32000 }, { "message", "Fetch enable failed" } } } }.dump());
        } else if (method == "Page.addScriptToEvaluateOnNewDocument") {
            cdp.handle_message(json{ { "id", id }, { "result", { { "identifier", "script-" + sid } } } }.dump());
        } else if (id > 0) {
            cdp.handle_message(json{ { "id", id }, { "result", json::object() } }.dump());
        }
    });

    auto pm = std::make_shared<plugin_manager>();
    auto hooks = std::make_shared<network_hook_ctl>(pm);
    hooks->set_cdp_client(env.client);
    hooks->add_hook({ "Theme/all.css", std::regex(".*"), network_hook_ctl::STYLESHEET });
    hooks->init();
    auto store = std::make_shared<plugin_webkit_store>(pm);

    webkit_world_mgr world_mgr(env.client, pm, hooks, store);
    cdp_shutdown_guard shutdown_before_mgr{ env.client };

    auto emit_target = [&](const char* method, const char* tid, const char* url)
    {
        env.client->handle_message(json{
            { "method", method },
            { "params", { { "targetInfo", { { "targetId", tid }, { "url", url }, { "canAccessOpener", false } } } } }
        }.dump());
    };

    // 1. Failed Fetch.enable detaches sess-1 without reloading; retry attaches sess-2 with getFrameTree -> Fetch.enable -> reload
    emit_target("Target.targetCreated", "target-store", "https://store.steampowered.com/");
    REQUIRE(env.wait_until([](const std::vector<json>& msgs)
    {
        for (const auto& msg : msgs) {
            if (msg.value("method", "") == "Target.detachFromTarget" && msg["params"].value("sessionId", "") == "sess-1") return true;
        }
        return false;
    }));
    {
        std::lock_guard<std::mutex> lock(env.mtx);
        for (const auto& msg : env.sent) REQUIRE_FALSE(msg.value("method", "") == "Page.reload");
    }

    emit_target("Target.targetInfoChanged", "target-store", "https://store.steampowered.com/");
    REQUIRE(env.wait_until([](const std::vector<json>& msgs)
    {
        int ft = -1, fe = -1, rl = -1;
        for (int i = 0; i < static_cast<int>(msgs.size()); ++i) {
            if (msgs[i].value("sessionId", "") != "sess-2") continue;
            if (msgs[i].value("method", "") == "Page.getFrameTree") ft = i;
            if (msgs[i].value("method", "") == "Fetch.enable") fe = i;
            if (msgs[i].value("method", "") == "Page.reload") rl = i;
        }
        return ft >= 0 && fe > ft && rl > fe;
    }));

    // 2. Navigating Steam -> checkout detaches sess-2 (atomically tearing down Fetch + scripts); returning reattaches sess-3
    emit_target("Target.targetInfoChanged", "target-store", "https://checkout.steampowered.com/cart/");
    REQUIRE(env.wait_until([](const std::vector<json>& msgs)
    {
        for (const auto& msg : msgs) {
            if (msg.value("method", "") == "Target.detachFromTarget" && msg["params"].value("sessionId", "") == "sess-2") return true;
        }
        return false;
    }));

    emit_target("Target.targetInfoChanged", "target-store", "https://store.steampowered.com/app/400");
    REQUIRE(env.wait_until([](const std::vector<json>& msgs)
    {
        int fe = -1, rl = -1;
        for (int i = 0; i < static_cast<int>(msgs.size()); ++i) {
            if (msgs[i].value("sessionId", "") != "sess-3") continue;
            if (msgs[i].value("method", "") == "Fetch.enable") fe = i;
            if (msgs[i].value("method", "") == "Page.reload") rl = i;
        }
        return fe >= 0 && rl > fe;
    }));

    // 3. Navigating Steam -> steamloopback.host detaches sess-3
    emit_target("Target.targetInfoChanged", "target-store", "https://steamloopback.host/index.html");
    REQUIRE(env.wait_until([](const std::vector<json>& msgs)
    {
        for (const auto& msg : msgs) {
            if (msg.value("method", "") == "Target.detachFromTarget" && msg["params"].value("sessionId", "") == "sess-3") return true;
        }
        return false;
    }));

    // 4. Third-party URL matched by '.*' must NOT receive Fetch.enable or Page.reload; navigating to Steam reattaches with Fetch.enable + reload
    emit_target("Target.targetCreated", "target-ext", "https://example.com/page");
    REQUIRE(env.wait_until([](const std::vector<json>& msgs)
    {
        for (const auto& msg : msgs) {
            if (msg.value("sessionId", "") == "sess-4" && msg.value("method", "") == "Runtime.evaluate") return true;
        }
        return false;
    }));
    {
        std::lock_guard<std::mutex> lock(env.mtx);
        for (const auto& msg : env.sent) {
            if (msg.value("sessionId", "") != "sess-4") continue;
            REQUIRE_FALSE(msg.value("method", "") == "Fetch.enable");
            REQUIRE_FALSE(msg.value("method", "") == "Page.reload");
        }
    }

    emit_target("Target.targetInfoChanged", "target-ext", "https://steamcommunity.com/");
    REQUIRE(env.wait_until([](const std::vector<json>& msgs)
    {
        bool detached_old = false;
        int fe = -1, rl = -1;
        for (int i = 0; i < static_cast<int>(msgs.size()); ++i) {
            if (msgs[i].value("method", "") == "Target.detachFromTarget" && msgs[i]["params"].value("sessionId", "") == "sess-4") detached_old = true;
            if (msgs[i].value("sessionId", "") != "sess-5") continue;
            if (msgs[i].value("method", "") == "Fetch.enable") fe = i;
            if (msgs[i].value("method", "") == "Page.reload") rl = i;
        }
        return detached_old && fe >= 0 && rl > fe;
    }));
}
#endif
