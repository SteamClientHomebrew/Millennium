#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace vfs_access
{
std::optional<std::filesystem::path> confine(const std::filesystem::path& path, const std::vector<std::filesystem::path>& roots);

bool is_single_name(const std::string& name);

std::string origin_of(std::string_view url);
} // namespace vfs_access
