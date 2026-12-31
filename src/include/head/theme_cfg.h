/*
 * ==================================================
 *   _____ _ _ _             _
 *  |     |_| | |___ ___ ___|_|_ _ _____
 *  | | | | | | | -_|   |   | | | |     |
 *  |_|_|_|_|_|___|_|_|_|_|_|___|_|_|_|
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
#include "filesystem"
#include <cstdint>
#include <mutex>
#include <set>

#include "head/webkit.h"
#include "millennium/config.h"
#ifdef __linux__
#include "millennium/theme_css_watcher.h"
#endif

namespace head
{
class theme_config_store
{
  public:
    theme_config_store(std::shared_ptr<plugin_manager> plugin_manager, std::shared_ptr<theme_webkit_mgr> theme_webkit_mgr);
    ~theme_config_store();

    void on_config_change_hdlr();
    void migrate_old_config();
    void validate_theme();

    json get_config();

    void change_theme(const std::string& theme_name);
    json get_accent_color();
    ordered_json get_active_theme();

    void setup_theme_hooks();
#ifdef __linux__
    void set_css_reload_callback(std::function<void()> callback);
    void refresh_css_watch_setting();
#endif
    std::vector<network_hook_ctl::hook_t> get_webkit_hooks(const json& theme, const std::string& name);

    void setup_colors();
    json get_colors();
    json get_color_options(const std::string& theme_name);
    json set_theme_color(const std::string& theme, const std::string& color_name, const std::string& new_color, int color_type);
    void set_accent_color(const std::string& new_color);
    void reset_accent_color();

    bool does_theme_use_accent_color();
    std::string get_theme_conditionals();
    std::string get_slider_css();
    json set_condition(const std::string& theme, const json& newData, const std::string& condition);

  private:
    void setup_conditionals();
    std::set<std::string> get_all_imports(const std::filesystem::path& css_path, std::set<std::string> visited = {});

    config_manager::listener config_listener_;
    std::filesystem::path themes_path;

    /** guards the fields below. CONFIG calls the config listener with its own lock held, so never call CONFIG while holding this */
    std::mutex m_state_mutex;
    std::string active_theme_name;
    json theme_data;
    std::map<std::string, json> colors;
    uint64_t m_last_rebuild = 0;
    uint64_t m_applied_rebuild = 0;
#ifdef __linux__
    void restart_css_watcher_locked();
    bool m_watch_css = false;
    std::function<void()> m_reload_css;
    platform::theme_css_watcher::paths m_css_paths;
    std::unique_ptr<platform::theme_css_watcher> m_css_watcher;
#endif

    std::shared_ptr<plugin_manager> m_plugin_manager;
    std::shared_ptr<theme_webkit_mgr> m_theme_webkit_mgr;
};
} // namespace head
