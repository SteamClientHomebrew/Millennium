#pragma once
#include <nlohmann/json.hpp>
#include <functional>
#include <string>
#include <vector>

namespace ffi_access
{
enum class caller
{
    none,
    web,
    client
};

caller classify(const nlohmann::json& context);

std::string world_name(const std::string& plugin_name);

bool allows_message(caller who, const nlohmann::json& payload, const std::function<std::vector<std::string>()>& enabled_plugins);

void redact_response(caller who, const nlohmann::json& payload, nlohmann::ordered_json& response);
} // namespace ffi_access
