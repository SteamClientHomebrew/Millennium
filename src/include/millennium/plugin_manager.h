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

#pragma once
#include "nlohmann/json.hpp" // IWYU pragma: keep
#include "millennium/types.h"
#include <filesystem>
#include <mutex>
#include <set>
#include <string>
#include <vector>

class plugin_manager
{
  public:
    static constexpr const char* plugin_config_file = "plugin.json";

    enum class plugin_format
    {
        loose_files,
        star
    };

    struct plugin_t
    {
        std::string plugin_name;
        json plugin_json;
        std::filesystem::path plugin_base_dir;
        std::filesystem::path plugin_backend_dir;
        std::filesystem::path plugin_frontend_dir;
        std::filesystem::path plugin_webkit_path;
        bool is_internal = false;

        plugin_format format = plugin_format::loose_files;
        bool is_trusted = false;
        bool has_frontend_js = false;
        bool has_webkit_js = false;
        std::string backend_entry;
    };

    std::vector<plugin_t> get_all_plugins();
    std::vector<plugin_t> get_enabled_backends();
    std::vector<plugin_t> get_enabled_plugins();
    std::vector<std::string> get_enabled_plugin_names();

    void sort_by_dependencies(std::vector<plugin_t>& plugins);

    /**
     * @brief Drop enabled plugins whose "requires" are not satisfied by another plugin that stays in the list.
     * Repeats until stable, so a plugin that needed a dropped plugin is dropped as well.
     */
    void remove_unrunnable(std::vector<plugin_t>& plugins);

    /**
     * @brief Names of the given dependency specs ("name" or "name@<range>") that are not installed, not enabled or outside their version range.
     */
    std::vector<std::string> get_unmet_specs(const std::vector<std::string>& specs);

    /**
     * @brief Names of the plugin's required dependencies that are not installed or not enabled.
     * Soft dependencies ("dependencies") are never reported here, only hard ones ("requires").
     */
    std::vector<std::string> get_unmet_requirements(const std::string& plugin_name);

    /**
     * @brief Names of the enabled plugins that require the given plugin, directly or through another dependent.
     */
    std::vector<std::string> get_enabled_dependents(const std::string& plugin_name);

    bool is_enabled(std::string pluginName);
    bool set_plugin_enabled(std::string pluginName, bool enabled);
    int init();

    plugin_manager();

  private:
    void lint_plugin(json json, std::string pluginName);
    plugin_t get_plugin_internal_metadata(json json, std::filesystem::directory_entry entry);

    bool should_log_once(const std::string& key);

    std::mutex m_warning_mutex;
    std::set<std::string> m_logged_dependency_warnings;
};
