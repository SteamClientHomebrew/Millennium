#include "millennium/ffi_access.h"
#include "millennium/ipc_method.h"

#include <catch2/catch_test_macros.hpp>

using ffi_access::caller;
using nlohmann::json;

namespace
{
json context(const std::string& origin, const std::string& name = "", const std::string& type = "default")
{
    return {
        { "id",      1                      },
        { "origin",  origin                 },
        { "name",    name                   },
        { "auxData", { { "type", type } } }
    };
}

json message(int id, const std::string& plugin, const json& method)
{
    return {
        { "id",   id                                                 },
        { "data", { { "pluginName", plugin }, { "methodName", method } } }
    };
}

bool web_allows(const json& payload)
{
    return ffi_access::allows_message(caller::web, payload, [] { return std::vector<std::string>{ "steam-share", "core" }; });
}
} // namespace

TEST_CASE("callers are told apart by their origin", "[ffi_access]")
{
    CHECK(ffi_access::classify(context("https://steamloopback.host")) == caller::client);
    CHECK(ffi_access::classify(context("https://store.steampowered.com")) == caller::web);
    CHECK(ffi_access::classify(context("https://steamcommunity.com")) == caller::web);

    CHECK(ffi_access::classify(nullptr) == caller::none);
    CHECK(ffi_access::classify(json::object()) == caller::none);
    for (const char* origin : { "", "null", "://", "https://evil.test", "http://store.steampowered.com", "http://steamloopback.host", "https://steamloopback.host.evil.test",
                                "https://evilsteampowered.com", "chrome-extension://abcdef" }) {
        CAPTURE(origin);
        CHECK(ffi_access::classify(context(origin)) == caller::none);
    }
}

TEST_CASE("only Millennium's own isolated worlds are trusted on other websites", "[ffi_access]")
{
    const std::string world = ffi_access::world_name("extendium");
    CHECK(ffi_access::classify(context("https://steamdb.test", world, "isolated")) == caller::web);
    CHECK(ffi_access::classify(context("https://steamdb.test", world, "default")) == caller::none);
    CHECK(ffi_access::classify(context("https://steamdb.test", "millennium-webkit-extendium", "isolated")) == caller::none);
}

TEST_CASE("checkout is treated like a website outside of Steam", "[ffi_access]")
{
    const std::string world = ffi_access::world_name("checkout");
    CHECK(ffi_access::classify(context("https://checkout.steampowered.com")) == caller::none);
    CHECK(ffi_access::classify(context("https://checkout.steampowered.com", world, "isolated")) == caller::web);
    CHECK(ffi_access::classify(context("http://checkout.steampowered.com", world, "isolated")) == caller::none);
}

TEST_CASE("web callers can reach plugins but not Millennium's own API", "[ffi_access]")
{
    CHECK(web_allows(message(ipc_method::CALL_SERVER_METHOD, "extendium", "GetExtendiumInfo")));
    CHECK(web_allows(message(ipc_method::CALL_SERVER_METHOD, "core", "Core_GetSystemColors")));
    CHECK(web_allows(message(ipc_method::CALL_SERVER_METHOD, "core", "Core_LoadQuickCss")));
    CHECK(web_allows(message(ipc_method::CALL_SERVER_METHOD, "core", "Core_GetBackendConfig")));
    CHECK(web_allows(message(ipc_method::FRONT_END_LOADED, "extendium", nullptr)));
    CHECK(web_allows(message(ipc_method::PLUGIN_CONFIG, "steam-share", 0)));
    CHECK(web_allows(message(ipc_method::CALL_FRONTEND_METHOD, "steam-share", "steamShare.getFriends")));

    CHECK_FALSE(web_allows(message(ipc_method::CALL_SERVER_METHOD, "core", "Core_InstallPlugin")));
    CHECK_FALSE(web_allows(message(ipc_method::CALL_SERVER_METHOD, "core", "Core_SetBackendConfig")));
    CHECK_FALSE(web_allows(message(ipc_method::CALL_SERVER_METHOD, "core", nullptr)));
    CHECK_FALSE(web_allows(message(ipc_method::PLUGIN_CONFIG, "core", 1)));
    CHECK_FALSE(web_allows(message(ipc_method::PLUGIN_CONFIG, "enabledPlugins", 1)));
    CHECK_FALSE(web_allows(message(99, "steam-share", "x")));
    CHECK_FALSE(web_allows(nullptr));
    CHECK_FALSE(web_allows({ { "id", 0 } }));
}

TEST_CASE("a frontend method from the web can't carry script", "[ffi_access]")
{
    for (const char* method : { "x;alert(1)//", "a()", "a['b']", "", "a.", "a b", "constructor.constructor", "a.__proto__.b", "a\n" }) {
        CAPTURE(method);
        CHECK_FALSE(web_allows(message(ipc_method::CALL_FRONTEND_METHOD, "steam-share", method)));
    }
    CHECK_FALSE(web_allows(message(ipc_method::CALL_FRONTEND_METHOD, "core", "InstallerMessageEmitter")));
    CHECK_FALSE(web_allows(message(ipc_method::CALL_FRONTEND_METHOD, "x'];alert(1)//", "a")));
}

TEST_CASE("web callers only see the theme part of the config", "[ffi_access]")
{
    const json call = message(ipc_method::CALL_SERVER_METHOD, "core", "Core_GetBackendConfig");
    const nlohmann::ordered_json full = {
        { "success",    true                                                                             },
        { "returnJson", { { "themes", { { "activeTheme", "Graphite" } } }, { "network", { { "proxy", "x" } } } } }
    };

    auto response = full;
    ffi_access::redact_response(caller::web, call, response);
    CHECK(response["returnJson"] == nlohmann::ordered_json{ { "themes", { { "activeTheme", "Graphite" } } } });

    response = full;
    ffi_access::redact_response(caller::client, call, response);
    CHECK(response == full);
}
