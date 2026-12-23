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

#include "millennium/http_hooks.h"
#include <memory>
#include <mutex>
#include <nlohmann/json.hpp>
#include <string>
#include <vector>

namespace head
{
class theme_webkit_mgr
{
  public:
    struct webkit_item
    {
        std::string match_pattern;
        std::string path;
        std::string fileType; // "TargetCss" or "TargetJs"
    };

    theme_webkit_mgr(std::shared_ptr<plugin_manager> plugin_manager, std::shared_ptr<network_hook_ctl> network_hook_ctl);

    void unregister_plugin_hooks();
    void set_theme_hooks(std::vector<network_hook_ctl::hook_t> hooks);
    void add_conditional_data(const nlohmann::json& data, const std::string& theme_name, std::vector<network_hook_ctl::hook_t>& hooks);
    unsigned long long add_browser_hook(const std::string& path, const std::string& regex = ".*", network_hook_ctl::TagTypes type = network_hook_ctl::STYLESHEET);
    bool remove_browser_hook(unsigned long long hookId);
    std::vector<webkit_item> parse_conditional_data(const nlohmann::json& conditional_patches, const std::string& theme_name);

  private:
    /** guards both id lists */
    std::mutex m_hooks_mutex;
    std::vector<unsigned long long> m_theme_hooks;
    std::vector<unsigned long long> m_plugin_hooks;
    std::shared_ptr<plugin_manager> m_plugin_manager;
    std::shared_ptr<network_hook_ctl> m_network_hook_ctl;
};
} // namespace head
