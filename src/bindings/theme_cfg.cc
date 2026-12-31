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

#include "head/theme_cfg.h"
#include "head/css_parser.h"
#include "head/scan.h"
#include "head/sys_accent_col.h"
#include "head/webkit.h"

#include "millennium/environment.h"
#include "millennium/filesystem.h"
#include "millennium/logger.h"
#include "millennium/vfs_access.h"

#include <format>
#include <regex>
#include <sstream>

head::theme_config_store::theme_config_store(std::shared_ptr<plugin_manager> plugin_manager, std::shared_ptr<theme_webkit_mgr> theme_webkit_mgr)
    : m_plugin_manager(std::move(plugin_manager)), m_theme_webkit_mgr(std::move(theme_webkit_mgr))
{
    themes_path = platform::get_millennium_path() / "themes";

    migrate_old_config();
    on_config_change_hdlr();

    config_listener_ = [this](const std::string&, const nlohmann::json&, const nlohmann::json&)
    {
        this->on_config_change_hdlr();
    };
    CONFIG.register_listener(config_listener_);
}

head::theme_config_store::~theme_config_store()
{
    // CONFIG.UnregisterListener(config_listener_);
}

void head::theme_config_store::on_config_change_hdlr()
{
    m_theme_webkit_mgr->unregister_plugin_hooks();
    setup_theme_hooks();
#ifdef __linux__
    refresh_css_watch_setting();
#endif
}

#ifdef __linux__
void head::theme_config_store::refresh_css_watch_setting()
{
    const auto general = CONFIG.get({ "general" });
    const bool enabled = general.contains("injectCSS") && general["injectCSS"] == true &&
                         general.contains("watchThemeCSS") && general["watchThemeCSS"] == true;
    std::function<void()> reload;
    {
        std::lock_guard lock(m_state_mutex);
        if (enabled == m_watch_css) return;
        m_watch_css = enabled;
        restart_css_watcher_locked();
        if (m_css_watcher) reload = m_reload_css;
    }
    // Catch up if a palette was generated while watching was switched off.
    if (reload) reload();
}

void head::theme_config_store::set_css_reload_callback(std::function<void()> callback)
{
    std::lock_guard lock(m_state_mutex);
    m_reload_css = std::move(callback);
    restart_css_watcher_locked();
}

void head::theme_config_store::restart_css_watcher_locked()
{
    m_css_watcher.reset();
    if (!m_watch_css || !m_reload_css || m_css_paths.empty()) return;
    try {
        m_css_watcher = std::make_unique<platform::theme_css_watcher>(m_css_paths, m_reload_css);
    } catch (const std::exception& e) {
        LOG_ERROR("Failed to watch theme CSS: {}", e.what());
    }
}
#endif

void head::theme_config_store::migrate_old_config()
{
    std::filesystem::path old_config_path = std::filesystem::path(platform::environment::get("MILLENNIUM__CONFIG_PATH")) / "themes.json";

    if (!std::filesystem::exists(old_config_path)) return;

    nlohmann::json old_config;
    try {
        std::ifstream file(old_config_path);
        file >> old_config;
    } catch (const std::exception& ex) {
        LOG_ERROR("Failed to read old config: " + std::string(ex.what()));
        return;
    }

    /** Migrate themes.conditions */
    if (old_config.contains("conditions") && old_config["conditions"].is_object()) {
        for (auto& [theme_name, conditions] : old_config["conditions"].items()) {
            if (!CONFIG.get({ "themes", "conditions" }).is_object()) CONFIG.set({ "themes", "conditions" }, nlohmann::json::object(), true);

            if (!CONFIG.get({ "themes", "conditions", theme_name }).is_object()) CONFIG.set({ "themes", "conditions", theme_name }, nlohmann::json::object(), true);

            for (auto& [condition_name, condition_value] : conditions.items()) {
                logger.log("Upgrading condition '" + condition_name + "' for theme '" + theme_name + "'");
                CONFIG.set({ "themes", "conditions", theme_name, condition_name }, condition_value, true);
            }
        }
    }

    /** Migrate theme colors */
    if (old_config.contains("colors") && old_config["colors"].is_object()) {
        for (auto& [theme_name, colors_obj] : old_config["colors"].items()) {
            if (!CONFIG.get({ "themes", "themeColors" }).is_object()) CONFIG.set({ "themes", "themeColors" }, nlohmann::json::object(), true);

            if (!CONFIG.get({ "themes", "themeColors", theme_name }).is_object()) CONFIG.set({ "themes", "themeColors", theme_name }, nlohmann::json::object(), true);

            for (auto& [color_name, color_value] : colors_obj.items()) {
                logger.log("Upgrading color '" + color_name + "' for theme '" + theme_name + "'");
                CONFIG.set({ "themes", "themeColors", theme_name, color_name }, color_value, true);
            }
        }
    }

    /** Migrate active theme */
    if (old_config.contains("active")) {
        logger.log("Migrating active theme from old config: " + old_config["active"].get<std::string>());
        CONFIG.set({ "themes", "activeTheme" }, old_config["active"], true);
    }

    /** Migrate accent color */
    if (old_config.contains("accentColor")) {
        logger.log("Migrating accent color from old config: " + old_config["accentColor"].get<std::string>());
        CONFIG.set({ "general", "accentColor" }, old_config["accentColor"], true);
    }

    /** Migrate allowed styles/scripts */
    if (old_config.contains("styles")) CONFIG.set({ "themes", "allowedStyles" }, old_config["styles"], true);

    if (old_config.contains("scripts")) CONFIG.set({ "themes", "allowedScripts" }, old_config["scripts"], true);

    /** Delete old config */
    std::error_code ec;
    std::filesystem::remove(old_config_path, ec);
    if (ec) LOG_ERROR("Failed to remove old config file: " + ec.message());
}

void head::theme_config_store::validate_theme()
{
    if (CONFIG.get({ "themes", "activeTheme" }).is_null()) CONFIG.set({ "themes", "activeTheme" }, "default");

    std::string active = CONFIG.get({ "themes", "activeTheme" }).get<std::string>();
    if (active != "default" && !head::Themes::IsValid(active)) {
        logger.log("Theme '" + active + "' is invalid. Resetting to default.");
        CONFIG.set({ "themes", "activeTheme" }, "default");
    }
}

nlohmann::json head::theme_config_store::get_config()
{
    return CONFIG.get_all();
}

void head::theme_config_store::change_theme(const std::string& theme_name)
{
    /** a theme that requires plugins can't be applied without them, the same way a plugin
        that requires others can't be enabled. the UI checks first; this is the backstop. */
    try {
        std::ifstream file(themes_path / platform::path_from_utf8(theme_name) / "skin.json");
        nlohmann::json skin_json;
        file >> skin_json;

        if (m_plugin_manager && skin_json.contains("requires") && skin_json["requires"].is_array()) {
            std::vector<std::string> specs;

            for (const auto& spec : skin_json["requires"]) {
                if (spec.is_string()) specs.push_back(spec.get<std::string>());
            }

            for (const auto& name : m_plugin_manager->get_unmet_specs(specs)) {
                logger.warn("refusing to apply theme '{}': it requires plugin '{}'", theme_name, name);
                return;
            }
        }
    } catch (const std::exception&) {
        /** an unreadable skin.json is not a reason to block the theme */
    }

    CONFIG.set({ "themes", "activeTheme" }, theme_name);
}

nlohmann::json head::theme_config_store::get_accent_color()
{
    return head::system_accent_color::plat_get_accent_color(CONFIG.get({ "general", "accentColor" }).get<std::string>());
}

nlohmann::ordered_json head::theme_config_store::get_active_theme()
{
    std::string active = CONFIG.get({ "themes", "activeTheme" }).get<std::string>();
    std::filesystem::path path = themes_path / platform::path_from_utf8(active) / "skin.json";

    try {
        std::ifstream file(path);
        nlohmann::ordered_json data;
        file >> data;
        return {
            { "native", active },
            { "data",   data   }
        };
    } catch (...) {
        return {
            { "failed", true }
        };
    }
}

void head::theme_config_store::setup_theme_hooks()
{
    uint64_t rebuild;
    {
        std::lock_guard<std::mutex> lock(m_state_mutex);
        rebuild = ++m_last_rebuild;
    }

    validate_theme();
    setup_conditionals();

    nlohmann::json theme = get_active_theme();
    std::string name = theme.contains("native") ? theme["native"].get<std::string>() : CONFIG.get({ "themes", "activeTheme" }).get<std::string>();
    auto hooks = get_webkit_hooks(theme, name);
#ifdef __linux__
    // Use the resolved theme patches, including selected conditions, without
    // walking arbitrary directories or picking up plugin and Quick CSS files.
    platform::theme_css_watcher::paths css_paths;
    if (name != "default" && vfs_access::is_single_name(name)) {
        constexpr size_t max_watched_files = 512;
        const auto root = themes_path / platform::path_from_utf8(name);
        for (const auto& hook : hooks) {
            if (hook.type != network_hook_ctl::TagTypes::STYLESHEET) continue;
            const auto path = platform::path_from_utf8(hook.path.substr(0, hook.path.find_first_of("?#")));
            if (path.is_absolute() || path.extension() != ".css") continue;
            if (auto css = vfs_access::confine(themes_path / path, { root })) css_paths.insert(*css);
            if (css_paths.size() >= max_watched_files) break;
        }
    }
#endif

    {
        std::lock_guard<std::mutex> lock(m_state_mutex);
        /** a rebuild that started later has read a newer config, don't replace its result with this one */
        if (rebuild > m_applied_rebuild) {
            m_applied_rebuild = rebuild;
            theme_data = std::move(theme);
            active_theme_name = std::move(name);
            m_theme_webkit_mgr->set_theme_hooks(std::move(hooks));
#ifdef __linux__
            if (css_paths != m_css_paths) {
                m_css_paths = std::move(css_paths);
                restart_css_watcher_locked();
            }
#endif
        }
    }

    setup_colors();
}

std::vector<network_hook_ctl::hook_t> head::theme_config_store::get_webkit_hooks(const nlohmann::json& theme, const std::string& name)
{
    std::vector<network_hook_ctl::hook_t> hooks;
    if (theme.contains("failed")) return hooks;

    const std::filesystem::path theme_folder = platform::path_from_utf8(name);
    std::vector<std::string> cssItems = {
        "Steam-WebKit",
        "webkitCSS",
    };

    for (const auto& item : cssItems) {
        if (theme["data"].contains(item) && theme["data"][item].is_string()) {
            hooks.push_back({ platform::path_to_utf8(theme_folder / platform::path_from_utf8(theme["data"][item].get<std::string>())), std::regex(".*"), network_hook_ctl::TagTypes::STYLESHEET });
        }
    }

    if (theme["data"].contains("webkitJS") && theme["data"]["webkitJS"].is_string()) {
        hooks.push_back({ platform::path_to_utf8(theme_folder / platform::path_from_utf8(theme["data"]["webkitJS"].get<std::string>())), std::regex(".*"), network_hook_ctl::TagTypes::JAVASCRIPT });
    }

    m_theme_webkit_mgr->add_conditional_data(theme["data"], name, hooks);
    return hooks;
}

void head::theme_config_store::setup_colors()
{
    nlohmann::json all_themes = head::Themes::FindAllThemes();
    std::map<std::string, nlohmann::json> all_colors;

    for (auto& theme : all_themes) {
        try {
            if (theme.contains("failed") || !theme.contains("data") || !theme["data"].contains("RootColors")) {
                continue;
            }

            std::string nativeName = theme["native"].get<std::string>();
            std::string rootFile = theme["data"]["RootColors"].get<std::string>();
            const auto colorsPath = platform::get_millennium_path() / "themes" / platform::path_from_utf8(nativeName) / platform::path_from_utf8(rootFile);

            all_colors[nativeName] = head::css_parser::parse_root_colors(colorsPath);

            if (CONFIG.get({ "themes", "themeColors" }, nullptr).is_null()) CONFIG.set({ "themes", "themeColors" }, nlohmann::json::object(), /*skipPropagation=*/true);

            if (CONFIG.get({ "themes", "themeColors", nativeName }, nullptr).is_null())
                CONFIG.set({ "themes", "themeColors", nativeName }, nlohmann::json::object(), /*skipPropagation=*/true);

            for (auto& color : all_colors[nativeName]) {
                if (!color.contains("color") || !color["color"].is_string()) {
                    continue;
                }

                if (!color.contains("defaultColor") || !color["defaultColor"].is_string()) {
                    continue;
                }

                if (!color.contains("type") || !color["type"].is_number_integer()) {
                    continue;
                }

                const std::string colorName = color["color"].get<std::string>();
                const std::string defaultHex = color["defaultColor"].get<std::string>();
                const int typeEnum = color["type"].get<int>();

                auto colorValue = head::css_parser::convert_from_hex(defaultHex, static_cast<head::color_type>(typeEnum));
                if (!colorValue.has_value()) {
                    continue;
                }

                const auto existing = CONFIG.get({ "themes", "themeColors", nativeName, colorName }, nullptr);
                if (!existing.is_string()) {
                    CONFIG.set({ "themes", "themeColors", nativeName, colorName }, colorValue.value(), /*skipPropagation=*/true);
                }
            }
        } catch (const std::exception& e) {
            LOG_ERROR("Failed to set up the colors of theme '{}': {}", theme.value("native", ""), e.what());
        }
    }

    {
        std::lock_guard<std::mutex> lock(m_state_mutex);
        colors = std::move(all_colors);
    }

    CONFIG.save_to_disk();
}

nlohmann::json head::theme_config_store::get_colors()
{
    std::string root = ":root {";
    std::string name;
    {
        std::lock_guard<std::mutex> lock(m_state_mutex);
        name = active_theme_name;
    }

    if (!CONFIG.get({ "themes", "themeColors", name }).is_object()) return ":root {}";

    const auto themeColors = CONFIG.get({ "themes", "themeColors", name });

    for (auto& [color, value] : themeColors.items()) {
        if (!value.is_string()) {
            continue;
        }

        const std::string colorValue = value.get<std::string>();
        if (colorValue.empty()) {
            continue;
        }

        root += std::format("{}: {};", color, colorValue);
    }

    root += "}";
    return root;
}

nlohmann::json head::theme_config_store::get_color_options(const std::string& theme_name)
{
    std::optional<nlohmann::json> theme_colors;
    {
        std::lock_guard<std::mutex> lock(m_state_mutex);
        if (const auto it = colors.find(theme_name); it != colors.end()) theme_colors = it->second;
    }

    if (!theme_colors) {
        logger.warn("No root colors found for theme: {}", theme_name);
        return nlohmann::json::array();
    }

    nlohmann::json root_colors = std::move(*theme_colors);
    auto saved_colors = CONFIG.get({ "themes", "themeColors", theme_name });

    for (auto& color : root_colors) {
        std::string cname = color["color"].get<std::string>();
        if (saved_colors.contains(cname) && saved_colors[cname].is_string()) {
            const auto hex_color = head::css_parser::convert_to_hex(saved_colors[cname].get<std::string>(), static_cast<head::color_type>(color["type"].get<int>()));
            if (hex_color.has_value()) color["hex"] = hex_color.value();
        }
    }

    return root_colors;
}

nlohmann::json head::theme_config_store::set_theme_color(const std::string& theme, const std::string& color_name, const std::string& new_color, int color_type)
{
    std::optional<std::string> parsed_color = head::css_parser::convert_from_hex(new_color, static_cast<head::color_type>(color_type));

    if (!parsed_color.has_value()) {
        LOG_ERROR("Failed to parse color: {}", new_color);
        return {};
    }

    CONFIG.set({ "themes", "themeColors", theme, color_name }, parsed_color.value(), true);
    CONFIG.save_to_disk();
    return parsed_color.value();
}

void head::theme_config_store::set_accent_color(const std::string& new_color)
{
    CONFIG.set({ "general", "accentColor" }, new_color);
}

void head::theme_config_store::reset_accent_color()
{
    CONFIG.set({ "general", "accentColor" }, "DEFAULT_ACCENT_COLOR");
}

void head::theme_config_store::setup_conditionals()
{
    if (!CONFIG.get({ "themes", "conditions" }, nlohmann::json::object()).is_object()) CONFIG.set({ "themes", "conditions" }, nlohmann::json::object());

    nlohmann::json themes = head::Themes::FindAllThemes();

    for (auto& theme : themes) {
        try {
            if (!theme.contains("data") || theme.contains("failed")) {
                logger.log("Skipping invalid or failed theme.");
                continue;
            }

            const auto& conditions = theme["data"].value("Conditions", nlohmann::json::object());
            if (!conditions.is_object()) continue;

            std::string theme_name = theme.value("native", "");

            for (auto& [condition_name, condition_value] : conditions.items()) {
                const bool is_slider = condition_value.contains("slider") && condition_value["slider"].is_object();
                const bool has_values = condition_value.contains("values") && condition_value["values"].is_object() && !condition_value["values"].empty();

                if (!is_slider && !has_values) {
                    logger.log("Skipping invalid condition: " + condition_name);
                    continue;
                }

                nlohmann::json current_conditions = CONFIG.get({ "themes", "conditions", theme_name }, nlohmann::json::object());

                if (is_slider) {
                    const auto& slider = condition_value["slider"];
                    std::string default_value;

                    if (condition_value.contains("default") && condition_value["default"].is_string()) {
                        default_value = condition_value["default"].get<std::string>();
                    } else if (condition_value.contains("default") && condition_value["default"].is_number()) {
                        default_value = std::to_string(condition_value["default"].get<int>());
                    } else if (slider.contains("min")) {
                        default_value = std::to_string(slider["min"].get<int>());
                    } else {
                        default_value = "0";
                    }

                    if (!current_conditions.contains(condition_name) || !current_conditions[condition_name].is_string()) {
                        CONFIG.set({ "themes", "conditions", theme_name, condition_name }, default_value);
                    }
                    continue;
                }

                const auto& values = condition_value["values"];
                std::string default_value;

                if (condition_value.contains("default") && condition_value["default"].is_string()) {
                    default_value = condition_value["default"].get<std::string>();
                } else {
                    default_value = values.begin().key();
                }

                if (!values.contains(default_value)) {
                    default_value = values.begin().key();
                }

                if (!current_conditions.contains(condition_name) || !current_conditions[condition_name].is_string()) {
                    CONFIG.set({ "themes", "conditions", theme_name, condition_name }, default_value);
                    continue;
                }

                const std::string current_value = current_conditions[condition_name].get<std::string>();
                if (!values.contains(current_value)) {
                    CONFIG.set({ "themes", "conditions", theme_name, condition_name }, default_value);
                }
            }
        } catch (const std::exception& e) {
            LOG_ERROR("Failed to set up the conditions of theme '{}': {}", theme.value("native", ""), e.what());
        }
    }

    CONFIG.save_to_disk();
}

nlohmann::json head::theme_config_store::set_condition(const std::string& theme, const nlohmann::json& newData, const std::string& condition)
{
    CONFIG.set({ "themes", "conditions", theme, condition }, newData, true);
    CONFIG.save_to_disk();

    /** the store and community pages are styled by hooks that were picked for the old value, so set them up again.
        done here and not through propagation, which would hold the config lock while the themes are read from disk.
        hooks added by plugins are left alone, nothing would add them back */
    setup_theme_hooks();

    return {
        { "success", true }  /** just assume it worked, too laze to impl :) */
    };
}

std::string head::theme_config_store::get_theme_conditionals()
{
    if (!CONFIG.get({ "themes", "conditions" }).is_object()) return "{}";

    return CONFIG.get({ "themes", "conditions" }).dump(4);
}

std::string head::theme_config_store::get_slider_css()
{
    std::string theme_name;
    nlohmann::json theme;
    {
        std::lock_guard<std::mutex> lock(m_state_mutex);
        theme_name = active_theme_name;
        theme = theme_data;
    }

    if (theme.contains("failed") || !theme.contains("data")) return ":root {}";

    const auto& conditions = theme["data"].value("Conditions", nlohmann::json::object());
    if (!conditions.is_object() || conditions.empty()) return ":root {}";

    const auto saved = CONFIG.get({ "themes", "conditions", theme_name }, nlohmann::json::object());
    if (!saved.is_object()) return ":root {}";

    std::string root = ":root {";

    for (const auto& [name, def] : conditions.items()) {
        if (!def.contains("slider") || !def["slider"].is_object()) continue;
        if (!saved.contains(name) || !saved[name].is_string()) continue;

        const auto& slider = def["slider"];
        if (!slider.contains("cssVariable") || !slider["cssVariable"].is_string()) continue;

        const std::string css_var = slider["cssVariable"].get<std::string>();
        const std::string unit = slider.value("unit", "");
        const std::string value = saved[name].get<std::string>();

        root += std::format(" {}: {}{};", css_var, value, unit);
    }

    root += " }";
    return root;
}

std::set<std::string> head::theme_config_store::get_all_imports(const std::filesystem::path& css_path, std::set<std::string> visited)
{
    std::string abs_path = std::filesystem::absolute(css_path).string();
    if (visited.count(abs_path)) return visited;

    visited.insert(abs_path);

    std::ifstream file(css_path);
    if (!file.is_open()) return visited;

    std::stringstream buffer;
    buffer << file.rdbuf();
    std::string content = buffer.str();

    std::regex import_regex(R"(@import\s+(?:url\()?['"]?(.*?)['"]?\)?;)");
    std::smatch match;

    std::string::const_iterator search_start(content.cbegin());
    while (std::regex_search(search_start, content.cend(), match, import_regex)) {
        std::string imported_path = match[1].str();
        if (!(imported_path.rfind("http://", 0) == 0) && !(imported_path.rfind("https://", 0) == 0)) imported_path = (css_path.parent_path() / imported_path).string();

        get_all_imports(imported_path, visited);
        search_start = match.suffix().first;
    }

    return visited;
}
