#include "millennium/ffi_access.h"
#include "millennium/ipc_method.h"
#include "millennium/encoding.h"
#include "millennium/target_url.h"

#include <algorithm>
#include <regex>
#include <string_view>

namespace
{
constexpr std::string_view core_plugin = "core";
constexpr std::string_view backend_config_method = "Core_GetBackendConfig";

constexpr std::string_view web_core_methods[] = { "Core_GetSystemColors", "Core_LoadQuickCss", backend_config_method };

const std::string& world_prefix()
{
    static const std::string prefix = "millennium-webkit-" + GenerateUUID() + "-";
    return prefix;
}

std::string string_field(const nlohmann::json& object, const char* key)
{
    if (!object.is_object()) return {};
    const auto it = object.find(key);
    return it != object.end() && it->is_string() ? it->get<std::string>() : std::string{};
}

bool is_property_path(const std::string& path)
{
    static const std::regex pattern(R"([A-Za-z_$][\w$]*(\.[A-Za-z_$][\w$]*)*)");
    static const std::regex reflective(R"((^|\.)(constructor|prototype|__proto__)(\.|$))");
    return path.size() <= 256 && std::regex_match(path, pattern) && !std::regex_search(path, reflective);
}
} // namespace

ffi_access::caller ffi_access::classify(const nlohmann::json& context)
{
    const target_url origin(string_field(context, "origin"));
    if (!origin.is_valid()) return caller::none;

    if (origin.is_steam_owned() && origin.scheme() != "https") return caller::none;

    if (origin.is_steam_owned() && origin.is_safe_for_js()) {
        return origin.host() == k_steam_loopback ? caller::client : caller::web;
    }

    const auto aux = context.find("auxData");
    const bool is_isolated = aux != context.end() && string_field(*aux, "type") == "isolated";
    return is_isolated && string_field(context, "name").starts_with(world_prefix()) ? caller::web : caller::none;
}

std::string ffi_access::world_name(const std::string& plugin_name)
{
    return world_prefix() + plugin_name;
}

bool ffi_access::allows_message(caller who, const nlohmann::json& payload, const std::function<std::vector<std::string>()>& enabled_plugins)
{
    if (who == caller::client) return true;
    if (who == caller::none || !payload.is_object()) return false;

    const auto id = payload.find("id");
    const auto data = payload.find("data");
    if (id == payload.end() || !id->is_number_integer() || data == payload.end()) return false;

    const std::string plugin = string_field(*data, "pluginName");
    const std::string method = string_field(*data, "methodName");
    const auto is_enabled = [&]
    {
        const auto names = enabled_plugins();
        return plugin != core_plugin && std::find(names.begin(), names.end(), plugin) != names.end();
    };

    switch (id->get<int>()) {
        case ipc_method::CALL_SERVER_METHOD:
            return plugin != core_plugin || std::find(std::begin(web_core_methods), std::end(web_core_methods), method) != std::end(web_core_methods);
        case ipc_method::FRONT_END_LOADED:
            return true;
        case ipc_method::CALL_FRONTEND_METHOD:
            return is_property_path(method) && is_enabled();
        case ipc_method::PLUGIN_CONFIG:
            return is_enabled();
        default:
            return false;
    }
}

void ffi_access::redact_response(caller who, const nlohmann::json& payload, nlohmann::ordered_json& response)
{
    if (who == caller::client) return;

    const auto data = payload.find("data");
    if (data == payload.end() || string_field(*data, "pluginName") != core_plugin || string_field(*data, "methodName") != backend_config_method) return;

    const auto result = response.find("returnJson");
    if (result == response.end() || !result->is_object()) return;

    nlohmann::ordered_json visible = nlohmann::ordered_json::object();
    if (const auto themes = result->find("themes"); themes != result->end()) visible["themes"] = *themes;
    *result = std::move(visible);
}
