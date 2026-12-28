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
#include <filesystem>
#include <nlohmann/json.hpp>
#include <string>
#include <vector>

namespace platform
{
class file_exception : public std::exception
{
  public:
    file_exception(const std::string& message) : msg(message)
    {
    }
    virtual const char* what() const noexcept override
    {
        return msg.c_str();
    }

  private:
    std::string msg;
};

/**
 * Convert between paths and UTF-8 text, with forward slashes. Use these for names that end up in JSON, the config or a URL.
 * On Windows, path::string() and path(std::string) use the ANSI code page instead: string() throws when a name
 * doesn't fit in it, and returns invalid UTF-8 for accented letters. Neither of these throws on malformed input.
 */
std::filesystem::path path_from_utf8(const std::string& text);
std::string path_to_utf8(const std::filesystem::path& path);

std::filesystem::path get_steam_path();
std::filesystem::path get_millennium_path();
std::filesystem::path get_millennium_bin_path();
std::filesystem::path get_install_path();
nlohmann::json read_file_json(const std::string& filename, bool* success = nullptr);
std::string read_file(const std::string& filename);
std::vector<char> read_file_bytes(const std::filesystem::path& filePath);
void write_file(const std::filesystem::path& filePath, std::string content);
void write_file_bytes(const std::filesystem::path& filePath, const std::vector<unsigned char>& fileContent);
std::string get_millennium_preload_path();
void make_writable(const std::filesystem::path& p);
/** Deletes a folder. Symbolic links, including the path itself, are removed without touching their target. */
bool remove_directory(const std::filesystem::path& p);

/** Generate a crash dump directory path for a plugin (e.g. <steam>/millennium/crashes/<name>-<timestamp>).
 *  The directory is NOT created — the child's crash handler creates it only if a crash occurs. */
std::string get_crash_dump_dir(const std::string& plugin_name);
}; // namespace platform
