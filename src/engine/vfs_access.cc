#include "millennium/vfs_access.h"

#include <algorithm>
#include <cwctype>

namespace
{
using native_char = std::filesystem::path::value_type;
using native_view = std::basic_string_view<native_char>;

bool same_component(const std::filesystem::path& a, const std::filesystem::path& b)
{
#ifdef _WIN32
    const std::wstring& left = a.native();
    const std::wstring& right = b.native();
    return std::equal(left.begin(), left.end(), right.begin(), right.end(), [](wchar_t l, wchar_t r)
    {
        return std::towlower(l) == std::towlower(r);
    });
#else
    return a == b;
#endif
}

bool is_plain_component(native_view name)
{
    if (name.find(native_char{}) != native_view::npos) return false;
#ifdef _WIN32
    if (name.find(L':') != native_view::npos) return false;
    if (!name.empty() && (name.back() == L'.' || name.back() == L' ')) return false;
#endif
    return true;
}
} // namespace

std::optional<std::filesystem::path> vfs_access::confine(const std::filesystem::path& path, const std::vector<std::filesystem::path>& roots)
{
    const std::filesystem::path normal = path.lexically_normal();
    if (!normal.is_absolute()) return std::nullopt;

    for (const auto& root : roots) {
        std::filesystem::path base = root.lexically_normal();
        if (!base.has_filename()) base = base.parent_path();
        if (!base.is_absolute() || base == base.root_path()) continue;

        const auto [base_it, it] = std::mismatch(base.begin(), base.end(), normal.begin(), normal.end(), same_component);
        if (base_it != base.end() || it == normal.end()) continue;

        if (std::all_of(it, normal.end(), [](const auto& part) { return is_plain_component(part.native()); })) {
            return normal;
        }
    }
    return std::nullopt;
}

bool vfs_access::is_single_name(const std::string& name)
{
    if (name.empty() || name == "." || name == "..") return false;
    if (name.find_first_of(std::string_view("/\\\0", 3)) != std::string::npos) return false;
#ifdef _WIN32
    if (name.find(':') != std::string::npos || name.back() == '.' || name.back() == ' ') return false;
#endif
    return true;
}

std::string vfs_access::origin_of(std::string_view url)
{
    const size_t scheme_end = url.find("://");
    if (scheme_end == std::string_view::npos) return {};
    return std::string(url.substr(0, url.find_first_of("/?#", scheme_end + 3)));
}
