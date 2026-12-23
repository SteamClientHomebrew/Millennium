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

#include "millennium/theme_class_remapper.h"
#include "millennium/fwd_decl.h"
#include "millennium/cdp_api.h"
#include "millennium/plugin_manager.h"
#include "millennium/thread_pool.h"

#include <atomic>
#include <filesystem>
#include <functional>
#include <utility>
#include <format>
#include <memory>
#include <nlohmann/json.hpp>
#include <regex>
#include <shared_mutex>
#include <string>
#include <unordered_map>
#include <vector>


extern std::atomic<unsigned long long> g_hookedModuleId;
std::string get_cdp_isolated_ctx_script();

/** Canonical list of Steam-owned TLDs. Both the CDP network interceptor and the webkit world manager derive their domain checks from this. */
static constexpr const char* k_steam_tlds[] = {
    "steampowered.com", "steamcommunity.com", "steamgames.com", "steam-chat.com", "steamstatic.com",
};
static constexpr const char* k_steam_loopback = "steamloopback.host";
static constexpr const char* k_steam_checkout = "checkout.steampowered.com";

class target_url;
class network_hook_ctl
{
  public:
    network_hook_ctl(std::shared_ptr<plugin_manager> plugin_manager);
    ~network_hook_ctl();

    void set_cdp_client(std::shared_ptr<cdp_client> cdp);

    enum TagTypes
    {
        STYLESHEET,
        JAVASCRIPT
    };

    struct hook_t
    {
        std::string path;
        std::regex url_pattern;
        TagTypes type;
    };

    struct hook_item
    {
        hook_t hook;
        unsigned long long id;
    };

    void init();
    void enable_for_session(const std::string& session_id);
    unsigned long long add_hook(const hook_t& hook);
    bool remove_hook(unsigned long long hookId);
    /** swap one set of hooks for another in a single step, so a loading page never sees neither.
        the new ones go first, so styles added by plugins still win over the theme's. returns the new ids */
    std::vector<unsigned long long> replace_hooks(const std::vector<unsigned long long>& old_ids, std::vector<hook_t> hooks);
    std::vector<hook_item> get_hook_list() const;

    void set_dynamic_css_provider(std::function<std::pair<std::string, std::string>()> provider);

    void register_virtual_resource(const std::string& url, std::function<std::string()> producer);
    void unregister_virtual_resource(const std::string& url);

    void permit_page(const std::string& url);

    void shutdown();
    const char* get_ftp_url() const
    {
        return m_ftp_url;
    }

  private:
    std::shared_ptr<plugin_manager> m_plugin_manager;
    std::shared_ptr<cdp_client> m_cdp;

    struct processed_hooks
    {
        // clang-format off
        void add_stylesheet(const std::string& href)
        {
            m_css += std::format(R"(<link rel="stylesheet" href="{}">)""\n", href);
        }
        void add_script_module(const std::string& href)
        {
            m_preloads += std::format(R"(<link rel="modulepreload" href="{}" fetchpriority="high">)""\n", href);
            m_scripts += std::format(R"(<script type="module" src="{}"></script>)""\n", href);
        }
        void add_inline_style(const std::string& id, const std::string& css)
        {
            m_css += std::format(R"(<style id="{}">{}</style>)""\n", id, css);
        }
        // clang-format on

        bool empty() const
        {
            return m_css.empty() && m_preloads.empty() && m_scripts.empty();
        }
        const std::string& css() const
        {
            return m_css;
        }
        const std::string& preloads() const
        {
            return m_preloads;
        }
        const std::string& scripts() const
        {
            return m_scripts;
        }

      private:
        std::string m_css, m_preloads, m_scripts;
    };

    std::function<std::pair<std::string, std::string>()> m_dynamic_css_provider;

    mutable std::shared_mutex m_virtual_res_mtx;
    std::unordered_map<std::string, std::function<std::string()>> m_virtual_resources;

    std::unique_ptr<theme_class_remapper> m_class_remapper;

    std::atomic<bool> m_shutdown{ false };
    mutable std::shared_mutex m_hook_list_mtx;
    std::unique_ptr<thread_pool> m_thread_pool;
    std::shared_ptr<std::vector<hook_item>> m_hook_list_ptr;

    mutable std::shared_mutex m_permitted_pages_mtx;
    std::unordered_map<std::string, std::string> m_permitted_pages;

    const char* m_ftp_url = "https://millennium.ftp/";
    const char* m_themes_url = "https://millennium.host/v1/themes/";

    /** Maintain backwards compatibility for themes that explicitly rely on this url */
    const char* m_legacy_hook_url = "https://pseudo.millennium.app/";
    const char* m_legacy_virt_js_url = "https://js.millennium.app/";
    const char* m_legacy_virt_css_url = "https://css.millennium.app/";

    /** list of all FTP related urls */
    const std::vector<const char*> m_ftpUrls = { this->m_ftp_url, this->m_themes_url, this->m_legacy_virt_js_url, this->m_legacy_virt_css_url, this->m_legacy_hook_url };

    nlohmann::json build_fetch_patterns() const;
    bool is_vfs_request(const nlohmann::basic_json<>& message);
    void vfs_request_handler(const nlohmann::basic_json<>& message);
    void mime_doc_request_handler(const nlohmann::basic_json<>& message);
    void refuse_vfs_request(const nlohmann::basic_json<>& message, const std::string& reason);
    bool is_origin_permitted(const std::string& origin) const;
    std::vector<std::filesystem::path> readable_roots(bool external) const;
    std::filesystem::path path_from_url(const std::string& requestUrl);
    processed_hooks apply_user_webkit_hooks(const target_url& target) const;
    std::string inject_into_document_head(const std::string& original, const std::string& content) const;
    bool should_remap_theme_classes(const nlohmann::basic_json<>& message, const std::filesystem::path& local_file_path) const;
};
