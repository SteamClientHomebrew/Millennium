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

#include <mz.h>
#include <mz_zip.h>
#include <mz_strm.h>
#include <mz_strm_buf.h>
#include <mz_strm_mem.h>
#include <mz_strm_os.h>
#include <mz_zip_rw.h>

#include "millennium/zip.h"
#include "millennium/logger.h"
#include "millennium/vfs_access.h"

#include <filesystem>
#include <fstream>
#include <functional>
#include <string>
#include <unordered_set>
#include <vector>

static bool is_entry_inside(const std::string& dest_dir, const char* filename)
{
    if (filename == nullptr || *filename == '\0') return false;
    if (std::filesystem::path(filename).is_absolute() || std::filesystem::path(filename).has_root_name()) return false;

    const auto root = std::filesystem::absolute(dest_dir);
    return vfs_access::confine(root / filename, { root }).has_value();
}

bool Util::ExtractZipArchive(const std::string& zip_path, const std::string& dest_dir, ProgressCallback progress_cb)
{
    void* zip_reader = mz_zip_reader_create();
    if (zip_reader == nullptr) return false;

    int32_t err = mz_zip_reader_open_file(zip_reader, zip_path.c_str());
    if (err != MZ_OK) {
        logger.log("Failed to open zip file: {} (error: {})", zip_path, err);
        mz_zip_reader_delete(&zip_reader);
        return false;
    }

    /** get file count */
    int32_t file_count = 0;
    err = mz_zip_reader_goto_first_entry(zip_reader);
    while (err == MZ_OK) {
        mz_zip_file* entry = nullptr;
        if (mz_zip_reader_entry_get_info(zip_reader, &entry) != MZ_OK || !is_entry_inside(dest_dir, entry->filename)) {
            LOG_ERROR("Refusing to extract '{}': it has an entry outside of the destination folder", zip_path);
            mz_zip_reader_close(zip_reader);
            mz_zip_reader_delete(&zip_reader);
            return false;
        }
        file_count++;
        err = mz_zip_reader_goto_next_entry(zip_reader);
    }

    std::filesystem::create_directories(dest_dir);

    /** Pre-allocate containers for better performance */
    std::unordered_set<std::string> created_dirs;
    created_dirs.reserve(file_count / 4);
    std::string out_path;
    out_path.reserve(dest_dir.length() + 256);

    int32_t file_index = 0;
    int32_t failed_count = 0;
    mz_zip_file* file_info = nullptr;

    err = mz_zip_reader_goto_first_entry(zip_reader);
    while (err == MZ_OK) {
        mz_zip_reader_entry_get_info(zip_reader, &file_info);

        out_path.clear();
        out_path += dest_dir;
        out_path += '/';
        out_path += file_info->filename;

        if (file_info->filename[strlen(file_info->filename) - 1] == '/') {
            if (created_dirs.insert(out_path).second) {
                std::filesystem::create_directories(out_path);
            }
        } else if (mz_zip_attrib_is_symlink(file_info->external_fa, file_info->version_madeby) == MZ_OK) {
            logger.warn("Skipping symlink in archive: {}", out_path);
        } else {
            std::string parent_path = std::filesystem::path(out_path).parent_path().string();
            if (created_dirs.insert(parent_path).second) {
                std::filesystem::create_directories(parent_path);
            }

            int32_t extract_err = mz_zip_reader_entry_save_file(zip_reader, out_path.c_str());
            if (extract_err != MZ_OK) {
                logger.warn("Failed to extract file: {} (error code: {})", out_path, extract_err);
                failed_count++;
            }
        }

        file_index++;
        if (progress_cb) progress_cb(file_index, file_count, file_info->filename);

        err = mz_zip_reader_goto_next_entry(zip_reader);
    }

    mz_zip_reader_close(zip_reader);
    mz_zip_reader_delete(&zip_reader);

    if (failed_count > 0) {
        logger.warn("Extraction completed with {} failed files", failed_count);
    }

    return (err == MZ_END_OF_LIST || err == MZ_OK);
}

std::vector<std::string> Util::GetLockedFiles(const std::string& zip_path, const std::string& dest_dir)
{
    std::vector<std::string> locked_files;

    void* zip_reader = mz_zip_reader_create();
    if (zip_reader == nullptr) return locked_files;

    int32_t err = mz_zip_reader_open_file(zip_reader, zip_path.c_str());
    if (err != MZ_OK) {
        logger.log("Failed to open zip file: {} (error: {})", zip_path, err);
        mz_zip_reader_delete(&zip_reader);
        return locked_files;
    }

    std::string out_path;
    out_path.reserve(dest_dir.length() + 256);
    mz_zip_file* file_info = nullptr;

    err = mz_zip_reader_goto_first_entry(zip_reader);
    while (err == MZ_OK) {
        mz_zip_reader_entry_get_info(zip_reader, &file_info);

        /** Skip directories */
        if (is_entry_inside(dest_dir, file_info->filename) && file_info->filename[strlen(file_info->filename) - 1] != '/') {
            out_path.clear();
            out_path += dest_dir;
            out_path += '/';
            out_path += file_info->filename;

            /** Check if file exists at destination */
            if (std::filesystem::exists(out_path)) {
                /** Try to open the file with exclusive write access */
                std::ofstream file(out_path, std::ios::binary | std::ios::in | std::ios::out);
                if (!file.is_open()) {
                    locked_files.push_back(out_path);
                }
            }
        }

        err = mz_zip_reader_goto_next_entry(zip_reader);
    }

    mz_zip_reader_close(zip_reader);
    mz_zip_reader_delete(&zip_reader);

    return locked_files;
}
