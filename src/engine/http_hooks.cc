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

#include "millennium/filesystem.h"
#include "millennium/http_hooks.h"
#include "millennium/auth.h"
#include "millennium/core_ipc.h"
#include "millennium/encoding.h"
#include "millennium/logger.h"
#include "millennium/mime_types.h"
#include "millennium/url_parser.h"
#include "millennium/virtfs.h"
#include "millennium/types.h"
#include "millennium/target_url.h"
#include "millennium/vfs_access.h"

#include <nlohmann/json_fwd.hpp>
#include <thread>

std::atomic<unsigned long long> g_hookedModuleId{ 0 };

namespace
{
std::optional<std::string> session_id_from(const nlohmann::basic_json<>& message)
{
    auto it = message.find("sessionId");
    if (it != message.end() && it->is_string()) {
        const auto& session = it->get_ref<const std::string&>();
        if (!session.empty()) return session;
    }
    return std::nullopt;
}
} // namespace

json make_headers(const std::vector<std::pair<std::string, std::string>>& headers)
{
    json j_headers = json::array();
    for (const auto& header : headers) {
        j_headers.push_back({
            { "name",  header.first  },
            { "value", header.second }
        });
    }
    return j_headers;
}

void network_hook_ctl::register_virtual_resource(const std::string& url, std::function<std::string()> producer)
{
    std::unique_lock lock(m_virtual_res_mtx);
    m_virtual_resources[url] = std::move(producer);
}

void network_hook_ctl::unregister_virtual_resource(const std::string& url)
{
    std::unique_lock lock(m_virtual_res_mtx);
    m_virtual_resources.erase(url);
}

std::vector<network_hook_ctl::hook_item> network_hook_ctl::get_hook_list() const
{
    std::shared_lock<std::shared_mutex> lock(m_hook_list_mtx);
    return m_hook_list_ptr ? *m_hook_list_ptr : std::vector<hook_item>();
}

unsigned long long network_hook_ctl::add_hook(const hook_t& hook)
{
    std::unique_lock<std::shared_mutex> lock(m_hook_list_mtx);
    hook_item item{ hook, g_hookedModuleId.fetch_add(1) };

    if (m_hook_list_ptr) {
        m_hook_list_ptr->push_back(item);
    }

    return item.id;
}

bool network_hook_ctl::remove_hook(unsigned long long moduleId)
{
    std::unique_lock<std::shared_mutex> lock(m_hook_list_mtx);
    if (!m_hook_list_ptr) return false;

    size_t originalSize = m_hook_list_ptr->size();
    auto newEnd = std::remove_if(m_hook_list_ptr->begin(), m_hook_list_ptr->end(), [moduleId](const hook_item& hook)
    {
        return hook.id == moduleId;
    });
    m_hook_list_ptr->erase(newEnd, m_hook_list_ptr->end());
    return m_hook_list_ptr->size() < originalSize;
}

std::vector<unsigned long long> network_hook_ctl::replace_hooks(const std::vector<unsigned long long>& old_ids, std::vector<hook_t> hooks)
{
    std::unique_lock<std::shared_mutex> lock(m_hook_list_mtx);
    if (!m_hook_list_ptr) return {};

    std::erase_if(*m_hook_list_ptr, [&old_ids](const hook_item& item)
    {
        return std::find(old_ids.begin(), old_ids.end(), item.id) != old_ids.end();
    });

    std::vector<unsigned long long> new_ids;
    std::vector<hook_item> items;
    for (auto& hook : hooks) {
        new_ids.push_back(g_hookedModuleId.fetch_add(1));
        items.push_back({ std::move(hook), new_ids.back() });
    }
    m_hook_list_ptr->insert(m_hook_list_ptr->begin(), std::make_move_iterator(items.begin()), std::make_move_iterator(items.end()));
    return new_ids;
}

bool network_hook_ctl::is_vfs_request(const nlohmann::basic_json<>& message)
{
    return std::any_of(std::begin(m_ftpUrls), std::end(m_ftpUrls), [&](const auto& url)
    {
        /** check if requested url is a virtual fetch */
        return message["request"]["url"].get_ref<const std::string&>().starts_with(url);
    });
}

std::filesystem::path network_hook_ctl::path_from_url(const std::string& requestUrl)
{
    std::string_view url(requestUrl);

    std::string_view themes_prefix(m_themes_url);
    if (url.starts_with(themes_prefix)) {
        std::string relativePath = std::string(url.substr(themes_prefix.size()));
        if (auto q = relativePath.find('?'); q != std::string::npos) {
            relativePath = relativePath.substr(0, q);
        }
        return platform::get_millennium_path() / "themes" / platform::path_from_utf8(utils::url::decode_url(relativePath));
    }

    for (std::string_view addr : m_ftpUrls) {
        if (url.starts_with(addr)) {
            return utils::url::get_path_from_url(std::string(url.substr(addr.size())));
        }
    }
    return utils::url::get_path_from_url(requestUrl);
}

static std::string get_request_origin(const nlohmann::basic_json<>& message)
{
    const auto& request = message["request"];
    if (!request.contains("headers") || !request["headers"].is_object()) return {};

    for (const auto& [name, value] : request["headers"].items()) {
        std::string lowered = name;
        std::transform(lowered.begin(), lowered.end(), lowered.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        if (lowered == "origin" && value.is_string()) return value.get<std::string>();
    }
    return {};
}

void network_hook_ctl::permit_page(const std::string& url)
{
    const std::string origin = vfs_access::origin_of(url);
    if (origin.empty() || is_origin_permitted(origin)) return;

    std::unique_lock lock(m_permitted_pages_mtx);
    m_permitted_pages[origin] = url;
}

bool network_hook_ctl::is_origin_permitted(const std::string& origin) const
{
    if (target_url(origin).is_steam_owned()) return true;

    const auto hooks = get_hook_list();
    if (target_url(origin + "/").allows_webkit_injection(hooks)) return true;

    std::shared_lock lock(m_permitted_pages_mtx);
    const auto it = m_permitted_pages.find(origin);
    return it != m_permitted_pages.end() && target_url(it->second).allows_webkit_injection(hooks);
}

std::vector<std::filesystem::path> network_hook_ctl::readable_roots(bool external) const
{
    std::vector<std::filesystem::path> roots;
    for (const auto& plugin : m_plugin_manager->get_enabled_plugins()) {
        if (plugin.format == plugin_manager::plugin_format::star) continue;
        roots.push_back(external ? plugin.plugin_frontend_dir.parent_path() : plugin.plugin_base_dir);
    }
    return roots;
}

void network_hook_ctl::refuse_vfs_request(const nlohmann::basic_json<>& message, const std::string& reason)
{
    const json params = {
        { "responseCode",   http_code::FORBIDDEN },
        { "requestId",      message["requestId"] },
        { "responsePhrase", reason               }
    };
    m_cdp->send_host("Fetch.fulfillRequest", params, session_id_from(message));
}

void network_hook_ctl::vfs_request_handler(const nlohmann::basic_json<>& message)
{
    const std::string origin = get_request_origin(message);
    if (!origin.empty() && !is_origin_permitted(origin)) {
        refuse_vfs_request(message, "millennium doesn't serve this page");
        return;
    }

    std::string fileContent;
    mime::file_type fileType = mime::file_type::UNKNOWN;

    http_code responseCode = http_code::OK;
    std::string responseMessage = "OK millennium";

    const std::string strRequestFile = message["request"]["url"];

    /** Handle packed plugin virtual resources */
    {
        std::shared_lock lock(m_virtual_res_mtx);
        auto it = m_virtual_resources.find(strRequestFile);
        if (it != m_virtual_resources.end()) {
            try {
                fileType = mime::file_type::JS;
                fileContent = Base64Encode(it->second());
            } catch (const std::exception& ex) {
                LOG_ERROR("virtual resource '{}' producer threw: {}", strRequestFile, ex.what());
            } catch (...) {
                LOG_ERROR("virtual resource '{}' producer threw unknown exception", strRequestFile);
            }
        }
    }

    /** Handle internal virtual FS request (pull virtfs from memory) */
    if (fileContent.empty()) {
        auto it = INTERNAL_FTP_CALL_DATA.find(strRequestFile);
        if (it != INTERNAL_FTP_CALL_DATA.end()) {
            fileType = mime::file_type::JS;
            fileContent = Base64Encode(it->second());
        }
    }

    /** Handle normal disk request */
    if (fileContent.empty()) {
        const std::filesystem::path requestedPath = this->path_from_url(strRequestFile);

        const bool external = !origin.empty() && !target_url(origin).is_steam_owned();
        std::optional<std::filesystem::path> allowedPath;

        if (!external) allowedPath = vfs_access::confine(requestedPath, { platform::get_millennium_path() / "themes" });
        if (!allowedPath) {
            allowedPath = vfs_access::confine(requestedPath, this->readable_roots(external));
        }
        if (!allowedPath) {
            logger.warn("refused to serve '{}': not in the themes folder or an enabled plugin", strRequestFile);
            refuse_vfs_request(message, "millennium doesn't serve this path");
            return;
        }

        const std::filesystem::path& localFilePath = *allowedPath;
        std::ifstream localFileStream(localFilePath);

        bool bFailedRead = !localFileStream.is_open();
        if (bFailedRead) {
            responseCode = http_code::NOT_FOUND;
            responseMessage = "millennium couldn't read the file";
        }

        fileType = mime::get_file_type(localFilePath);

        if (is_bin_file(fileType)) {
            try {
                fileContent = Base64Encode(platform::read_file_bytes(localFilePath));
            } catch (const std::exception& error) {
                LOG_ERROR("Failed to read file bytes from disk: {}", error.what());
                bFailedRead = true; /** force fail even if the file exists. */
            }
        } else {
            std::string text((std::istreambuf_iterator<char>(localFileStream)), std::istreambuf_iterator<char>());
            if (fileType == mime::file_type::CSS && !text.empty() && this->should_remap_theme_classes(message, localFilePath)) {
                theme_class_remapper::stats counters;
                text = m_class_remapper->rewrite(text, &counters);
                if (counters.remapped || counters.expanded) {
                    logger.log("theme class remapper: {} remapped, {} expanded, {} unmapped in {}", counters.remapped, counters.expanded, counters.unmapped, platform::path_to_utf8(localFilePath.filename()));
                }
            }
            if (fileType == mime::file_type::JS && !text.empty() && this->should_remap_theme_classes(message, localFilePath)) {
                theme_class_remapper::stats counters;
                const bool is_plugin_frontend = platform::path_to_utf8(localFilePath).ends_with("/.millennium/Dist/index.js");
                text = m_class_remapper->rewrite_script(text, &counters, !is_plugin_frontend);
                if (counters.remapped || counters.unmapped) {
                    logger.log("theme class remapper: {} remapped, {} unmapped in {}", counters.remapped, counters.unmapped, platform::path_to_utf8(localFilePath.filename()));
                }
            }
            fileContent = Base64Encode(text);
        }
    }

    std::vector<std::pair<std::string, std::string>> defaultHeaders = {
        { "Content-Type", mime::get_mime_str(fileType).data() }
    };

    if (!origin.empty()) {
        defaultHeaders.push_back({ "Access-Control-Allow-Origin", origin });
        defaultHeaders.push_back({ "Vary", "Origin" });
    }

    json headers = make_headers(defaultHeaders);

    const json params = {
        { "responseCode",    responseCode         },
        { "requestId",       message["requestId"] },
        { "responseHeaders", headers              },
        { "responsePhrase",  responseMessage      },
        { "body",            fileContent          }
    };

    m_cdp->send_host("Fetch.fulfillRequest", params, session_id_from(message));
}

void network_hook_ctl::mime_doc_request_handler(const nlohmann::basic_json<>& message)
{
    const auto session_id = session_id_from(message);
    const std::string requestId = message.value("requestId", std::string{});
    const std::string requestUrl = message["request"]["url"].get<std::string>();

    const nlohmann::json params = {
        { "requestId", message["requestId"] }
    };

    const std::string resourceType = message.value("resourceType", std::string{});
    if (resourceType != "Document") {
        m_cdp->send_host("Fetch.continueResponse", params, session_id);
        return;
    }

    if (!message.contains("responseStatusCode")) {
        if (message.contains("responseErrorReason")) {
            m_cdp->send_host("Fetch.continueResponse", params, session_id);
        } else {
            m_cdp->send_host("Fetch.continueRequest", params, session_id);
        }
        return;
    }

    const http_code statusCode = message["responseStatusCode"].get<http_code>();

    /** check if the request URL is a do-not-hook URL. */
    target_url target(requestUrl);
    if (!target.is_safe_for_network_hooks()) {
        m_cdp->send_host("Fetch.continueResponse", params, session_id);
        return;
    }

    const auto redirect_codes = { http_code::SEE_OTHER, http_code::MOVED_PERMANENTLY, http_code::FOUND, http_code::TEMPORARY_REDIRECT, http_code::PERMANENT_REDIRECT };

    for (const auto& code : redirect_codes) {
        if (statusCode == code) {
            m_cdp->send_host("Fetch.continueResponse", params, session_id);
            return;
        }
    }

    const processed_hooks hooks = apply_user_webkit_hooks(target);
    if (hooks.empty()) {
        m_cdp->send_host("Fetch.continueResponse", params, session_id);
        return;
    }

    std::string decodedBody;
    try {
        auto response = m_cdp->send_host("Fetch.getResponseBody", params, session_id).get();
        std::string responseBody = response.value("body", std::string{});
        const bool isBase64 = response.value("base64Encoded", false);
        decodedBody = isBase64 ? Base64Decode(responseBody) : responseBody;
    } catch (const cdp_cancelled&) {
        throw;
    } catch (const std::exception& ex) {
        LOG_ERROR("Fetch.getResponseBody failed for '{}': {}", requestUrl, ex.what());
        m_cdp->send_host("Fetch.continueResponse", params, session_id);
        return;
    }

    if (requestUrl.empty() || decodedBody.empty()) {
        m_cdp->send_host("Fetch.continueResponse", params, session_id);
        return;
    }

    const std::string patchedContent = inject_into_document_head(decodedBody, hooks.preloads() + hooks.css() + hooks.scripts());
    const std::string responseMessage = message.value("responseStatusText", std::string{ "OK" });
    nlohmann::json responseHeaders = message.value("responseHeaders", nlohmann::json::array());

    const json fullfillParams = {
        { "requestId",       requestId                                        },
        { "responseCode",    statusCode                                       },
        { "responseHeaders", responseHeaders                                  },
        { "responsePhrase",  responseMessage.empty() ? "OK" : responseMessage },
        { "body",            Base64Encode(patchedContent)                     }
    };

    m_cdp->send_host("Fetch.fulfillRequest", fullfillParams, session_id);
}

network_hook_ctl::processed_hooks network_hook_ctl::apply_user_webkit_hooks(const target_url& target) const
{
    processed_hooks result;
    auto hookList = get_hook_list();
    bool anyHookMatched = false;
    bool safe_for_js = target.is_safe_for_js();

    for (const auto& hook : hookList) {
        if (!std::regex_match(target.raw_url(), hook.hook.url_pattern)) continue;
        
        if (hook.hook.type == TagTypes::JAVASCRIPT && !safe_for_js) {
            continue;
        }

        anyHookMatched = true;

        if (hook.hook.type == TagTypes::STYLESHEET)
            result.add_stylesheet(m_themes_url + utils::url::plat_encode_url(hook.hook.path));
        else if (hook.hook.type == TagTypes::JAVASCRIPT)
            result.add_script_module(m_themes_url + utils::url::plat_encode_url(hook.hook.path));
    }

    if (anyHookMatched && m_dynamic_css_provider) {
        const auto [rootColors, sliderCss] = m_dynamic_css_provider();
        if (!rootColors.empty()) result.add_inline_style("RootColors", rootColors);
        if (!sliderCss.empty()) result.add_inline_style("MillenniumSliderConditions", sliderCss);
    }

    return result;
}

std::string network_hook_ctl::inject_into_document_head(const std::string& original, const std::string& content) const
{
    const size_t headPos = original.find("</head>");
    if (headPos == std::string::npos) {
        logger.warn("Failed to find </head> in document.");
        return original;
    }
    return original.substr(0, headPos) + content + original.substr(headPos);
}

void network_hook_ctl::set_dynamic_css_provider(std::function<std::pair<std::string, std::string>()> provider)
{
    m_dynamic_css_provider = std::move(provider);
}

nlohmann::json network_hook_ctl::build_fetch_patterns() const
{
    const auto hooks = { this->m_ftp_url, this->m_themes_url, this->m_legacy_hook_url, this->m_legacy_virt_js_url, this->m_legacy_virt_css_url };

    nlohmann::json patterns = nlohmann::json::array();
    for (const auto& hook : hooks) {
        patterns.push_back({
            { "urlPattern", std::format("{}*", hook) },
            { "requestStage", "Request" }
        });
    }

    patterns.push_back({
        { "urlPattern", std::format("https://{}/*", k_steam_loopback) },
        { "resourceType", "Document" },
        { "requestStage", "Response" }
    });
    for (const auto* tld : k_steam_tlds) {
        patterns.push_back({
            { "urlPattern", std::format("https://*.{}/*", tld) },
            { "resourceType", "Document" },
            { "requestStage", "Response" }
        });
        patterns.push_back({
            { "urlPattern", std::format("https://{}/*", tld) },
            { "resourceType", "Document" },
            { "requestStage", "Response" }
        });
    }

    return patterns;
}

void network_hook_ctl::enable_for_session(const std::string& session_id)
{
    if (!m_cdp || session_id.empty()) return;

    const auto params = nlohmann::json::object({
        { "patterns", build_fetch_patterns() }
    });

    try {
        (void)m_cdp->send_host("Fetch.enable", params, session_id).get();
    } catch (const cdp_cancelled&) {
        throw;
    } catch (const std::exception& e) {
        LOG_ERROR("Exception calling Fetch.enable for session {}: {}", session_id, e.what());
        throw;
    } catch (...) {
        LOG_ERROR("Unknown exception calling Fetch.enable for session {}", session_id);
        throw;
    }
}

void network_hook_ctl::init()
{
    m_cdp->on("Fetch.requestPaused", [this](const nlohmann::json& message)
    {
        try {
            const std::string requestUrl = message["request"]["url"].get<std::string>();

            if (this->is_vfs_request(message)) {
                this->vfs_request_handler(message);
                return;
            }

            this->mime_doc_request_handler(message);
        } catch (const cdp_cancelled&) {
            return;
        } catch (const std::exception& ex) {
            LOG_ERROR(ex.what());
            if (message.contains("requestId")) {
                const auto session_id = session_id_from(message);
                const nlohmann::json resume = {
                    { "requestId", message["requestId"] }
                };
                const char* method = (message.contains("responseStatusCode") || message.contains("responseErrorReason")) ? "Fetch.continueResponse" : "Fetch.continueRequest";
                m_cdp->send_host(method, resume, session_id);
            }
        }
    });

    const auto params = nlohmann::json::object({
        { "patterns", build_fetch_patterns() }
    });

    try {
        m_cdp->send_host("Fetch.enable", params);
    } catch (const std::exception& e) {
        LOG_ERROR("Exception calling Fetch.enable in HttpHookManager::init(): {}", e.what());
    } catch (...) {
        LOG_ERROR("Unknown exception calling Fetch.enable in HttpHookManager::init()");
    }
}

void network_hook_ctl::shutdown()
{
    if (m_shutdown.exchange(true)) {
        logger.log("HttpHookManager::shutdown() called more than once, ignoring.");
        return;
    }

    if (m_thread_pool) {
        m_thread_pool->shutdown();
    }
    logger.log("Successfully shut down network_hook_ctl...");
}

network_hook_ctl::network_hook_ctl(std::shared_ptr<plugin_manager> plugin_manager)
    : m_plugin_manager(std::move(plugin_manager)), m_thread_pool(std::make_unique<thread_pool>(std::thread::hardware_concurrency())),
      m_hook_list_ptr(std::make_shared<std::vector<hook_item>>())
{
    m_class_remapper = std::make_unique<theme_class_remapper>(
        []()
    {
        const auto entry = INTERNAL_FTP_CALL_DATA.find(std::format("https://millennium.ftp/{}/theme-class-map.json", GetScrambledApiPathToken()));
        return entry == INTERNAL_FTP_CALL_DATA.end() ? std::string{} : entry->second();
    },
        []() { return theme_class_remapper::scan_steam_ui(platform::get_steam_path() / "steamui"); });
}

bool network_hook_ctl::should_remap_theme_classes(const nlohmann::basic_json<>& message, const std::filesystem::path& local_file_path) const
{
    if (std::getenv("MILLENNIUM_DISABLE_THEME_CLASS_REMAP")) return false;
    if (!m_class_remapper) return false;

    static std::once_flag status_logged;
    std::call_once(status_logged, [this]() { logger.log("theme class remapper: {}", m_class_remapper->status()); });
    if (!m_class_remapper->active()) return false;

    const std::string relative = platform::path_to_utf8(local_file_path.lexically_relative(platform::get_millennium_path() / "themes"));
    const bool in_themes = !relative.empty() && !relative.starts_with("..");
    const bool is_plugin_frontend = platform::path_to_utf8(local_file_path).ends_with("/.millennium/Dist/index.js");
    if (!in_themes && !is_plugin_frontend) return false;

    const auto& request = message["request"];
    if (request.contains("headers") && request["headers"].is_object()) {
        for (const auto& [name, value] : request["headers"].items()) {
            std::string lowered = name;
            std::transform(lowered.begin(), lowered.end(), lowered.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            if (lowered != "referer" || !value.is_string()) continue;

            const std::string referer = value.get<std::string>();
            const size_t scheme_end = referer.find("://");
            if (scheme_end == std::string::npos) break;
            const size_t host_begin = scheme_end + 3;
            const size_t host_end = referer.find_first_of("/:?#", host_begin);
            const std::string host = referer.substr(host_begin, host_end == std::string::npos ? std::string::npos : host_end - host_begin);

            for (const auto* tld : k_steam_tlds) {
                const std::string suffix = std::format(".{}", tld);
                if (host == tld || (host.size() > suffix.size() && host.compare(host.size() - suffix.size(), suffix.size(), suffix) == 0)) return false;
            }
            break;
        }
    }

    return true;
}

network_hook_ctl::~network_hook_ctl()
{
    this->shutdown();
}

void network_hook_ctl::set_cdp_client(std::shared_ptr<cdp_client> cdp)
{
    m_cdp = std::move(cdp);
}

std::string get_cdp_isolated_ctx_script()
{
    return R"(!function(){"use strict";const i="__millennium_cdp_proxy__";window.__millennium_isolated_ctx__={handleResponse:function(n,o,l){void 0!==l?window[i](JSON.stringify({action:"relay_error",callbackId:n,error:l})):window[i](JSON.stringify({action:"relay",callbackId:n,result:o}))}}}();)";
}
