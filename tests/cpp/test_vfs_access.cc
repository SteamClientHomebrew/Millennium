#include <catch2/catch_test_macros.hpp>

#include "millennium/url_parser.h"
#include "millennium/vfs_access.h"

namespace fs = std::filesystem;

#ifdef _WIN32
static const fs::path root = "C:/Steam/millennium";
static const char* const outside = "C:/Windows/win.ini";
#else
static const fs::path root = "/home/user/steam/millennium";
static const char* const outside = "/etc/passwd";
#endif

static const std::vector<fs::path> roots = { root / "themes", root / "plugins" / "foo" };

static fs::path theme(const std::string& rel)
{
    return root / "themes" / utils::url::decode_url(rel);
}

TEST_CASE("Virtual file hosts serve files inside their folders", "[vfs]")
{
    REQUIRE(vfs_access::confine(theme("Skin/main.css"), roots) == (root / "themes/Skin/main.css").lexically_normal());
    REQUIRE(vfs_access::confine(theme("Skin/a+b%20c.css"), roots).has_value());
    REQUIRE(vfs_access::confine(theme("Skin/..hidden/x.css"), roots).has_value());
    REQUIRE(vfs_access::confine(theme("Skin/css/../main.css"), roots) == (root / "themes/Skin/main.css").lexically_normal());
    REQUIRE(vfs_access::confine(root / "plugins/foo/.millennium/Dist/index.js", roots).has_value());
    REQUIRE(vfs_access::confine(root / "themes/Skin/main.css", { root / "themes" / "" }).has_value());
}

TEST_CASE("Virtual file hosts refuse files outside their folders", "[vfs]")
{
    REQUIRE_FALSE(vfs_access::confine(theme("..%2Fcanary.txt"), roots));
    REQUIRE_FALSE(vfs_access::confine(theme("Skin%2F..%2F..%2Fcanary.txt"), roots));
    REQUIRE_FALSE(vfs_access::confine(theme("..%2Fthemes-old%2Fmain.css"), roots));
    REQUIRE_FALSE(vfs_access::confine(theme("..%2Fplugins%2Fbar%2Fconfig.json"), roots));

    REQUIRE_FALSE(vfs_access::confine(root / "themes" / outside, roots));
    REQUIRE_FALSE(vfs_access::confine(outside, roots));

    REQUIRE_FALSE(vfs_access::confine(theme("a.css%00"), roots));
    REQUIRE_FALSE(vfs_access::confine("themes/main.css", roots));
    REQUIRE_FALSE(vfs_access::confine(outside, {}));
    REQUIRE_FALSE(vfs_access::confine(outside, { fs::path(outside).root_path(), fs::path() }));
}

#ifdef _WIN32
TEST_CASE("Virtual file hosts handle Windows path spellings", "[vfs]")
{
    REQUIRE(vfs_access::confine("c:\\steam\\MILLENNIUM\\themes\\a.css", roots).has_value());
    REQUIRE_FALSE(vfs_access::confine(theme("..%5Ccanary.txt"), roots));
    REQUIRE_FALSE(vfs_access::confine(theme("a.css::$DATA"), roots));
    REQUIRE_FALSE(vfs_access::confine(theme("..%20%5Ccanary.txt"), roots));
    REQUIRE_FALSE(vfs_access::confine("\\\\server\\share\\a.css", roots));
}
#endif

TEST_CASE("Origins are taken from page URLs", "[vfs]")
{
    REQUIRE(vfs_access::origin_of("https://steamdb.info/app/10/?a=b#c") == "https://steamdb.info");
    REQUIRE(vfs_access::origin_of("http://127.0.0.1:8000/x") == "http://127.0.0.1:8000");
    REQUIRE(vfs_access::origin_of("https://steamdb.info?x=https://a/") == "https://steamdb.info");
    REQUIRE(vfs_access::origin_of("https://steamdb.info") == "https://steamdb.info");
    REQUIRE(vfs_access::origin_of("https://steamdb.info@evil.test/") != "https://evil.test");
    REQUIRE(vfs_access::origin_of("about:blank").empty());
    REQUIRE(vfs_access::origin_of("null").empty());
}

TEST_CASE("a single name can't lead to another folder", "[vfs_access]")
{
    for (const char* name : { "Steam-Enhanced", "my theme", "..hidden", "a.b.c", "t\xc3\xa9ma" }) {
        CAPTURE(name);
        CHECK(vfs_access::is_single_name(name));
    }
    for (const char* name : { "", ".", "..", "a/b", "../x", "/etc", "a\\b", "..\\x" }) {
        CAPTURE(name);
        CHECK_FALSE(vfs_access::is_single_name(name));
    }
    CHECK_FALSE(vfs_access::is_single_name(std::string("a\0b", 3)));
}
