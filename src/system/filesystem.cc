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

#ifdef _WIN32
#include <windows.h>
#else
#include <dlfcn.h>
#include "millennium/environment.h"
#endif

#include "millennium/filesystem.h"
#include "millennium/logger.h"
#include "millennium/auth.h"

#include <format>
#include <fstream>
#include <iostream>

namespace platform
{
std::filesystem::path path_from_utf8(const std::string& text)
{
#ifdef _WIN32
    const int length = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
    std::wstring wide(static_cast<size_t>(length), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), wide.data(), length);
    return wide;
#else
    return text;
#endif
}

std::string path_to_utf8(const std::filesystem::path& path)
{
#ifdef _WIN32
    const std::wstring wide = path.generic_wstring();
    const int length = WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), nullptr, 0, nullptr, nullptr);
    std::string text(static_cast<size_t>(length), '\0');
    WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), text.data(), length, nullptr, nullptr);
    return text;
#else
    return path.generic_string();
#endif
}

std::filesystem::path get_steam_path()
{
    /** cache the result since the Steam path is not going to be changing during runtime */
    static const std::filesystem::path cached_path = []()
    {
#ifdef _WIN32
        HKEY hKey;
        LONG result;
        result = RegOpenKeyExA(HKEY_CURRENT_USER, "Software\\Valve\\Steam", 0, KEY_READ, &hKey);
        if (result != ERROR_SUCCESS) {
            LOG_ERROR("GetSteamPath: Failed to open Steam registry key (error: {}), defaulting to C:/Program Files (x86)/Steam", result);
            return std::filesystem::path("C:/Program Files (x86)/Steam");
        }
        DWORD dataType;
        DWORD dataSize = 0;
        result = RegQueryValueExA(hKey, "SteamPath", nullptr, &dataType, nullptr, &dataSize);
        if (result != ERROR_SUCCESS || dataType != REG_SZ) {
            RegCloseKey(hKey);
            LOG_ERROR("GetSteamPath: Failed to query SteamPath registry value (error: {}), defaulting to C:/Program Files (x86)/Steam", result);
            return std::filesystem::path("C:/Program Files (x86)/Steam");
        }
        std::vector<char> buffer(dataSize);
        result = RegQueryValueExA(hKey, "SteamPath", nullptr, &dataType, reinterpret_cast<LPBYTE>(buffer.data()), &dataSize);
        RegCloseKey(hKey);
        if (result != ERROR_SUCCESS) {
            LOG_ERROR("GetSteamPath: Failed to read SteamPath registry value (error: {}), defaulting to C:/Program Files (x86)/Steam", result);
            return std::filesystem::path("C:/Program Files (x86)/Steam");
        }
        std::string steamPath(buffer.data(), dataSize > 0 && buffer[dataSize - 1] == '\0' ? dataSize - 1 : dataSize);
        return std::filesystem::path(steamPath);
#elif __linux__
        return std::filesystem::path(std::format("{}/.steam/steam/", std::getenv("HOME")));
#elif __APPLE__
        return std::filesystem::path(std::format("{}/Library/Application Support/Steam/Steam.AppBundle/Steam/Contents/MacOS", std::getenv("HOME")));
#endif
    }();
    return cached_path;
}

std::filesystem::path get_millennium_path()
{
    return get_steam_path() / "millennium";
}

std::filesystem::path get_millennium_bin_path()
{
    static const std::filesystem::path cached = []() -> std::filesystem::path
    {
#ifdef _WIN32
        return get_millennium_path() / "bin";
#else
        Dl_info info;
        if (dladdr(reinterpret_cast<const void*>(&get_millennium_bin_path), &info) && info.dli_fname) {
            return std::filesystem::path(info.dli_fname).parent_path();
        }

        /* fall back */
        const char* runtime = std::getenv("MILLENNIUM_RUNTIME_PATH");
        if (runtime && runtime[0]) {
            return std::filesystem::path(runtime).parent_path();
        }
        return get_millennium_path() / "bin";
#endif
    }();
    return cached;
}

std::filesystem::path get_install_path()
{
#if defined(__linux__) || defined(__APPLE__)
    return platform::environment::get("MILLENNIUM__CONFIG_PATH");
#elif defined(_WIN32)
    return get_millennium_path();
#endif
}

nlohmann::json read_file_json(const std::string& filename, bool* success)
{
    std::ifstream stream(filename);

    if (!stream.is_open()) {
        if (success != nullptr) {
            *success = false;
        }
    }

    std::string content((std::istreambuf_iterator<char>(stream)), std::istreambuf_iterator<char>());

    if (nlohmann::json::accept(content)) {
        if (success != nullptr) {
            *success = true;
        }
        return nlohmann::json::parse(content);
    } else {
        LOG_ERROR("error reading [{}]", filename);

        if (success != nullptr) {
            *success = false;
        }
        return {};
    }
}

std::string read_file(const std::string& filename)
{
    std::ifstream stream(filename);

    if (!stream.is_open()) {
        LOG_ERROR("failed to open file -> {}", filename);
        return {};
    }

    std::string content((std::istreambuf_iterator<char>(stream)), std::istreambuf_iterator<char>());
    return content;
}

std::vector<char> read_file_bytes(const std::filesystem::path& filePath)
{
    std::ifstream file(filePath, std::ios::binary | std::ios::ate);
    if (!file) {
        throw std::runtime_error("Failed to open file: " + path_to_utf8(filePath));
    }

    std::streamsize fileSize = file.tellg();
    file.seekg(0, std::ios::beg);

    std::vector<char> buffer(fileSize);
    if (!file.read(buffer.data(), fileSize)) {
        throw std::runtime_error("Failed to read file: " + path_to_utf8(filePath));
    }

    return buffer;
}

void write_file(const std::filesystem::path& filePath, std::string content)
{
    std::ofstream out(filePath);

    if (out.is_open()) {
        out << content;
        out.close();
    }
}

void write_file_bytes(const std::filesystem::path& filePath, const std::vector<unsigned char>& fileContent)
{
    logger.log("writing file to: {}", filePath.string());

    std::ofstream fileStream(filePath, std::ios::binary);
    if (!fileStream) {
        logger.log("Failed to open file for writing: {}", filePath.string());
        return;
    }

    fileStream.write(reinterpret_cast<const char*>(fileContent.data()), fileContent.size());

    if (!fileStream) {
        logger.log("Error writing to file: {}", filePath.string());
    }

    fileStream.close();
}

std::string get_millennium_preload_path()
{
    return std::format("{}/millennium.js", GetScrambledApiPathToken());
}

void safe_remove_directory(const std::filesystem::path& root)
{
    size_t files = 0, dirs = 0;
    auto start = std::chrono::steady_clock::now();

    std::vector<std::filesystem::path> all_files;
    std::vector<std::filesystem::path> all_directories;

    std::function<void(const std::filesystem::path&)> collectPaths = [&](const std::filesystem::path& current)
    {
        std::error_code ec;

        for (auto& entry : std::filesystem::directory_iterator(current, ec)) {
            if (ec) {
                logger.log("Failed to iterate directory {}: {}", current.string(), ec.message());
                continue;
            }

            try {
                if (std::filesystem::is_directory(entry, ec) && !ec) {
                    collectPaths(entry.path());
                    all_directories.push_back(entry.path());
                } else if (!ec) {
                    all_files.push_back(entry.path());
                }
            } catch (const std::exception& e) {
                logger.log("Error processing {}: {}", entry.path().string(), e.what());
            }
        }
    };

    logger.log("Collecting all files and directories...");
    collectPaths(root);

    std::sort(all_directories.begin(), all_directories.end(), [](const std::filesystem::path& a, const std::filesystem::path& b)
    {
        return std::distance(a.begin(), a.end()) > std::distance(b.begin(), b.end());
    });

    logger.log("Found {} files and {} directories to delete", all_files.size(), all_directories.size());

    for (const auto& file : all_files) {
        try {
            std::error_code ec;
            std::filesystem::permissions(file, std::filesystem::perms::owner_all | std::filesystem::perms::group_all, std::filesystem::perm_options::replace, ec);

            logger.log("Deleting file: {}", file.string());
            if (std::filesystem::remove(file, ec) && !ec) {
                ++files;
            } else {
                logger.log("Failed to delete file {}: {}", file.string(), ec ? ec.message() : "unknown error");
            }
        } catch (const std::exception& e) {
            logger.log("Failed to delete file {}: {}", file.string(), e.what());
        }
    }

    for (const auto& dir : all_directories) {
        try {
            std::error_code ec;
            std::filesystem::permissions(dir, std::filesystem::perms::owner_all | std::filesystem::perms::group_all, std::filesystem::perm_options::replace, ec);

            logger.log("Deleting directory: {}", dir.string());
            if (std::filesystem::remove(dir, ec) && !ec) {
                ++dirs;
            } else {
                logger.log("Failed to delete directory {}: {}", dir.string(), ec ? ec.message() : "unknown error");
            }
        } catch (const std::exception& e) {
            logger.log("Failed to delete directory {}: {}", dir.string(), e.what());
        }
    }

    try {
        std::error_code ec;
        std::filesystem::permissions(root, std::filesystem::perms::owner_all | std::filesystem::perms::group_all, std::filesystem::perm_options::replace, ec);

        logger.log("Deleting root directory: {}", root.string());
        if (std::filesystem::remove(root, ec) && !ec) {
            ++dirs;
        } else {
            logger.log("Failed to delete root directory {}: {}", root.string(), ec ? ec.message() : "unknown error");
        }
    } catch (const std::exception& e) {
        logger.log("Failed to delete root directory {}: {}", root.string(), e.what());
    }

    auto end = std::chrono::steady_clock::now();
    logger.log("Deleted {} files and {} directories in {} ms.", files, dirs, std::chrono::duration_cast<std::chrono::milliseconds>(end - start).count());
}

void make_writable(const std::filesystem::path& p)
{
    std::error_code ec;
    auto perms = std::filesystem::status(p, ec).permissions();
    if (!ec) std::filesystem::permissions(p, perms | std::filesystem::perms::owner_write, ec);
}

bool remove_directory(const std::filesystem::path& p)
{
    if (!std::filesystem::exists(p)) return true;

    std::error_code ec;
    std::filesystem::remove_all(p, ec);
    if (!ec) return true;

    logger.log("DeleteFolder failed initially: {} — retrying with writable perms.", ec.message());
    for (auto it = std::filesystem::recursive_directory_iterator(p, std::filesystem::directory_options::skip_permission_denied, ec);
         it != std::filesystem::recursive_directory_iterator(); ++it)
        make_writable(it->path());

    ec.clear();
    std::filesystem::remove_all(p, ec);
    if (ec) {
        LOG_ERROR("Failed to delete folder {}: {}", p.string(), ec.message());
        return false;
    }
    return true;
}
std::string get_crash_dump_dir(const std::string& plugin_name)
{
#ifdef _WIN32
    auto base = get_millennium_path() / "crashes";
#else
    const char* xdg_state = std::getenv("XDG_STATE_HOME");
    std::filesystem::path base;
    if (xdg_state && xdg_state[0])
        base = std::filesystem::path(xdg_state) / "millennium" / "crash_dumps";
    else {
        const char* home = std::getenv("HOME");
        base = std::filesystem::path(home ? home : "/tmp") / ".local" / "state" / "millennium" / "crash_dumps";
    }
#endif

    char timestamp[64];
    time_t now = std::time(nullptr);
    std::strftime(timestamp, sizeof(timestamp), "%Y%m%d-%H%M%S", std::localtime(&now));

    return (base / (plugin_name + "-" + timestamp)).string();
}
} // namespace platform
