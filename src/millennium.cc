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

#include "head/default_cfg.h"

#include "millennium/health_check.h"
#include "millennium/plugin_loader.h"
#include "millennium/logger.h"
#include "millennium/millennium_updater.h"
#include "millennium/millennium.h"
#include "mep/mep_hooks.h"

#include <system_error>

std::unique_ptr<millennium> g_millennium;

millennium::millennium() : m_mep_server(m_mep_router)
{
    m_plugin_manager = std::make_shared<plugin_manager>();
    m_millennium_updater = std::make_shared<millennium_updater>();
    m_plugin_loader = std::make_shared<plugin_loader>(m_plugin_manager, m_millennium_updater);

    mep::register_mep_handlers(m_mep_router, m_plugin_loader);

    m_millennium_updater->win32_update_legacy_shims();
    this->check_for_updates();
    m_millennium_updater->cleanup();
}

std::shared_ptr<plugin_loader> millennium::get_plugin_loader()
{
    return this->m_plugin_loader;
}

void millennium::check_for_updates()
{
    try {
        m_millennium_updater->check_for_updates();

        const auto update = m_millennium_updater->has_any_updates();
        const bool should_auto_install = CONFIG.get({ "general", "onMillenniumUpdate" }, head::on_millennium_update::AUTO_INSTALL) == head::on_millennium_update::AUTO_INSTALL;

        if (!update["hasUpdate"]) {
            logger.log("No Millennium updates available.");
            return;
        }

        const std::string new_version = update.value("newVersion", nlohmann::json::object()).value("tag_name", std::string("unknown"));

        if (!should_auto_install) {
            logger.log("Millennium update available to version {}. Auto-install is disabled, please update manually.", new_version);
            return;
        }

        if (update["platformRelease"].is_null()) {
            LOG_ERROR("No platform-specific release asset found for Millennium {}. Cannot auto-update.", new_version);
            return;
        }

        const std::string download_url = update["platformRelease"]["browser_download_url"];
        const size_t download_size = update["platformRelease"]["size"].get<size_t>();

        logger.log("Auto-updating Millennium to version {}...", new_version);
        m_millennium_updater->update(download_url, download_size, false); // TODO: Removed should forward flag, check if it works.

    } catch (const std::exception& e) {
        LOG_ERROR("Failed to check for Millennium updates: {}", e.what());
    } catch (...) {
        LOG_ERROR("Failed to check for Millennium updates: unknown error");
    }
}

/**
 * Millennium main entry point.
 * This entry point is called on posix and windows.
 */
void millennium::entry()
{
    platform::health::check_health();

    try {
        m_mep_server.start();
    } catch (const std::system_error& e) {
        LOG_ERROR("MEP server failed to start, continuing without it: {} (code {})", e.what(), e.code().value());
#ifdef _WIN32
        if (e.code().value() == 10047) {
            LOG_ERROR("AF_UNIX is not available in the Winsock catalog. Running 'netsh winsock reset' from an elevated prompt and restarting Windows may restore it.");
        }
#endif
    } catch (const std::exception& e) {
        LOG_ERROR("MEP server failed to start, continuing without it: {}", e.what());
    }

    m_plugin_loader->start_plugin_backends();
    m_plugin_loader->start_plugin_frontends();

    /** shutdown Millennium */
    m_plugin_loader->shutdown();
    m_mep_server.stop();
}
