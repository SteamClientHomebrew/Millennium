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

#include "millennium/plugin_manager.h"
#include "millennium/filesystem.h"
#include "millennium/logger.h"
#include "millennium/config.h"
#include "millennium/environment.h"
#include "millennium/plugin_deps.h"
#include "millennium/semver.h"
#include "millennium/star_parser.h"
#include <format>
#ifdef _WIN32
#include <windows.h>
#endif

plugin_manager::plugin_manager()
{
}

nlohmann::json reset_enabled_plugins()
{
    CONFIG.set({ "plugins", "enabledPlugins" }, std::vector<std::string>{});
    return {};
}

/**
 * @brief Initialize and optionally fix the settings store.
 */
int plugin_manager::init()
{
    nlohmann::json enabledPlugins = CONFIG.get({ "plugins", "enabledPlugins" }, std::vector<std::string>{});

    if (!enabledPlugins.is_array()) {
        enabledPlugins = reset_enabled_plugins();
    }

    for (const auto& plugin : enabledPlugins) {
        if (!plugin.is_string()) {
            enabledPlugins = reset_enabled_plugins();
            break;
        }
    }
    return 0;
}

/**
 * @brief Toggle the status of a plugin.
 *
 * @param pluginName The name of the plugin.
 * @param enabled The status of the plugin.
 */
bool plugin_manager::set_plugin_enabled(std::string pluginName, bool enabled)
{
    logger.log("Opting to {} {}", enabled ? "enable" : "disable", pluginName);
    nlohmann::json enabledPluginsJson = CONFIG.get({ "plugins", "enabledPlugins" }, std::vector<std::string>{});

    std::vector<std::string> enabledPlugins;
    if (enabledPluginsJson.is_array()) {
        for (const auto& plugin : enabledPluginsJson) {
            if (plugin.is_string()) {
                enabledPlugins.push_back(plugin.get<std::string>());
            }
        }
    }

    if (enabled) {
        if (std::find(enabledPlugins.begin(), enabledPlugins.end(), pluginName) == enabledPlugins.end()) {
            enabledPlugins.push_back(pluginName);
        }
    } else {
        auto it = std::find(enabledPlugins.begin(), enabledPlugins.end(), pluginName);
        if (it != enabledPlugins.end()) {
            enabledPlugins.erase(it);
        }
    }

    CONFIG.set({ "plugins", "enabledPlugins" }, enabledPlugins);
    return true;
}

/**
 * @brief Check if a plugin is enabled.
 * @param plugin_name The name of the plugin.
 */
bool plugin_manager::is_enabled(std::string plugin_name)
{
    nlohmann::json enabledPluginsJson = CONFIG.get({ "plugins", "enabledPlugins" }, std::vector<std::string>{});

    if (!enabledPluginsJson.is_array()) {
        return false;
    }

    for (const auto& plugin : enabledPluginsJson) {
        if (plugin.is_string() && plugin.get<std::string>() == plugin_name) {
            return true;
        }
    }
    return false;
}

/**
 * @brief Lint the plugin data to ensure that it contains the required fields.
 *
 * @param json The JSON object to lint.
 * @param pluginName The name of the plugin.
 */
void plugin_manager::lint_plugin(nlohmann::json json, std::string pluginName)
{
    /** Find a total list of all plugin.json keys in `./plugin-schema.json` */
    const std::map<std::string, bool> pluginFields = {
        { "name",        true  },
        { "description", false },
        { "common_name", false },
    };

    for (const auto& field : pluginFields) {
        auto [property, required] = field;

        if (!json.contains(property)) {
            if (required) {
                throw std::runtime_error(std::format("plugin configuration must contain '{}'", property));
            } else {
                logger.warn("plugin '{}' doesn't contain a property field '{}' in '{}'", pluginName, property, plugin_manager::plugin_config_file);
            }
        }
    }
}

/**
 * @brief Get the internal data for a plugin.
 *
 * @param json The JSON object from the plugins plugin.json file.
 * @param entry The directory entry for the plugin.
 * @return SettingsStore::PluginTypeSchema The plugin data.
 */
plugin_manager::plugin_t plugin_manager::get_plugin_internal_metadata(nlohmann::json json, std::filesystem::directory_entry entry)
{
    /** Check if the plugin json contains all the required fields */
    lint_plugin(json, entry.path().filename().string());

    plugin_manager::plugin_t plugin;
    plugin.plugin_json = json;
    plugin.format = plugin_manager::plugin_format::loose_files;
    plugin.plugin_name = json["name"];
    plugin.plugin_base_dir = entry.path();
    plugin.plugin_backend_dir = entry.path() / json.value("backend", "backend") / "main.lua";
    plugin.plugin_frontend_dir = entry.path() / ".millennium" / "Dist" / "index.js";
    plugin.plugin_webkit_path = entry.path() / ".millennium" / "Dist" / "webkit.js";
    return plugin;
}

std::vector<plugin_manager::plugin_t> plugin_manager::get_all_plugins()
{
    std::vector<plugin_manager::plugin_t> plugins;
    const auto plugin_path = std::filesystem::path(platform::environment::get("MILLENNIUM__PLUGINS_PATH"));

    try {
        /** Create the plugins folder if it doesn't exist. */
        std::filesystem::create_directories(plugin_path);
    } catch (const std::exception& exception) {
        LOG_ERROR("An error occurred creating plugin directories -> {}", exception.what());
    }

    /** Find the remaining plugins from the user plugins folder. */
    try {
        for (const auto& entry : std::filesystem::directory_iterator(plugin_path)) {
            /* v2 plugins */
            if (entry.is_regular_file() && entry.path().extension() == ".star") {
                auto result = parse_star_file(entry.path());
                if (result.has_value()) {
                    plugins.push_back(std::move(*result));
                }
                continue;
            }

            /* v1 plugins */
            if (!entry.is_directory()) {
                continue;
            }

            const auto pluginConfiguration = entry.path() / plugin_manager::plugin_config_file;

            if (!std::filesystem::exists(pluginConfiguration)) {
                continue;
            }

            try {
                const auto pluginJson = platform::read_file_json(pluginConfiguration.string());
                const auto pluginData = get_plugin_internal_metadata(pluginJson, entry);

                plugins.push_back(pluginData);
            } catch (platform::file_exception& exception) {
                LOG_ERROR("An error occurred reading plugin '{}', exception: {}", entry.path().string(), exception.what());
            } catch (std::exception& exception) {
                LOG_ERROR("An error occurred parsing plugin '{}', exception: {}", entry.path().string(), exception.what());
            }
        }
    } catch (const std::exception& ex) {
        LOG_ERROR("Fall back exception caught trying to parse plugins. {}", ex.what());
    }

    return plugins;
}

/**
 * @brief Get all the enabled plugins from the plugin list.
 */
std::vector<plugin_manager::plugin_t> plugin_manager::get_enabled_plugins()
{
    const auto allPlugins = this->get_all_plugins();
    std::vector<plugin_manager::plugin_t> enabledPlugins;

    for (auto& plugin : allPlugins) {
        if (this->is_enabled(plugin.plugin_name)) {
            enabledPlugins.push_back(plugin);
        }
    }

    return enabledPlugins;
}

/**
 * @brief Get the names of all enabled plugins.
 */
std::vector<std::string> plugin_manager::get_enabled_plugin_names()
{
    std::vector<std::string> enabledPlugins;
    std::vector<plugin_manager::plugin_t> plugins = this->get_enabled_plugins();

    /** only add the plugin name. */
    std::transform(plugins.begin(), plugins.end(), std::back_inserter(enabledPlugins), [](auto& plugin)
    {
        return plugin.plugin_name;
    });
    return enabledPlugins;
}

/**
 * @brief Read a plugin.json string array, ignoring anything that isn't a string.
 */
static std::vector<std::string> read_string_array(const nlohmann::json& plugin_json, const char* field)
{
    std::vector<std::string> values;

    if (plugin_json.contains(field) && plugin_json[field].is_array()) {
        for (const auto& item : plugin_json[field]) {
            if (item.is_string()) {
                values.push_back(item.get<std::string>());
            }
        }
    }
    return values;
}

/**
 * @brief Read a dependency field from a plugin.
 *
 * Dependencies are a v2 feature: only the .star manifest declares them, the fields
 * are ignored in a loose plugin.json. Any plugin can still be depended on.
 */
static std::vector<std::string> read_dependency_field(const plugin_manager::plugin_t& plugin, const char* field)
{
    if (plugin.format != plugin_manager::plugin_format::star) {
        return {};
    }
    return read_string_array(plugin.plugin_json, field);
}

/**
 * @brief Every dependency a plugin declares, required ones first.
 *
 * "requires" are hard dependencies the plugin cannot run without, "dependencies"
 * are soft ones. Both take part in load ordering.
 */
static std::vector<std::string> read_dependency_specs(const plugin_manager::plugin_t& plugin)
{
    auto specs = read_dependency_field(plugin, "requires");
    const auto soft = read_dependency_field(plugin, "dependencies");

    specs.insert(specs.end(), soft.begin(), soft.end());
    return specs;
}

/**
 * @brief The plugin's declared version, or an empty string when it is missing or not a string.
 */
static std::string read_plugin_version(const plugin_manager::plugin_t& plugin)
{
    const auto version = plugin.plugin_json.find("version");
    return version != plugin.plugin_json.end() && version->is_string() ? version->get<std::string>() : std::string();
}

/**
 * @brief Names of the specs that no plugin in `active` (name -> version) satisfies.
 */
static std::vector<std::string> find_unmet_specs(const std::vector<std::string>& specs, const std::map<std::string, std::string>& active)
{
    std::vector<std::string> unmet;

    for (const auto& spec : specs) {
        const auto atPos = spec.find('@');
        const auto name = spec.substr(0, atPos);
        const auto range = atPos == std::string::npos ? std::string() : spec.substr(atPos + 1);

        const auto it = active.find(name);

        if (it == active.end() || (!range.empty() && !semver::satisfies(it->second, range))) {
            unmet.push_back(name);
        }
    }
    return unmet;
}

/**
 * @brief Sort a plugin list in place so dependencies come before their dependents.
 *
 * Reads the optional "dependencies" array each v2 plugin declares ("name" or "name@<range>").
 * Without the field this is a no-op and the scan order is kept as is. Cycles, unknown
 * dependency names and unsatisfied version ranges are warned about once and never
 * prevent a plugin from loading.
 */
void plugin_manager::sort_by_dependencies(std::vector<plugin_t>& plugins)
{
    bool hasDependencies = false;
    std::vector<std::pair<std::string, std::vector<std::string>>> dependencyGraph;
    dependencyGraph.reserve(plugins.size());

    for (const auto& plugin : plugins) {
        auto dependencies = read_dependency_specs(plugin);

        hasDependencies = hasDependencies || !dependencies.empty();
        dependencyGraph.emplace_back(plugin.plugin_name, std::move(dependencies));
    }

    if (!hasDependencies) {
        return;
    }

    /** The plugin list is rebuilt on every scan, so warn once per distinct problem
     *  instead of repeating it every time the list is sorted. */
    const auto warn_once = [this](const std::string& key, const auto&... args)
    {
        if (this->should_log_once(key)) {
            logger.warn(args...);
        }
    };

    const auto indices = plugin_deps::index_by_name(dependencyGraph);

    for (const auto& [pluginName, dependencies] : dependencyGraph) {
        for (const auto& spec : dependencies) {
            const auto atPos = spec.find('@');
            const auto dependencyName = spec.substr(0, atPos);
            const auto range = atPos == std::string::npos ? std::string() : spec.substr(atPos + 1);

            const auto it = indices.find(dependencyName);

            if (it == indices.end()) {
                warn_once(std::format("missing:{}:{}", pluginName, dependencyName), "plugin '{}' depends on '{}', which is not installed", pluginName, dependencyName);
                continue;
            }

            const auto installedVersion = read_plugin_version(plugins[it->second]);

            if (!range.empty() && !semver::satisfies(installedVersion, range)) {
                warn_once(std::format("version:{}:{}", pluginName, spec), "plugin '{}' wants '{}' version {}, but {} is installed", pluginName, dependencyName, range,
                          installedVersion.empty() ? "<unset>" : installedVersion);
            }
        }
    }

    std::vector<std::string> cycle;
    const auto order = plugin_deps::resolve_load_order(dependencyGraph, cycle);

    if (!cycle.empty()) {
        std::string cycleNames;
        for (const auto& name : cycle) {
            cycleNames += (cycleNames.empty() ? "" : ", ") + name;
        }
        warn_once(std::format("cycle:{}", cycleNames), "plugins could not be dependency-ordered because of a cycle: {}", cycleNames);
    }

    std::vector<plugin_t> sorted;
    sorted.reserve(plugins.size());

    for (const auto index : order) {
        sorted.push_back(std::move(plugins[index]));
    }
    plugins = std::move(sorted);
}

bool plugin_manager::should_log_once(const std::string& key)
{
    std::lock_guard<std::mutex> lock(m_warning_mutex);
    return m_logged_dependency_warnings.insert(key).second;
}

std::vector<std::string> plugin_manager::get_unmet_specs(const std::vector<std::string>& specs)
{
    std::map<std::string, std::string> active;

    for (const auto& plugin : this->get_all_plugins()) {
        if (this->is_enabled(plugin.plugin_name)) {
            active.try_emplace(plugin.plugin_name, read_plugin_version(plugin));
        }
    }
    return find_unmet_specs(specs, active);
}

std::vector<std::string> plugin_manager::get_unmet_requirements(const std::string& plugin_name)
{
    const auto plugins = this->get_all_plugins();

    const auto plugin = std::find_if(plugins.begin(), plugins.end(), [&](const auto& candidate)
    {
        return candidate.plugin_name == plugin_name;
    });

    if (plugin == plugins.end()) {
        return {};
    }
    return this->get_unmet_specs(read_dependency_field(*plugin, "requires"));
}

std::vector<std::string> plugin_manager::get_enabled_dependents(const std::string& plugin_name)
{
    const auto plugins = this->get_all_plugins();

    std::set<std::string> affected{ plugin_name };
    std::vector<std::string> dependents;

    bool grew = true;
    while (grew) {
        grew = false;

        for (const auto& plugin : plugins) {
            if (affected.count(plugin.plugin_name) || !this->is_enabled(plugin.plugin_name)) {
                continue;
            }

            for (const auto& spec : read_dependency_field(plugin, "requires")) {
                if (affected.count(spec.substr(0, spec.find('@')))) {
                    affected.insert(plugin.plugin_name);
                    dependents.push_back(plugin.plugin_name);
                    grew = true;
                    break;
                }
            }
        }
    }
    return dependents;
}

void plugin_manager::remove_unrunnable(std::vector<plugin_t>& plugins)
{
    std::map<std::string, std::string> active;

    for (const auto& plugin : plugins) {
        if (this->is_enabled(plugin.plugin_name)) {
            active.try_emplace(plugin.plugin_name, read_plugin_version(plugin));
        }
    }

    bool changed = true;
    while (changed) {
        changed = false;

        for (auto it = plugins.begin(); it != plugins.end();) {
            const auto unmet = active.count(it->plugin_name) ? find_unmet_specs(read_dependency_field(*it, "requires"), active) : std::vector<std::string>{};

            if (unmet.empty()) {
                ++it;
                continue;
            }

            if (this->should_log_once(std::format("unrunnable:{}", it->plugin_name))) {
                std::string unmetNames;
                for (const auto& name : unmet) {
                    unmetNames += (unmetNames.empty() ? "" : ", ") + name;
                }
                logger.warn("not loading plugin '{}': it requires {}, which is not enabled or not in the required version range", it->plugin_name, unmetNames);
            }

            active.erase(it->plugin_name);
            it = plugins.erase(it);
            changed = true;
        }
    }
}

/**
 * @brief Get all the enabled backends from the plugin list.
 *
 * @note This function filters out the plugins that are not enabled or have the useBackend flag set to false.
 * Not all enabled plugins have backends.
 *
 * @note The full plugin list is dependency-sorted before filtering, so backends spawn
 * after the backends they depend on (even when a disabled plugin sits between them).
 */
std::vector<plugin_manager::plugin_t> plugin_manager::get_enabled_backends()
{
    auto allPlugins = this->get_all_plugins();
    this->sort_by_dependencies(allPlugins);
    this->remove_unrunnable(allPlugins);

    std::vector<plugin_manager::plugin_t> enabledBackends;

    for (auto& plugin : allPlugins) {
        if (!this->is_enabled(plugin.plugin_name)) continue;
        if (!plugin.plugin_json.value("useBackend", true)) continue;
        if (plugin.plugin_json.value("backendType", "") != "lua") {
            logger.warn("skipping backend for '{}': backendType is not 'lua' (got '{}'). Python backends are no longer supported.", plugin.plugin_name,
                        plugin.plugin_json.value("backendType", "<unset>"));
            continue;
        }
        enabledBackends.push_back(plugin);
    }

    return enabledBackends;
}
