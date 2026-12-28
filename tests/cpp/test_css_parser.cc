#include <catch2/catch_test_macros.hpp>
#include "head/css_parser.h"

using namespace head;

static json parse_colors(const std::string& css)
{
    std::map<std::string, std::string> properties;
    std::map<std::string, std::pair<std::string, std::string>> property_map;
    css_parser::parse_properties(css_parser::extract_root_block(css), properties, property_map);
    return css_parser::generate_color_metadata(properties, property_map);
}

TEST_CASE("Theme root colors", "[css_parser]")
{
    SECTION("Colors are converted to hex") {
        const json colors = parse_colors(R"(:root {
            --a: #ff0000;
            --b: #0f0;
            --c: rgb(10, 20, 30);
            --d: 10, 20, 30;
            --e: rgba(10, 20, 30, 0.5);
            --f: 10, 20, 30, 1.00;
        })");

        REQUIRE(colors.size() == 6);
        CHECK(colors[0]["defaultColor"] == "#ff0000");
        CHECK(colors[1]["defaultColor"] == "#00ff00");
        CHECK(colors[2]["defaultColor"] == "#0a141e");
        CHECK(colors[3]["defaultColor"] == "#0a141e");
        CHECK(colors[4]["defaultColor"] == "#0a141e80");
        CHECK(colors[5]["defaultColor"] == "#0a141eff");
    }

    SECTION("Values that are not plain colors are skipped") {
        const json colors = parse_colors(R"(:root {
            --accent: #ff0000;
            --font: "Motiva Sans", Arial, sans-serif;
            --shadow: 0 0 5px red, 0 0 9px blue, 0 0 1px green;
            --var: rgb(var(--x));
            --var-alpha: rgba(var(--x), 0.5);
            --percent: rgb(10%, 20%, 30%);
            --range: rgb(10, 20, 300);
            --short: rgba(10, 20, 30);
            --hex: #12;
            --word: #accent;
        })");

        REQUIRE(colors.size() == 1);
        CHECK(colors[0]["color"] == "--accent");
    }

    SECTION("Converting an invalid hex color gives nothing") {
        CHECK_FALSE(css_parser::convert_from_hex("", color_type::RGB));
        CHECK_FALSE(css_parser::convert_from_hex("#12", color_type::RGB));
        CHECK_FALSE(css_parser::convert_from_hex("#gggggg", color_type::RGBA));
        CHECK(css_parser::convert_from_hex("#0a141e80", color_type::RGBA) == "rgba(10, 20, 30, 0.50)");
    }

    SECTION("A large file is read") {
        std::string css = ":root {\n";
        for (int i = 0; i < 10000; ++i)
            css += "    --color-" + std::to_string(i) + ": #ff0000;\n";
        css += "}\n";

        CHECK(parse_colors(css).size() == 10000);
    }

    SECTION("A file without a root block has no colors") {
        CHECK(parse_colors("").empty());
        CHECK(parse_colors("} :root {").empty());
        CHECK(parse_colors("body { --a: #ff0000; }").empty());
    }
}
