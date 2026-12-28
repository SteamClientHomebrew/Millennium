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

#include "head/css_parser.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <format>
#include <regex>
#include <sstream>
#include <vector>

namespace
{
/** `#rrggbb` or `#rrggbbaa`, with or without the `#` */
bool is_hex_color(const std::string& color)
{
    const std::string hex = color.starts_with('#') ? color.substr(1) : color;
    return (hex.size() == 6 || hex.size() == 8) && std::ranges::all_of(hex, [](unsigned char c) { return std::isxdigit(c) != 0; });
}

/** a plain number from 0 to max, nothing else */
std::optional<double> parse_channel(const std::string& text, double max)
{
    const std::string token = head::css_parser::trim(text);
    if (token.empty() || token.find_first_not_of("0123456789.") != std::string::npos) return std::nullopt;

    char* end = nullptr;
    const double value = std::strtod(token.c_str(), &end);
    if (*end != '\0' || value > max) return std::nullopt;
    return value;
}

/** a line that is one whole `name: value;` declaration. no regex: libstdc++ recurses for each character of the value */
std::optional<std::pair<std::string, std::string>> parse_declaration(const std::string& line)
{
    const size_t name_end = line.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_-");
    if (name_end == std::string::npos || name_end == 0) return std::nullopt;

    const size_t colon = line.find_first_not_of(" \t\n\v\f\r", name_end);
    if (colon == std::string::npos || line[colon] != ':') return std::nullopt;

    const size_t end = line.find(';', colon);
    if (end != line.size() - 1 || end == colon + 1) return std::nullopt;

    return std::pair{ line.substr(0, name_end), head::css_parser::trim(line.substr(colon + 1, end - colon - 1)) };
}

/** the text after `tag` in a comment, up to the next `*` */
std::string read_annotation(const std::string& comment, const std::string& tag)
{
    for (size_t at = comment.find(tag); at != std::string::npos; at = comment.find(tag, at + 1)) {
        const size_t start = at + tag.size();
        if (start + 1 >= comment.size() || !std::isspace(static_cast<unsigned char>(comment[start])) || comment[start + 1] == '*') continue;
        return head::css_parser::trim(comment.substr(start, comment.find('*', start) - start));
    }
    return "";
}
} // namespace

std::string head::css_parser::trim(const std::string& str)
{
    const std::string whitespace = " \t\n\r";
    size_t start = str.find_first_not_of(whitespace);
    if (start == std::string::npos) return "";
    size_t end = str.find_last_not_of(whitespace);
    return str.substr(start, end - start + 1);
}

std::optional<std::string> head::css_parser::convert_from_hex(const std::string& color, color_type type)
{
    if (type == color_type::Unknown || !is_hex_color(color)) {
        return std::nullopt;
    }

    std::string hex = (color[0] == '#') ? color.substr(1) : color;

    const int r = std::stoi(hex.substr(0, 2), nullptr, 16);
    const int g = std::stoi(hex.substr(2, 2), nullptr, 16);
    const int b = std::stoi(hex.substr(4, 2), nullptr, 16);

    switch (type) {
        case color_type::RawRGB:
            return std::format("{}, {}, {}", r, g, b);

        case color_type::RGB:
            return std::format("rgb({}, {}, {})", r, g, b);

        case color_type::RawRGBA:
        case color_type::RGBA:
        {
            const double a = (hex.size() == 8) ? std::stoi(hex.substr(6, 2), nullptr, 16) / 255.0 : 1.0;

            if (type == color_type::RawRGBA) {
                return std::format("{}, {}, {}, {:.2f}", r, g, b, a);
            }
            return std::format("rgba({}, {}, {}, {:.2f})", r, g, b, a);
        }

        default:
            return "#" + hex;
    }
}

std::optional<std::string> head::css_parser::convert_to_hex(const std::string& color, color_type type)
{
    if (type == color_type::Hex) {
        return is_hex_color(color) ? std::optional(color) : std::nullopt;
    }

    std::string valueString = color;
    if (type == color_type::RGB || type == color_type::RGBA) {
        const auto start = color.find('(') + 1;
        const auto end = color.find(')');
        valueString = color.substr(start, end - start);
    }

    const bool has_alpha = type == color_type::RawRGBA || type == color_type::RGBA;

    std::vector<int> values;
    std::istringstream ss(valueString);
    std::string token;
    while (std::getline(ss, token, ',')) {
        const bool is_alpha = has_alpha && values.size() == 3;
        const auto value = parse_channel(token, is_alpha ? 1.0 : 255.0);
        if (!value) return std::nullopt;
        values.push_back(static_cast<int>(is_alpha ? std::lround(*value * 255.0) : *value));
    }

    if (values.size() < (has_alpha ? 4u : 3u)) {
        return std::nullopt;
    }

    if (has_alpha) {
        return std::format("#{:02x}{:02x}{:02x}{:02x}", values[0], values[1], values[2], values[3]);
    }
    return std::format("#{:02x}{:02x}{:02x}", values[0], values[1], values[2]);
}

std::string head::css_parser::expand_shorthand_hex(const std::string& shortHex)
{
    if (shortHex.size() == 4 && shortHex[0] == '#') {
        std::ostringstream out;
        out << '#';
        for (size_t i = 1; i < 4; ++i)
            out << shortHex[i] << shortHex[i];
        return out.str();
    }
    return shortHex;
}

head::color_type head::css_parser::try_raw_parse(const std::string& color)
{
    if (color.find(", ") == std::string::npos) return color_type::Unknown;
    std::istringstream ss(color);
    std::string token;
    int count = 0;
    while (std::getline(ss, token, ','))
        count++;
    return count == 3 ? color_type::RawRGB : (count == 4 ? color_type::RawRGBA : color_type::Unknown);
}

head::color_type head::css_parser::parse_color(const std::string& color)
{
    if (color.rfind("rgb(", 0) == 0) return color_type::RGB;
    if (color.rfind("rgba(", 0) == 0) return color_type::RGBA;
    if (color.rfind("#", 0) == 0) return color_type::Hex;
    return try_raw_parse(color);
}

json head::css_parser::generate_color_metadata(const std::map<std::string, std::string>& properties, const std::map<std::string, std::pair<std::string, std::string>>& propertyMap)
{
    nlohmann::json result = nlohmann::json::array();

    for (const auto& [prop, value] : properties) {
        std::string expanded = expand_shorthand_hex(value);
        color_type type = parse_color(expanded);
        if (type == color_type::Unknown) continue;

        const auto hex = convert_to_hex(expanded, type);
        /** a value with commas can also be a font list or a shadow */
        if (!hex) continue;

        auto it = propertyMap.find(prop);
        nlohmann::json name = (it != propertyMap.end() && !it->second.first.empty()) ? nlohmann::json(it->second.first) : nlohmann::json(nullptr);
        nlohmann::json description = (it != propertyMap.end() && !it->second.second.empty()) ? nlohmann::json(it->second.second) : nlohmann::json(nullptr);

        result.push_back({
            { "color",        prop                   },
            { "name",         name                   },
            { "description",  description            },
            { "type",         static_cast<int>(type) },
            { "defaultColor", *hex                   }
        });
    }

    return result;
}
std::string head::css_parser::extract_root_block(const std::string& fileContent)
{
    /** no regex for the block itself: libstdc++ recurses for each character, which overflows the stack on large files */
    static const std::regex rootRegex(R"(:root\s*\{)");
    std::smatch match;
    if (!std::regex_search(fileContent, match, rootRegex)) return "";

    const size_t start = match.position(0) + match.length(0);
    const size_t end = fileContent.rfind('}');
    if (end == std::string::npos || end < start) return "";
    return fileContent.substr(start, end - start);
}

void head::css_parser::parse_properties(const std::string& block, std::map<std::string, std::string>& properties,
                                        std::map<std::string, std::pair<std::string, std::string>>& propertyMap)
{
    std::istringstream ss(block);
    std::string line;
    std::string lastComment;
    bool inComment = false;

    while (std::getline(ss, line)) {
        line = trim(line);
        if (line.empty()) continue;

        if (line.rfind("/*", 0) == 0) {
            lastComment.clear();
            inComment = true;
        }

        if (inComment) {
            lastComment += line + "\n";
            if (line.find("*/") != std::string::npos) inComment = false;
            continue;
        }

        if (const auto declaration = parse_declaration(line)) {
            const auto& [propName, propValue] = *declaration;
            properties[propName] = propValue;

            std::string name, description;
            if (!lastComment.empty()) {
                name = read_annotation(lastComment, "@name");
                description = read_annotation(lastComment, "@description");
                lastComment.clear();
            }

            propertyMap[propName] = { name, description };
        }
    }
}

nlohmann::json head::css_parser::parse_root_colors(const std::filesystem::path& filePath)
{
    std::ifstream file(filePath);
    if (!file.is_open()) return nlohmann::json::array();

    std::stringstream buffer;
    buffer << file.rdbuf();
    std::string content = buffer.str();

    std::string rootBlock = extract_root_block(content);
    if (rootBlock.empty()) return nlohmann::json::array();

    std::map<std::string, std::string> properties;
    std::map<std::string, std::pair<std::string, std::string>> propertyMap;
    parse_properties(rootBlock, properties, propertyMap);

    return generate_color_metadata(properties, propertyMap);
}
