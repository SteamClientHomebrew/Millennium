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
#include "millennium/ffi_access.h"
#include "millennium/vfs_access.h"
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
        auto [it, inserted] = m_attached_targets.try_emplace(target_id, target_context{ "", {}, true });

        if (!inserted) {
            if (it->second.attaching || !it->second.session_id.empty()) {
                return {};
            }
            it->second.attaching = true;
        }
    }

    /** set while the session isn't tracked in m_attached_targets, so the caller can detach it */
    std::string uncommitted;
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

        const std::string session_id = attach_result["sessionId"].get<std::string>();
        uncommitted = session_id;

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
        const bool is_steam_page = target_url(live_url).is_steam_owned();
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
            it->second = target_context{ session_id, {}, false, fetch_enabled };
            uncommitted.clear();
        }
        expose_millennium_to_ctx(session_id, can_reload, is_steam_page);

        const auto target = m_client->send_host("Target.getTargetInfo", { { "targetId", target_id } }).get();
        const std::string current_url = target.at("targetInfo").value("url", url);
        if (is_valid_target_url(current_url) && !target_url(current_url).is_steam_owned()) {
            m_network_hook_ctl->permit_page(current_url);
            expose_plugins_to_website(target_id, current_url);
        }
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
        return uncommitted;
    }
}

std::string webkit_world_mgr::compile_domain_guard(const json& domains)
{
    return std::format("{}.some((domain) => location.hostname === domain || location.hostname.endsWith('.' + domain))", domains.dump());
}

std::string webkit_world_mgr::compile_steam_guard()
{
    json domains = json::array();
    for (const char* domain : k_steam_tlds) domains.push_back(domain);

    return std::format("{} && !{}", compile_domain_guard(domains), compile_domain_guard(json::array({ k_steam_checkout })));
}

std::string webkit_world_mgr::compile_origin_guard(const std::string& origin)
{
    return std::format("location.origin === {}", json(origin).dump());
}

std::string webkit_world_mgr::compile_api_shim(const std::string& guard, shim_scope scope)
{
    constexpr const char* m_api_shim_script = R"(
/**
 * This file is auto-generated by Millennium
 * {0}
 */
(() => {{
if (!({6})) {{
    {7}
    return;
}}
if (globalThis.__millennium_webkit_started__) return;
globalThis.__millennium_webkit_started__ = true;

console.log("%cMillennium%c loading webkit modules...", "background: white; color: black; padding: 2px 6px; border-radius: 6px;", "");

import('{1}')
.then(module => (new module.default).startBrowser([{2}], [{3}], [{4}], '{5}'))
.catch((error) => console.error("%cMillennium%c failed to load webkit modules.", "background: black; color: red; padding: 2px 6px; border-radius: 2px;", "", error));
}})();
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
    const std::string hide_binding = scope != shim_scope::page ? "" : std::format("delete globalThis.{};", ffi_constants::binding_name);

    return std::format(m_api_shim_script, location, ftp_path, plugins, scope == shim_scope::page ? modules : "", scope == shim_scope::isolated ? modules : "", ftp_base, guard, hide_binding);
}

std::string webkit_world_mgr::compile_star_shim(const std::string& guard, const std::string& plugin_name)
{
    constexpr const char* m_api_shim_script = R"((async () => {{
if (!({4}) || globalThis.__millennium_webkit_started__) return;
globalThis.__millennium_webkit_started__ = true;
try {{
    const _preload = await import('{0}');
    await (new _preload.default).startBrowser([], [], [], '{1}');
    const _r = await fetch('{2}');
    const _s = await _r.text();
    (0, eval)(_s);
}} catch (e) {{
    console.error('%cMillennium%c webkit plugin {3} failed to load', 'background:black;color:red;padding:2px 6px;border-radius:2px', '', e);
}}
}})();)";

    const std::string ftp_url = m_network_hook_ctl->get_ftp_url();
    const std::string preload_url = ftp_url + platform::get_millennium_preload_path();
    const std::string ftp_base = ftp_url + GetScrambledApiPathToken();
    const std::string webkit_url = std::format("{}star/{}/webkit.js", ftp_url, plugin_name);

    return std::format(m_api_shim_script, preload_url, ftp_base, webkit_url, plugin_name, guard);
}

void webkit_world_mgr::expose_millennium_to_ctx(const std::string& session_id, bool can_reload, bool is_steam_page)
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

        const std::string steam_guard = compile_steam_guard();
        const std::string api_shim = compile_api_shim(steam_guard, shim_scope::page);

        /** register script to run on every navigation (main world) */
        const json add_script_params = {
            { "source", api_shim }
        };
        m_client->send_host("Page.addScriptToEvaluateOnNewDocument", add_script_params, session_id).get();

        const std::string checkout_guard = compile_domain_guard(json::array({ k_steam_checkout }));
        run_in_isolated_world(session_id, "checkout", compile_api_shim(checkout_guard, shim_scope::styles_only), false);

        for (const auto& item : m_plugin_webkit_store->get()) {
            if (item.format != plugin_manager::plugin_format::star) continue;
            run_in_isolated_world(session_id, item.plugin_name, compile_star_shim(steam_guard, item.plugin_name), is_steam_page && !can_reload);
        }

        if (can_reload) {
            /** reload page to apply CSP bypass and run script */
            m_client->send_host("Page.reload", json::object(), session_id).get();
            logger.log("webkit_world_mgr: reloaded page for session {} (top-level target)", session_id);
        } else if (is_steam_page) {
            /** nested target - can't reload, just evaluate immediately (CSP bypass already applied) */
            const json evaluate_params = {
                { "expression", api_shim }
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

void webkit_world_mgr::expose_plugins_to_website(const std::string& target_id, const std::string& url)
{
    const std::string origin = vfs_access::origin_of(url);
    std::string session_id;
    {
        std::lock_guard<std::mutex> lock(m_targets_mutex);
        const auto it = m_attached_targets.find(target_id);
        if (it == m_attached_targets.end() || it->second.session_id.empty()) return;
        if (!it->second.website_origins.insert(origin).second) return;
        session_id = it->second.session_id;
    }

    try {
        const std::string guard = compile_origin_guard(origin);
        run_in_isolated_world(session_id, "shared", compile_api_shim(guard, shim_scope::isolated), true);

        for (const auto& item : m_plugin_webkit_store->get()) {
            if (item.format != plugin_manager::plugin_format::star) continue;
            run_in_isolated_world(session_id, item.plugin_name, compile_star_shim(guard, item.plugin_name), true);
        }
    } catch (const cdp_cancelled&) {
        return;
    }
}

void webkit_world_mgr::run_in_isolated_world(const std::string& session_id, const std::string& name, const std::string& script, bool run_now)
{
    const std::string world_name = ffi_access::world_name(name);
    try {
        const json add_params = {
            { "source",    script     },
            { "worldName", world_name }
        };
        m_client->send_host("Page.addScriptToEvaluateOnNewDocument", add_params, session_id).get();
        if (!run_now) return;

        const auto frame_tree = m_client->send_host("Page.getFrameTree", json::object(), session_id).get();
        const json create_params = {
            { "frameId",              frame_tree["frameTree"]["frame"]["id"] },
            { "worldName",            world_name                             },
            { "grantUniversalAccess", false                                  }
        };
        const auto world = m_client->send_host("Page.createIsolatedWorld", create_params, session_id).get();
        const json eval_params = {
            { "expression", script                       },
            { "contextId",  world["executionContextId"] }
        };
        m_client->send_host("Runtime.evaluate", eval_params, session_id).get();
    } catch (const cdp_cancelled&) {
        throw;
    } catch (const std::exception& e) {
        LOG_ERROR("webkit_world_mgr: failed to run '{}' in an isolated world: {}", name, e.what());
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
    m_network_hook_ctl->permit_page(url);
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
#endif
    if (!valid_target) return;
    m_network_hook_ctl->permit_page(url);
    bool is_attached = false;
    {
        std::lock_guard<std::mutex> lock(m_targets_mutex);
        auto it = m_attached_targets.find(target_id);
        is_attached = it != m_attached_targets.end() && !it->second.session_id.empty();
    }
    if (is_attached) {
        if (!target_url(url).is_steam_owned()) expose_plugins_to_website(target_id, url);
        return;
    }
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
