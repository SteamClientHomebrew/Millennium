#include "millennium/auth.h"
#include "millennium/environment.h"
#include "millennium/filesystem.h"

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <unistd.h>

namespace fs = std::filesystem;

/** filesystem.cc needs these to link, but remove_directory never calls them. */
const std::string GetScrambledApiPathToken()
{
    return {};
}

std::string platform::environment::get(std::string)
{
    return {};
}

namespace
{
int failures = 0;

void check(bool condition, const char* what)
{
    if (condition) return;
    std::fprintf(stderr, "FAILED: %s\n", what);
    ++failures;
}

struct test_folder
{
    fs::path root, source, plugins;

    test_folder()
    {
        std::string name = (fs::temp_directory_path() / "millennium-remove-XXXXXX").string();
        if (!mkdtemp(name.data())) std::abort();

        root = name;
        source = root / "source";
        plugins = root / "plugins";
        fs::create_directories(source / "sub");
        fs::create_directories(plugins);
        std::ofstream(source / "plugin.json") << "{}";
        std::ofstream(source / "sub" / "main.lua") << "return {}";
    }

    ~test_folder()
    {
        std::error_code ec;
        fs::permissions(plugins, fs::perms::owner_all, ec);
        fs::remove_all(root, ec);
    }

    bool source_intact() const
    {
        return fs::exists(source / "plugin.json") && fs::exists(source / "sub" / "main.lua");
    }
};

bool is_gone(const fs::path& path)
{
    return !fs::exists(fs::symlink_status(path));
}

void removes_a_plain_folder()
{
    test_folder t;
    check(platform::remove_directory(t.source), "plain folder: reports success");
    check(is_gone(t.source), "plain folder: is deleted");
}

void removes_only_the_link()
{
    test_folder t;
    const auto link = t.plugins / "plugin";
    fs::create_directory_symlink(t.source, link);

    check(platform::remove_directory(link), "linked plugin: reports success");
    check(is_gone(link), "linked plugin: link is deleted");
    check(t.source_intact(), "linked plugin: source is kept");
}

void keeps_the_target_of_a_nested_link()
{
    test_folder t;
    const auto plugin = t.plugins / "plugin";
    fs::create_directory(plugin);
    fs::create_directory_symlink(t.source, plugin / "dependency");

    check(platform::remove_directory(plugin), "nested link: reports success");
    check(is_gone(plugin), "nested link: plugin is deleted");
    check(t.source_intact(), "nested link: target is kept");
}

/** A read-only parent makes the delete fail, which runs the retry that changes permissions. */
void failed_delete_keeps_target_permissions(bool nested)
{
    if (geteuid() == 0) {
        std::puts("skipped: root ignores file permissions");
        return;
    }

    test_folder t;
    const auto target = t.source / "plugin.json";
    fs::permissions(target, fs::perms::owner_read);

    auto path = t.plugins / "plugin";
    if (nested) {
        fs::create_symlink(target, t.plugins / "file");
        path = t.plugins;
        fs::permissions(t.plugins, fs::perms::owner_read | fs::perms::owner_exec);
    } else {
        fs::create_directory_symlink(t.source, path);
        fs::permissions(t.plugins, fs::perms::owner_read | fs::perms::owner_exec);
    }

    check(!platform::remove_directory(path), "failed delete: reports failure");
    check(t.source_intact(), "failed delete: source is kept");
    check(fs::status(target).permissions() == fs::perms::owner_read, "failed delete: target permissions are kept");
}
} // namespace

int main()
{
    removes_a_plain_folder();
    removes_only_the_link();
    keeps_the_target_of_a_nested_link();
    failed_delete_keeps_target_permissions(false);
    failed_delete_keeps_target_permissions(true);
    return failures == 0 ? 0 : 1;
}
