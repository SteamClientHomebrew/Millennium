#include "millennium/theme_css_watcher.h"
#include <catch2/catch_test_macros.hpp>
#include <cstdlib>
#include <fstream>
#include <semaphore>

namespace
{
namespace fs = std::filesystem;
using namespace std::chrono_literals;

struct theme_dir
{
    fs::path root;
    theme_dir()
    {
        auto path = (fs::temp_directory_path() / "millennium-css-XXXXXX").string();
        REQUIRE(mkdtemp(path.data()) != nullptr);
        root = path;
    }
    ~theme_dir()
    {
        std::error_code ec;
        fs::remove_all(root, ec);
    }
};
} // namespace

TEST_CASE("Theme CSS watches filter saves and recover from replacement and deletion", "[theme_css]")
{
    theme_dir dir;
    const auto file = dir.root / "theme.css";
    std::counting_semaphore<> changes(0);
    {
        platform::theme_css_watcher watch({ file, dir.root / "second.css" }, [&] { changes.release(); });
        std::ofstream(dir.root / "other.css") << "ignored";
        REQUIRE_FALSE(changes.try_acquire_for(200ms));

        std::ofstream(file) << "first";
        REQUIRE(changes.try_acquire_for(2s));
        std::ofstream(dir.root / "tmp") << "second";
        fs::rename(dir.root / "tmp", file);
        REQUIRE(changes.try_acquire_for(2s));
        fs::remove(file);
        REQUIRE(changes.try_acquire_for(2s));
        std::ofstream(file) << "third";
        REQUIRE(changes.try_acquire_for(2s));
        std::ofstream(dir.root / "second.css") << "last";
        REQUIRE(changes.try_acquire_for(2s));
        // Destruction must cancel a pending batch rather than delivering it
        // to the next active theme.
        std::ofstream(file) << "pending";
    }
    std::ofstream(file) << "stopped";
    CHECK_FALSE(changes.try_acquire_for(200ms));
}

TEST_CASE("Theme CSS follows atomic switches of an intermediate symlink", "[theme_css]")
{
    theme_dir dir;
    for (const auto* name : { "dark", "light" }) {
        fs::create_directories(dir.root / name);
        std::ofstream(dir.root / name / "colors.css") << name;
    }
    const auto active = dir.root / "active";
    const auto file = dir.root / "theme.css";
    fs::create_directory_symlink("dark", active);
    fs::create_symlink(active / "colors.css", file);
    std::counting_semaphore<> changes(0);
    platform::theme_css_watcher watch({ file }, [&] { changes.release(); });
    for (const auto* name : { "light", "dark", "light" }) {
        fs::create_directory_symlink(name, dir.root / "next");
        fs::rename(dir.root / "next", active);
        REQUIRE(changes.try_acquire_for(2s));
    }
    std::ofstream(dir.root / "dark/colors.css") << "retired";
    CHECK_FALSE(changes.try_acquire_for(200ms));
    std::ofstream(dir.root / "light/colors.css") << "current";
    CHECK(changes.try_acquire_for(2s));
}
