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

#pragma once
#include "millennium/logger.h"
#include "millennium/plugin_manager.h"
#include <filesystem>

class plugin_webkit_store
{
  public:
    struct item
    {
        std::string plugin_name;
        std::filesystem::path abs_webkit_path;
        plugin_manager::plugin_format format = plugin_manager::plugin_format::loose_files;

        bool operator==(const item& other) const
        {
            return plugin_name == other.plugin_name && abs_webkit_path == other.abs_webkit_path;
        }
    };

    plugin_webkit_store(std::shared_ptr<plugin_manager> plugin_manager) : m_settingStore(std::move(plugin_manager))
    {
    }

    ~plugin_webkit_store()
    {
    }

    std::vector<item> get();

    void add(const item& webkit_item);
    bool remove(const item& webkit_item);
    void clear();
    /** swap the whole list at once, so readers never see it empty or half filled */
    void replace_all(std::vector<item> items);

  private:
    std::vector<item> m_webkit_store;
    std::shared_ptr<plugin_manager> m_settingStore;
    std::mutex m_accessMutex;
};
