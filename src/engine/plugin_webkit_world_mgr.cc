/**
 * ==================================================
 *   _____ _ _ _             _
 *  |     |_| | |___ ___ ___|_|_ _ _____
 *  | | | | | | | -_|   |   | | | |     |
 *  |_|_|_|_|_|___|_|_|_|_|_|_|___|_|_|_|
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

#include "millennium/ffi_binder.h"
#include "millennium/filesystem.h"
#include "millennium/http_hooks.h"
#include "millennium/plugin_webkit_world_mgr.h"
#include "millennium/plugin_webkit_store.h"
#include "millennium/logger.h"
#include "millennium/auth.h"
#include "millennium/url_parser.h"
#include "millennium/target_url.h"
#include <format>

webkit_world_mgr::webkit_world_mgr(std::shared_ptr<cdp_client> client, std::shared_ptr<plugin_manager> plugin_manager, std::shared_ptr<network_hook_ctl> network_hook_ctl,
                                   std::shared_ptr<plugin_webkit_store> plugin_webkit_store)
    : m_client(std::move(client)), m_plugin_manager(std::move(plugin_manager)), m_network_hook_ctl(std::move(network_hook_ctl)),
      m_plugin_webkit_store(std::move(plugin_webkit_store))
{
    initialize();
}

webkit_world_mgr::~webkit_world_mgr()
{
    m_shutdown.store(true, std::memory_order_release);

    /** unregister all event listeners to prevent new callbacks */
    for (int token : m_listener_tokens) {
        m_client->off(token);
    }

    logger.log("Successfully shut down webkit_world_mgr...");
}

void webkit_world_mgr::initialize()
{
    setup_event_listeners();

    const json discover_params = {
        { "discover", true }
    };

    try {
        m_client->send_host("Target.setDiscoverTargets", discover_params);
    } catch (const std::exception& e) {
        LOG_ERROR("webkit_world_mgr: failed to send setDiscoverTargets: {}", e.what());
    }
}


bool webkit_world_mgr::is_valid_target_url(const std::string& url) const
{
    return target_url(url).allows_webkit_injection(m_network_hook_ctl->get_hook_list());
}

bool webkit_world_mgr::is_steam_webkit_fetch_url(const std::string& url) const
{
    const target_url parsed(url);
    return parsed.is_steam_owned() && parsed.allows_webkit_injection(m_network_hook_ctl->get_hook_list());
}

void webkit_world_mgr::detach_session(const std::string& session_id)
{
    if (session_id.empty() || m_shutdown.load(std::memory_order_acquire) || !m_client->is_session_active(session_id)) {
        return;
    }
    try {
        (void)m_client->send_host("Target.detachFromTarget", json{ { "sessionId", session_id } }).get();
    } catch (const cdp_cancelled&) {
    } catch (const std::exception& e) {
        LOG_ERROR("webkit_world_mgr: failed to detach session {}: {}", session_id, e.what());
    }
}

std::string webkit_world_mgr::attach_to_target(const std::string& target_id, const std::string& url)
{
    if (m_shutdown.load(std::memory_order_acquire)) {
        return {};
    }
    {
        std::lock_guard<std::mutex> lock(m_targets_mutex);
        auto [it, inserted] = m_attached_targets.try_emplace(target_id, target_context{ "", "", {}, true });

        if (!inserted) {
            if (it->second.attaching || !it->second.session_id.empty()) {
                return {};
            }
            it->second.attaching = true;
        }
    }

    std::string session_id;
    try {
        const json attach_params = {
            { "targetId", target_id },
            { "flatten",  true      }
        };

        auto attach_result = m_client->send_host("Target.attachToTarget", attach_params).get();

        if (!attach_result.contains("sessionId") || !attach_result["sessionId"].is_string()) {
            LOG_ERROR("webkit_world_mgr: no valid sessionId in attachToTarget response for {}", target_id);
            std::lock_guard<std::mutex> lock(m_targets_mutex);
            auto it = m_attached_targets.find(target_id);
            if (it != m_attached_targets.end()) {
                it->second.attaching = false;
            }
            return {};
        }

        session_id = attach_result["sessionId"].get<std::string>();

        m_client->send_host("Runtime.enable", json::object(), session_id).get();
        m_client->send_host("Page.enable", json::object(), session_id).get();

        /** bypass CSP to allow dynamic imports from FTP server */
        const json disable_csp_params = {
            { "enabled", true }
        };
        m_client->send_host("Page.setBypassCSP", disable_csp_params, session_id).get();

        auto frame_tree_result = m_client->send_host("Page.getFrameTree", json::object(), session_id).get();

        if (!frame_tree_result.contains("frameTree") || !frame_tree_result["frameTree"].contains("frame")) {
            LOG_ERROR("webkit_world_mgr: invalid frameTree response for target {}", target_id);
            std::lock_guard<std::mutex> lock(m_targets_mutex);
            auto it = m_attached_targets.find(target_id);
            if (it != m_attached_targets.end()) {
                it->second.attaching = false;
            }
            return session_id;
        }

        const auto& frame = frame_tree_result["frameTree"]["frame"];
        std::string live_url = url;
        if (frame.contains("url") && frame["url"].is_string()) {
            const std::string frame_url = frame["url"].get<std::string>();
            if (target_url(frame_url).is_valid()) {
                live_url = frame_url;
            }
        }
        if (!is_valid_target_url(live_url)) {
            std::lock_guard<std::mutex> lock(m_targets_mutex);
            auto it = m_attached_targets.find(target_id);
            if (it != m_attached_targets.end()) {
                it->second.attaching = false;
            }
            return session_id;
        }

        /**
         * reload only if top level and steam owned. extern pages: steamdb, csstats, etc, may break on reloads.
         * it seems this reload interferes with some versions of CF turnstile.
         */
        const bool is_top_level = !frame.contains("parentId");
        const bool steam_fetch_eligible = is_steam_webkit_fetch_url(live_url);
        const bool can_reload = is_top_level && steam_fetch_eligible;
        bool fetch_enabled = false;

#ifdef __APPLE__
        /**
         * macOS CEF CDP bridge is bound to a single browser host, so root Fetch.enable does not
         * intercept independent WebKit targets (Store, Community, etc.). Enable Fetch per-session
         * only on Steam-owned targets that permit WebKit injection.
         */
        if (steam_fetch_eligible) {
            m_network_hook_ctl->enable_for_session(session_id);
            fetch_enabled = true;
        }
#endif

        {
            std::lock_guard<std::mutex> lock(m_targets_mutex);
            auto it = m_attached_targets.find(target_id);
            if (it == m_attached_targets.end()) return session_id;
            if (!m_client->is_session_active(session_id)) {
                m_attached_targets.erase(it);
                return {};
            }
            it->second = target_context{ session_id, "", {}, false, fetch_enabled };
        }
        expose_millennium_to_ctx(session_id, can_reload);
        return {};

    } catch (const cdp_cancelled&) {
        /** if the target died before we could attach, that's totally fine. */
        std::lock_guard<std::mutex> lock(m_targets_mutex);
        m_attached_targets.erase(target_id);
        return {};
    } catch (const std::exception& e) {
        LOG_ERROR("webkit_world_mgr: exception while attaching to target {}: {}", target_id, e.what());

        std::lock_guard<std::mutex> lock(m_targets_mutex);
        auto it = m_attached_targets.find(target_id);
        if (it != m_attached_targets.end()) {
            it->second.attaching = false;
        }
        return session_id;
    }
}

std::string webkit_world_mgr::compile_api_shim()
{
    constexpr const char* m_api_shim_script = R"(
/**
 * This file is auto-generated by Millennium
 * {0}
 */
console.log("%cMillennium%c loading webkit modules...", "background: white; color: black; padding: 2px 6px; border-radius: 6px;", "");

import('{1}')
.then(module => (new module.default).startBrowser([{2}], [{3}], [{4}], '{5}'))
.catch((error) => console.error("%cMillennium%c failed to load webkit modules.", "background: black; color: red; padding: 2px 6px; border-radius: 2px;", "", error));
)";

    const std::string m_ftp_url = m_network_hook_ctl->get_ftp_url();
    const std::vector<plugin_webkit_store::item> webkit_items = m_plugin_webkit_store->get();
    const std::vector<plugin_manager::plugin_t> plist = m_plugin_manager->get_enabled_plugins();

    const std::string modules = std::accumulate(webkit_items.begin(), webkit_items.end(), std::string{}, [m_ftp_url](auto acc, const auto& item)
    {
        if (item.format != plugin_manager::plugin_format::loose_files) return acc;
        if (!acc.empty()) acc += ",";
        return acc + std::format("\"{}\"", utils::url::get_url_from_path(m_ftp_url, item.abs_webkit_path.generic_string()));
    });

    const std::string plugins = std::accumulate(plist.begin(), plist.end(), std::string{}, [](auto acc, auto& p)
    {
        return acc + std::format("'{}',", p.plugin_name);
    });
    const std::string location = GET_GITHUB_URL_FROM_HERE();
    const std::string ftp_path = m_ftp_url + platform::get_millennium_preload_path();
    const std::string ftp_base = m_ftp_url + GetScrambledApiPathToken();

    return std::format(m_api_shim_script, location, ftp_path, plugins, modules, "", ftp_base);
}

void webkit_world_mgr::expose_millennium_to_ctx(const std::string& session_id, bool can_reload)
{
    try {
        /**
         * Expose binding for the whole target session so legacy/public-context
         * webkit shims can still reach backend FFI.
         */
        const json add_binding_params = {
            { "name", ffi_constants::binding_name }
        };
        m_client->send_host("Runtime.addBinding", add_binding_params, session_id).get();

        /** remove previously registered script for this session (if any) to avoid stacking */
        {
            std::string stale_script_id;
            {
                std::lock_guard<std::mutex> lock(m_targets_mutex);
                for (auto& [tid, ctx] : m_attached_targets) {
                    if (ctx.session_id == session_id && !ctx.script_id.empty()) {
                        stale_script_id = std::move(ctx.script_id);
                        ctx.script_id.clear();
                        break;
                    }
                }
            }
            if (!stale_script_id.empty()) {
                try {
                    m_client
                        ->send_host("Page.removeScriptToEvaluateOnNewDocument",
                                    json{
                                        { "identifier", stale_script_id }
                    },
                                    session_id)
                        .get();
                } catch (const cdp_cancelled&) {
                    throw;
                } catch (const std::exception& e) {
                    LOG_ERROR("webkit_world_mgr: failed to remove stale script: {}", e.what());
                }
            }
        }

        /** register script to run on every navigation (main world) */
        const json add_script_params = {
            { "source", this->compile_api_shim() }
        };
        auto script_result = m_client->send_host("Page.addScriptToEvaluateOnNewDocument", add_script_params, session_id).get();

        /** save script id so we can remove it later */
        if (script_result.contains("identifier")) {
            std::lock_guard<std::mutex> lock(m_targets_mutex);
            for (auto& [tid, ctx] : m_attached_targets) {
                if (ctx.session_id == session_id) {
                    ctx.script_id = script_result["identifier"].get<std::string>();
                    break;
                }
            }
        }

        expose_star_webkit_to_ctx(session_id, can_reload);

        if (can_reload) {
            /** reload page to apply CSP bypass and run script */
            m_client->send_host("Page.reload", json::object(), session_id).get();
            logger.log("webkit_world_mgr: reloaded page for session {} (top-level target)", session_id);
        } else {
            /** nested target - can't reload, just evaluate immediately (CSP bypass already applied) */
            const json evaluate_params = {
                { "expression", this->compile_api_shim() }
            };
            m_client->send_host("Runtime.evaluate", evaluate_params, session_id).get();
            logger.log("webkit_world_mgr: evaluated script in session {} (nested target, no reload)", session_id);
        }

    } catch (const cdp_cancelled&) {
        return;
    } catch (const std::exception& e) {
        LOG_ERROR("webkit_world_mgr: failed to expose millennium to session {}: {}", session_id, e.what());
    }
}

void webkit_world_mgr::target_create_hdlr(const json& params)
{
    if (!params.contains("targetInfo")) {
        LOG_ERROR("webkit_world_mgr: Target.targetCreated missing targetInfo");
        return;
    }

    const auto& target_info = params["targetInfo"];
    if (!target_info.contains("canAccessOpener") || !target_info.contains("url") || !target_info.contains("targetId")) return;
    if (target_info["canAccessOpener"].get<bool>()) return;

    std::string url = target_info["url"].get<std::string>();
    std::string target_id = target_info["targetId"].get<std::string>();

    if (!is_valid_target_url(url)) return;
    if (m_shutdown.load(std::memory_order_acquire)) return;
    {
        std::lock_guard<std::mutex> lock(m_inflight_mutex);
        if (m_attachments_in_flight.count(target_id)) {
            return;
        }
        m_attachments_in_flight.insert(target_id);
    }
    {
        if (m_shutdown.load(std::memory_order_acquire)) {
            std::lock_guard<std::mutex> lock(m_inflight_mutex);
            m_attachments_in_flight.erase(target_id);
            return;
        }
        const std::string uncommitted = attach_to_target(target_id, url);

        {
            std::lock_guard<std::mutex> lock(m_inflight_mutex);
            m_attachments_in_flight.erase(target_id);
        }
        detach_session(uncommitted);
    }
}

void webkit_world_mgr::target_destroy_hdlr(const json& params)
{
    if (!params.contains("targetId")) {
        LOG_ERROR("webkit_world_mgr: Target.targetDestroyed missing targetId");
        return;
    }

    std::string target_id = params["targetId"].get<std::string>();

    std::lock_guard<std::mutex> lock(m_targets_mutex);
    auto it = m_attached_targets.find(target_id);

    if (it != m_attached_targets.end()) {
        m_attached_targets.erase(it);
    }
}

void webkit_world_mgr::target_change_hdlr(const json& params)
{
    if (!params.contains("targetInfo") || !params["targetInfo"].contains("targetId")) {
        return;
    }

    const auto& target_info = params["targetInfo"];
    std::string target_id = target_info["targetId"].get<std::string>();
    std::string url;

    if (target_info.contains("canAccessOpener") && target_info["canAccessOpener"].get<bool>()) {
        return;
    }

    if (target_info.contains("url") && target_info["url"].is_string()) {
        url = target_info["url"].get<std::string>();
    }

    const bool valid_target = is_valid_target_url(url);
#ifdef __APPLE__
    const bool want_fetch = is_steam_webkit_fetch_url(url);
    std::string stale_session;
    {
        std::lock_guard<std::mutex> lock(m_targets_mutex);
        auto it = m_attached_targets.find(target_id);
        if (it != m_attached_targets.end() && !it->second.session_id.empty()) {
            if (!target_url(url).is_valid() || (valid_target && it->second.fetch_enabled == want_fetch)) {
                return;
            }
            stale_session = std::move(it->second.session_id);
            m_attached_targets.erase(it);
        }
    }
    detach_session(stale_session);
    if (!valid_target) return;
#else
    if (!valid_target) return;
    {
        std::lock_guard<std::mutex> lock(m_targets_mutex);
        auto it = m_attached_targets.find(target_id);
        if (it != m_attached_targets.end() && !it->second.session_id.empty()) {
            return;
        }
    }
#endif
    {
        std::lock_guard<std::mutex> lock(m_inflight_mutex);
        if (m_attachments_in_flight.count(target_id)) return;
        m_attachments_in_flight.insert(target_id);
    }

    if (m_shutdown.load(std::memory_order_acquire)) {
        std::lock_guard<std::mutex> lock(m_inflight_mutex);
        m_attachments_in_flight.erase(target_id);
        return;
    }
    {
        const std::string uncommitted = attach_to_target(target_id, url);

        {
            std::lock_guard<std::mutex> lock(m_inflight_mutex);
            m_attachments_in_flight.erase(target_id);
        }
        detach_session(uncommitted);
    }
}

void webkit_world_mgr::setup_event_listeners()
{
    m_listener_tokens.push_back(m_client->on("Target.targetCreated", std::bind(&webkit_world_mgr::target_create_hdlr, this, std::placeholders::_1)));
    m_listener_tokens.push_back(m_client->on("Target.targetDestroyed", std::bind(&webkit_world_mgr::target_destroy_hdlr, this, std::placeholders::_1)));
    m_listener_tokens.push_back(m_client->on("Target.detachedFromTarget", [this](const json& params)
    {
        if (!params.contains("sessionId") || !params["sessionId"].is_string()) return;
        const auto session = params["sessionId"].get<std::string>();
        std::lock_guard<std::mutex> lock(m_targets_mutex);
        for (auto it = m_attached_targets.begin(); it != m_attached_targets.end();) {
            if (it->second.session_id == session) it = m_attached_targets.erase(it);
            else ++it;
        }
    }));
    m_listener_tokens.push_back(m_client->on("Target.targetInfoChanged", std::bind(&webkit_world_mgr::target_change_hdlr, this, std::placeholders::_1)));
}

void webkit_world_mgr::expose_star_webkit_to_ctx(const std::string& session_id, bool can_reload)
{
    constexpr const char* m_api_shim_script = R"((async () => {{
try {{
    const _preload = await import('{}');
    await (new _preload.default).startBrowser([], [], [], '{}');
    const _r = await fetch('{}');
    const _s = await _r.text();
    (0, eval)(_s);
}} catch (e) {{
    console.error('%cMillennium%c webkit plugin {} failed to load', 'background:black;color:red;padding:2px 6px;border-radius:2px', '', e);
}}
}})();)";

    const auto webkit_items = m_plugin_webkit_store->get();
    const std::string ftp_url = m_network_hook_ctl->get_ftp_url();

    /** remove any previously registered isolated-world scripts for this session */
    {
        std::vector<std::string> stale_script_ids;
        {
            std::lock_guard<std::mutex> lock(m_targets_mutex);
            for (auto& [tid, ctx] : m_attached_targets) {
                if (ctx.session_id != session_id) continue;
                stale_script_ids = std::move(ctx.star_script_ids);
                ctx.star_script_ids.clear();
                break;
            }
        }
        for (const auto& sid : stale_script_ids) {
            try {
                m_client
                    ->send_host("Page.removeScriptToEvaluateOnNewDocument",
                                json{
                                    { "identifier", sid }
                },
                                session_id)
                    .get();
            } catch (const cdp_cancelled&) {
                throw;
            } catch (const std::exception& e) {
                LOG_ERROR("webkit_world_mgr: failed to remove stale script: {}", e.what());
            }
        }
    }

    /** lazy frame id, only needed for the non-reload (createIsolatedWorld) path */
    std::optional<std::string> cached_frame_id;

    const std::string preload_url = ftp_url + platform::get_millennium_preload_path();
    const std::string ftp_base = ftp_url + GetScrambledApiPathToken();

    for (const auto& item : webkit_items) {
        if (item.format != plugin_manager::plugin_format::star) continue;

        const std::string world_name = std::format("millennium-webkit-{}", item.plugin_name);
        const std::string webkit_url = std::format("{}star/{}/webkit.js", ftp_url, item.plugin_name);

        const std::string wrapper_script = std::format(m_api_shim_script, preload_url, ftp_base, webkit_url, item.plugin_name);

        if (can_reload) {
            try {
                const json add_params = {
                    { "source",    wrapper_script },
                    { "worldName", world_name     }
                };
                auto result = m_client->send_host("Page.addScriptToEvaluateOnNewDocument", add_params, session_id).get();

                if (result.contains("identifier") && result["identifier"].is_string()) {
                    std::lock_guard<std::mutex> lock(m_targets_mutex);
                    for (auto& [tid, ctx] : m_attached_targets) {
                        if (ctx.session_id == session_id) {
                            ctx.star_script_ids.push_back(result["identifier"].get<std::string>());
                            break;
                        }
                    }
                }
                logger.log("webkit_world_mgr: registered isolated world '{}' for session {}", world_name, session_id);
            } catch (const cdp_cancelled&) {
                throw;
            } catch (const std::exception& e) {
                LOG_ERROR("webkit_world_mgr: failed to register isolated world '{}': {}", world_name, e.what());
            }
        } else {
            try {
                if (!cached_frame_id.has_value()) {
                    auto ft = m_client->send_host("Page.getFrameTree", json::object(), session_id).get();
                    cached_frame_id = ft["frameTree"]["frame"]["id"].get<std::string>();
                }

                const json create_params = {
                    { "frameId",              *cached_frame_id },
                    { "worldName",            world_name       },
                    { "grantUniversalAccess", false            }
                };
                auto world_result = m_client->send_host("Page.createIsolatedWorld", create_params, session_id).get();
                const int ctx_id = world_result["executionContextId"].get<int>();

                const json eval_params = {
                    { "expression", wrapper_script },
                    { "contextId",  ctx_id         }
                };
                m_client->send_host("Runtime.evaluate", eval_params, session_id).get();
                logger.log("webkit_world_mgr: created isolated world '{}' (ctx {}) for session {}", world_name, ctx_id, session_id);
            } catch (const cdp_cancelled&) {
                throw;
            } catch (const std::exception& e) {
                LOG_ERROR("webkit_world_mgr: failed to create isolated world '{}': {}", world_name, e.what());
            }
        }
    }
}
