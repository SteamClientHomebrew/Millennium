#include "millennium/cdp_api.h"
#include "millennium/ffi_access.h"
#include "millennium/ffi_binder.h"
#include "millennium/plugin_webkit_store.h"
#include "mep/console_capture.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <atomic>
#include <barrier>
#include <set>
#include <thread>

using ffi_access::caller;
using namespace std::chrono_literals;

/** the parts of the backend the binder reaches into */
static std::atomic<int> g_backend_calls{ 0 };

plugin_manager::plugin_manager() = default;
std::vector<std::string> plugin_manager::get_enabled_plugin_names() { return { "steam-try" }; }

ordered_json ipc_main::process_message(json)
{
    ++g_backend_calls;
    return { { "success", true }, { "returnJson", "ok" } };
}

mep::console_capture& mep::console_capture::instance()
{
    static console_capture capture;
    return capture;
}
void mep::console_capture::push_direct(const std::string&, const std::string&, const std::string&, const std::string&, const std::string&, int) {}

namespace
{
constexpr const char* store = "https://store.steampowered.com";
constexpr const char* session = "page";

struct browser
{
    std::mutex mutex;
    std::vector<json> sent;
    std::atomic<bool> answers_evaluate{ true };
    std::shared_ptr<cdp_client> client;
    std::shared_ptr<ffi_binder> binder;

    explicit browser(bool with_binder = true)
    {
        g_backend_calls = 0;
        client = std::make_shared<cdp_client>([this](const std::string& payload)
        {
            json message = json::parse(payload);
            {
                std::lock_guard<std::mutex> lock(mutex);
                sent.push_back(message);
            }
            if (message["method"] != "Runtime.evaluate" || answers_evaluate) client->handle_message(json{ { "id", message["id"] }, { "result", json::object() } }.dump());
            return true;
        });
        if (!with_binder) return;
        auto plugins = std::make_shared<plugin_manager>();
        binder = std::make_shared<ffi_binder>(client, plugins, std::make_shared<ipc_main>(nullptr, plugins, client, nullptr));
        binder->init();
    }
    ~browser() { client->shutdown(); }

    void event(const std::string& method, const json& params, const std::string& from = session)
    {
        client->handle_message(json{ { "method", method }, { "params", params }, { "sessionId", from } }.dump());
    }

    void created(int id, const std::string& type, const std::string& origin, const std::string& frame = "main", const std::string& name = "", const std::string& from = session)
    {
        event("Runtime.executionContextCreated",
              { { "context",
                  { { "id", id }, { "uniqueId", "u" + std::to_string(id) }, { "origin", origin }, { "name", name }, { "auxData", { { "type", type }, { "isDefault", type == "default" }, { "frameId", frame } } } } } },
              from);
    }
    void world(int id, const std::string& frame = "main", const std::string& from = session) { created(id, "isolated", "", frame, ffi_access::world_name("steam-try"), from); }
    void destroyed(int id) { event("Runtime.executionContextDestroyed", { { "executionContextId", id } }); }
    void called(int id, const json& payload, const std::string& name = ffi_constants::binding_name)
    {
        event("Runtime.bindingCalled", { { "name", name }, { "payload", payload.is_string() ? payload.get<std::string>() : payload.dump() }, { "executionContextId", id } });
    }

    /** wait until every event so far was tracked */
    void sync() { client->send_host("Browser.getVersion").get(); }

    /** wait until every callback so far has run: all four pool threads have to be free to get past the barrier */
    void drain()
    {
        auto barrier = std::make_shared<std::barrier<>>(5);
        const int token = client->on("Test.drain", [barrier](const json&) { barrier->arrive_and_wait(); });
        for (int i = 0; i < 4; ++i) event("Test.drain", json::object());
        barrier->arrive_and_wait();
        client->off(token);
    }

    std::string origin(int id, const std::string& from = session)
    {
        sync();
        const auto context = client->get_execution_context(from, id);
        return context ? context->at("origin").get<std::string>() : "<gone>";
    }
    caller who(int id)
    {
        sync();
        return ffi_access::classify(client->get_execution_context(session, id).value_or(json()));
    }

    std::multiset<std::string> bindings(int id)
    {
        drain();
        std::multiset<std::string> names;
        std::lock_guard<std::mutex> lock(mutex);
        for (const auto& message : sent) {
            if (message["method"] == "Runtime.addBinding" && message["params"]["executionContextId"] == id) names.insert(message["params"]["name"].get<std::string>());
        }
        return names;
    }
    std::vector<std::string> evaluated()
    {
        drain();
        std::vector<std::string> scripts;
        std::lock_guard<std::mutex> lock(mutex);
        for (const auto& message : sent) {
            if (message["method"] == "Runtime.evaluate") scripts.push_back(message["params"]["expression"].get<std::string>());
        }
        return scripts;
    }
};

const std::multiset<std::string> web_bindings = { ffi_constants::binding_name, ffi_constants::plugin_console_binding_name };

json plugin_call(int call_id)
{
    return { { "id", ipc_method::CALL_SERVER_METHOD }, { "call_id", call_id }, { "data", { { "pluginName", "steam-try" }, { "methodName", "get" } } } };
}
} // namespace

TEST_CASE("a world without an origin gets the one of its frame", "[webkit_origin]")
{
    browser b;
    std::promise<json> dispatched;
    b.client->on("Runtime.executionContextCreated", [&](const json& params) { if (params["context"]["id"] == 2) dispatched.set_value(params["context"]); });
    b.created(1, "default", store);
    b.world(2);

    CHECK(b.origin(2) == store);
    CHECK(b.who(2) == caller::web);
    CHECK(dispatched.get_future().get()["origin"] == store);
    CHECK(b.bindings(2) == web_bindings);

    b.called(2, plugin_call(7));
    const auto scripts = b.evaluated();
    REQUIRE(scripts.size() == 1);
    CHECK(scripts[0].find("__handleResponse(7, {\"success\":true") != std::string::npos);
    CHECK(g_backend_calls == 1);
}

TEST_CASE("inheriting keeps the origin policy intact", "[webkit_origin]")
{
    browser b(false);
    b.created(1, "default", "https://steamloopback.host", "client");
    b.world(2, "client");
    b.created(3, "default", "https://checkout.steampowered.com", "checkout");
    b.world(4, "checkout");
    b.created(5, "default", "http://store.steampowered.com", "plain");
    b.world(6, "plain");
    b.created(7, "default", "https://evil.test", "evil");
    b.created(8, "isolated", "", "evil", "millennium-webkit-steam-try");
    b.created(9, "default", "null", "opaque");
    b.world(10, "opaque");

    CHECK(b.who(2) == caller::client);
    CHECK(b.who(3) == caller::none);
    CHECK(b.who(4) == caller::web);
    CHECK(b.who(6) == caller::none);
    CHECK(b.who(8) == caller::none);
    CHECK(b.origin(10).empty());
    CHECK(b.who(10) == caller::none);
}

TEST_CASE("an origin never crosses frames or sessions", "[webkit_origin]")
{
    browser b;
    b.created(1, "default", store);
    b.world(2, "child");
    b.world(3, "main", "other-page");
    b.created(4, "isolated", "https://steamdb.test");

    CHECK(b.origin(2).empty());
    CHECK(b.origin(3, "other-page").empty());
    CHECK(b.origin(4) == "https://steamdb.test");
    CHECK(b.bindings(2).empty());
}

TEST_CASE("navigating away drops the previous origin", "[webkit_origin]")
{
    for (const char* next : { "http://store.steampowered.com", "", "null", "://" }) {
        CAPTURE(next);
        browser b;
        b.created(1, "default", store);
        b.world(2);
        REQUIRE(b.who(2) == caller::web);

        /** no destroyed event for the old document: the new default context alone has to be enough */
        b.created(3, "default", next);
        b.world(4);
        CHECK(b.who(2) == caller::none);
        CHECK(b.who(4) == caller::none);
        CHECK(b.bindings(4).empty());
    }
}

TEST_CASE("a frame's origin goes away with its default context", "[webkit_origin]")
{
    browser b(false);
    b.created(1, "default", store);

    SECTION("destroyed") { b.destroyed(1); }
    SECTION("cleared") { b.event("Runtime.executionContextsCleared", json::object()); }
    SECTION("detached") { b.event("Target.detachedFromTarget", { { "sessionId", session } }, "parent"); }

    b.world(2);
    CHECK(b.origin(1) == "<gone>");
    CHECK(b.origin(2).empty());
}

TEST_CASE("a late destroyed event leaves the new document alone", "[webkit_origin]")
{
    browser b(false);
    b.created(1, "default", store);
    b.created(2, "default", "https://steamcommunity.com");
    b.destroyed(1);
    b.world(3);
    CHECK(b.origin(3) == "https://steamcommunity.com");
}

TEST_CASE("a world that arrives before its frame's default context is bound later", "[webkit_origin]")
{
    browser b;
    b.world(1);
    b.world(2, "child");
    CHECK(b.bindings(1).empty());

    b.created(3, "default", store);
    CHECK(b.origin(1) == store);
    CHECK(b.bindings(1) == web_bindings);
    CHECK(b.bindings(2).empty());

    /** it was only pending once */
    b.created(4, "default", store);
    CHECK(b.bindings(1) == web_bindings);
}

TEST_CASE("a pending world is forgotten once it is gone", "[webkit_origin]")
{
    browser b;
    b.world(1);
    b.drain();
    SECTION("destroyed") { b.destroyed(1); }
    SECTION("cleared") { b.event("Runtime.executionContextsCleared", json::object()); }
    b.created(2, "default", store);
    CHECK(b.bindings(1).empty());
    CHECK(b.bindings(2) == web_bindings);
}

TEST_CASE("a pending world is bound exactly once however the callbacks are scheduled", "[webkit_origin]")
{
    browser b;
    constexpr int rounds = 300;
    for (int i = 0; i < rounds; ++i) {
        const std::string frame = "frame-" + std::to_string(i);
        b.world(2 * i + 1, frame);
        b.created(2 * i + 2, "default", store, frame);
    }
    b.drain();

    std::vector<int> installed(2 * rounds + 1);
    {
        std::lock_guard<std::mutex> lock(b.mutex);
        for (const auto& message : b.sent) {
            if (message["method"] == "Runtime.addBinding") ++installed[message["params"]["executionContextId"].get<int>()];
        }
    }
    CHECK(std::all_of(installed.begin() + 1, installed.end(), [](int count) { return count == 2; }));
}

TEST_CASE("a refused call is answered instead of left hanging", "[webkit_origin]")
{
    browser b;
    b.created(1, "default", "https://evil.test");
    b.called(1, plugin_call(5));

    const auto scripts = b.evaluated();
    REQUIRE(scripts.size() == 1);
    const std::string refusal = R"(__handleResponse(5, {"success":false,"returnJson":"\"FFI access denied\""}))";
    CHECK(scripts[0].find(refusal) != std::string::npos);
    CHECK(g_backend_calls == 0);
}

TEST_CASE("malformed refused calls are ignored", "[webkit_origin]")
{
    browser b;
    std::atomic<int> errors{ 0 };
    b.client->set_error_handler([&](const std::string&, const std::exception&) { ++errors; });
    b.created(1, "default", "https://evil.test");

    b.called(1, "not json");
    b.called(1, "[]");
    b.called(1, json::object());
    for (const json& id : { json("1"), json(-1), json(1.5), json(4294967296LL), json(nullptr) }) b.called(1, { { "call_id", id } });
    b.called(1, { { "call_id", 1 }, { "pad", std::string(65536, 'x') } });
    b.called(1, { { "call_id", 1 } }, ffi_constants::cdp_proxy_binding_name);
    b.event("Runtime.bindingCalled", { { "name", ffi_constants::binding_name }, { "payload", 1 }, { "executionContextId", 1 } });
    b.event("Runtime.bindingCalled", { { "name", ffi_constants::binding_name }, { "payload", "{\"call_id\":1}" }, { "executionContextId", "1" } });

    CHECK(b.evaluated().empty());
    CHECK(errors == 0);
    b.client->set_error_handler({});
}

TEST_CASE("a page that never answers can't block the callback threads", "[webkit_origin]")
{
    browser b;
    b.answers_evaluate = false;
    b.created(1, "default", "https://evil.test");
    for (int i = 0; i < 16; ++i) b.called(1, plugin_call(i));

    /** would take the 30s request timeout if refusals waited for the page */
    const auto start = std::chrono::steady_clock::now();
    CHECK(b.evaluated().size() == 16);
    CHECK(std::chrono::steady_clock::now() - start < 10s);
}

TEST_CASE("replacing the webkit store is atomic for readers", "[webkit_store]")
{
    plugin_webkit_store webkit(nullptr);
    const std::vector<plugin_webkit_store::item> items = { { "a", "a.js" }, { "b", "b.js" } };
    webkit.replace_all(items);

    std::atomic<bool> done{ false };
    std::thread writer([&]
    {
        for (int i = 0; i < 5000; ++i) webkit.replace_all(items);
        done = true;
    });
    bool complete = true;
    do {
        complete &= webkit.get() == items;
    } while (!done);
    writer.join();
    CHECK(complete);

    webkit.replace_all({});
    CHECK(webkit.get().empty());
}
