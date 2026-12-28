#include "millennium/theme_class_remapper.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <fstream>
#include <format>
#include <sstream>

namespace
{
constexpr double k_outdated_table_presence = 0.5;
constexpr size_t k_stable_hash_min_length = 21;
constexpr size_t k_stable_hash_max_length = 23;
constexpr size_t k_max_rule_selectors = 256;

constexpr std::array<std::string_view, 4> k_unexpanded_names = { "gpfocus", "gpfocuswithin", "Focusable", "Panel" };

constexpr std::array<std::string_view, 8> k_rule_container_at_rules = { "media", "supports", "layer", "container", "document", "-moz-document", "scope", "starting-style" };

bool is_class_start(char c)
{
    return c == '-' || c == '_' || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

bool is_class_char(char c)
{
    return c == '-' || c == '_' || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');
}

bool is_stable_hash_shape(std::string_view token)
{
    if (token.size() < k_stable_hash_min_length || token.size() > k_stable_hash_max_length) return false;
    bool has_marker = false;
    size_t uppercase = 0;
    for (char c : token) {
        if (!is_class_char(c)) return false;
        if ((c >= '0' && c <= '9') || c == '_' || c == '-') has_marker = true;
        if (c >= 'A' && c <= 'Z') uppercase++;
    }
    if (has_marker) return true;
    return token.find("CustomCSS") == std::string_view::npos && uppercase * 10 >= token.size() * 3;
}

bool is_valid_identifier(std::string_view token)
{
    if (token.empty()) return false;
    if (token[0] == '-') return token.size() > 1 && (token[1] == '-' || token[1] == '_' || std::isalpha(static_cast<unsigned char>(token[1])));
    return token[0] == '_' || std::isalpha(static_cast<unsigned char>(token[0]));
}

size_t skip_string(std::string_view text, size_t i)
{
    const char quote = text[i];
    size_t j = i + 1;
    while (j < text.size() && text[j] != quote) j += text[j] == '\\' ? 2 : 1;
    return std::min(j + 1, text.size());
}

size_t skip_comment(std::string_view text, size_t i)
{
    const size_t end = text.find("*/", i + 2);
    return end == std::string_view::npos ? text.size() : end + 2;
}

size_t skip_url(std::string_view text, size_t i)
{
    size_t j = i + 4;
    while (j < text.size() && (text[j] == ' ' || text[j] == '\t' || text[j] == '\n' || text[j] == '\r')) j++;
    if (j < text.size() && (text[j] == '"' || text[j] == '\'')) return i + 4;
    while (j < text.size() && text[j] != ')') j += text[j] == '\\' ? 2 : 1;
    return std::min(j + 1, text.size());
}

bool starts_with_url(std::string_view text, size_t i)
{
    if (i + 4 > text.size()) return false;
    if (i > 0 && (std::isalnum(static_cast<unsigned char>(text[i - 1])) || text[i - 1] == '-' || text[i - 1] == '_')) return false;
    return (text[i] == 'u' || text[i] == 'U') && (text[i + 1] == 'r' || text[i + 1] == 'R') && (text[i + 2] == 'l' || text[i + 2] == 'L') && text[i + 3] == '(';
}

std::string_view trim(std::string_view text)
{
    size_t begin = 0;
    size_t end = text.size();
    while (begin < end && std::isspace(static_cast<unsigned char>(text[begin]))) begin++;
    while (end > begin && std::isspace(static_cast<unsigned char>(text[end - 1]))) end--;
    return text.substr(begin, end - begin);
}

std::string at_rule_name(std::string_view prelude)
{
    prelude = trim(prelude);
    if (prelude.empty() || prelude[0] != '@') return {};
    size_t end = 1;
    while (end < prelude.size() && (std::isalnum(static_cast<unsigned char>(prelude[end])) || prelude[end] == '-')) end++;
    std::string name(prelude.substr(1, end - 1));
    std::transform(name.begin(), name.end(), name.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return name;
}

bool is_animation_property(std::string_view property)
{
    return property == "animation" || property == "animation-name" || property == "-webkit-animation" || property == "-webkit-animation-name";
}

bool is_keyframes_at_rule(std::string_view name)
{
    return name.size() >= 9 && name.substr(name.size() - 9) == "keyframes";
}

bool is_custom_property_opening(std::string_view prelude)
{
    prelude = trim(prelude);
    if (prelude.size() < 3 || prelude[0] != '-' || prelude[1] != '-') return false;
    const size_t colon = prelude.find(':');
    if (colon == std::string_view::npos) return false;
    return trim(prelude.substr(colon + 1)).empty();
}
bool is_class_chain(std::string_view text, size_t dot_index)
{
    size_t k = dot_index;
    while (k > 0 && is_class_char(text[k - 1])) k--;
    return k > 0 && text[k - 1] == '.';
}

bool contains_nested_block(std::string_view css, size_t i)
{
    while (i < css.size() && css[i] != '}') {
        if (css[i] == '{') return true;
        if (css[i] == '/' && i + 1 < css.size() && css[i + 1] == '*') i = skip_comment(css, i);
        else if (css[i] == '"' || css[i] == '\'') i = skip_string(css, i);
        else if (css[i] == '\\') i += 2;
        else if (starts_with_url(css, i)) i = skip_url(css, i);
        else i++;
    }
    return false;
}

struct name_list
{
    size_t begin;
    size_t end;
    std::vector<std::string> members;
};

struct compound_selector
{
    std::vector<const name_list*> lists;
    bool indexed = false;
    bool has_tag = false;
    bool has_parent_reference = false;
    char combinator = 0;
};

struct complex_selector
{
    size_t begin = 0;
    size_t end = 0;
    std::vector<compound_selector> compounds;
};

/** Returns nothing when the parentheses don't balance. `lists` must be sorted by position. */
std::vector<complex_selector> parse_selector_list(std::string_view text, const std::vector<name_list>& lists)
{
    std::vector<complex_selector> selectors(1);
    auto next_list = lists.begin();
    char combinator = 0;
    int depth = 0;
    size_t i = 0;

    while (i < text.size()) {
        const char c = text[i];
        if (c == '/' && i + 1 < text.size() && text[i + 1] == '*') {
            i = skip_comment(text, i);
            continue;
        }

        complex_selector& selector = selectors.back();
        if (depth == 0) {
            if (c == ',') {
                selectors.emplace_back();
                combinator = 0;
                i++;
                continue;
            }
            const bool space = std::isspace(static_cast<unsigned char>(c));
            if (space || c == '>' || c == '+' || c == '~') {
                if (!space) {
                    if (selector.end == 0) selector.begin = i;
                    selector.end = i + 1;
                }
                if (!space || combinator == 0) combinator = space ? ' ' : c;
                i++;
                continue;
            }
            if (selector.end == 0) selector.begin = i;
            if (selector.compounds.empty() || combinator != 0) {
                if (!selector.compounds.empty()) selector.compounds.back().combinator = combinator;
                selector.compounds.emplace_back();
                selector.compounds.back().has_tag = c == '\\' || is_class_start(c) || static_cast<unsigned char>(c) >= 0x80;
                combinator = 0;
            }
        }

        size_t end = i + 1;
        if (next_list != lists.end() && next_list->begin == i) {
            if (depth == 0) selector.compounds.back().lists.push_back(&*next_list);
            end = next_list->end;
            ++next_list;
        } else if (c == '\\') {
            end = std::min(i + 2, text.size());
        } else if (c == '"' || c == '\'') {
            end = skip_string(text, i);
        } else if (c == '[') {
            while (end < text.size() && text[end] != ']') end = text[end] == '"' || text[end] == '\'' ? skip_string(text, end) : end + 1;
            end = std::min(end + 1, text.size());
        } else if (c == '(') {
            depth++;
        } else if (c == ')') {
            if (--depth < 0) return {};
        } else if (depth == 0) {
            if (c == '.' || c == '#') selector.compounds.back().indexed = true;
            if (c == '&') selector.compounds.back().has_parent_reference = true;
        }

        if (depth == 0) selector.end = end;
        i = end;
    }
    return depth == 0 ? selectors : std::vector<complex_selector>{};
}

const name_list* shortest_list(const compound_selector& compound, const name_list* best = nullptr)
{
    for (const name_list* list : compound.lists) {
        if (!best || list->members.size() < best->members.size()) best = list;
    }
    return best;
}

/**
 * Chromium looks rules up by a class in the last compound, and rejects the others by the classes of their ancestors.
 * It can do neither with an :is() that has several entries, so pick the one list to write out for that.
 */
const name_list* list_to_write_out(const complex_selector& selector, bool has_nested_rules)
{
    if (selector.compounds.empty()) return nullptr;

    const compound_selector& subject = selector.compounds.back();
    if (subject.indexed || subject.has_parent_reference) return nullptr;
    /** A nested "&" is looked up by the parent's tag, but only while the parent is a single selector. */
    if (subject.has_tag && has_nested_rules) return nullptr;
    if (const name_list* list = shortest_list(subject)) return list;

    const name_list* best = nullptr;
    for (size_t i = 0; i + 1 < selector.compounds.size(); i++) {
        const compound_selector& compound = selector.compounds[i];
        if (compound.combinator != ' ' && compound.combinator != '>') continue;
        if (compound.indexed) return nullptr;
        best = shortest_list(compound, best);
    }
    return best;
}

std::string write_out_lists(std::string text, const std::vector<name_list>& lists, bool has_nested_rules)
{
    if (lists.empty()) return text;

    const std::vector<complex_selector> selectors = parse_selector_list(text, lists);
    const std::string_view source = text;
    std::string out;
    std::unordered_set<std::string> written;
    size_t total = selectors.size();
    size_t previous_end = 0;
    bool changed = false;

    for (const complex_selector& selector : selectors) {
        std::vector<std::string> variants;
        const name_list* list = list_to_write_out(selector, has_nested_rules);
        if (list && total + list->members.size() - 1 <= k_max_rule_selectors) {
            total += list->members.size() - 1;
            changed = true;
            for (const auto& member : list->members) {
                std::string variant(source.substr(selector.begin, list->begin - selector.begin));
                variant.append(member).append(source.substr(list->end, selector.end - list->end));
                variants.push_back(std::move(variant));
            }
        } else {
            /** An empty selector makes the whole rule invalid, and has to stay that way. */
            if (selector.end == 0) return text;
            variants.emplace_back(source.substr(selector.begin, selector.end - selector.begin));
        }

        bool first = true;
        for (const auto& variant : variants) {
            if (!written.insert(variant).second) continue;
            if (first) out.append(source.substr(previous_end, selector.begin - previous_end));
            else out.push_back(',');
            out.append(variant);
            first = false;
        }
        previous_end = selector.end;
    }

    if (!changed) return text;
    out.append(source.substr(previous_end));
    return out;
}

std::string join_members(const std::vector<std::string>& members)
{
    if (members.empty()) return {};
    if (members.size() == 1) return members.front();

    std::string joined = ":is(";
    for (size_t m = 0; m < members.size(); m++) {
        if (m) joined.push_back(',');
        joined.append(members[m]);
    }
    joined.push_back(')');
    return joined;
}

} // namespace

theme_class_remapper::theme_class_remapper(std::function<std::string()> table_loader, std::function<std::unordered_set<std::string>()> live_class_loader)
    : m_table_loader(std::move(table_loader)), m_live_class_loader(std::move(live_class_loader))
{
}

std::unordered_set<std::string> theme_class_remapper::scan_class_tokens(std::string_view css)
{
    std::unordered_set<std::string> found;
    size_t i = 0;
    while (i < css.size()) {
        const char c = css[i];
        if (c == '/' && i + 1 < css.size() && css[i + 1] == '*') { i = skip_comment(css, i); continue; }
        if (c == '"' || c == '\'') { i = skip_string(css, i); continue; }
        if (c == '\\') { i += 2; continue; }
        if (c == '.' && i + 1 < css.size() && is_class_start(css[i + 1])) {
            size_t j = i + 1;
            while (j < css.size() && is_class_char(css[j])) j++;
            found.emplace(css.substr(i + 1, j - i - 1));
            i = j;
            continue;
        }
        i++;
    }
    return found;
}

std::unordered_set<std::string> theme_class_remapper::scan_directory(const std::filesystem::path& directory)
{
    std::unordered_set<std::string> found;
    std::error_code error;
    if (!std::filesystem::exists(directory, error)) return found;

    for (std::filesystem::recursive_directory_iterator it(directory, std::filesystem::directory_options::skip_permission_denied, error), end; it != end; it.increment(error)) {
        if (error) break;
        if (!it->is_regular_file(error) || it->path().extension() != ".css") continue;

        std::ifstream stream(it->path(), std::ios::binary);
        std::ostringstream buffer;
        buffer << stream.rdbuf();
        const std::string content = buffer.str();
        for (auto& token : scan_class_tokens(content)) found.insert(std::move(token));
    }
    return found;
}

std::unordered_set<std::string> theme_class_remapper::scan_steam_ui(const std::filesystem::path& directory)
{
    std::ifstream entry(directory / "index.html", std::ios::binary);
    if (!entry.is_open()) return {};

    std::ostringstream buffer;
    buffer << entry.rdbuf();
    if (buffer.str().find("type=\"module\"") == std::string::npos) return {};

    return scan_directory(directory);
}

void theme_class_remapper::initialise() const
{
    try {
        const std::string raw = m_table_loader();
        if (raw.empty()) {
            m_status = "inactive, no class table is bundled";
            return;
        }

        const auto parsed = nlohmann::json::parse(raw);
        m_table.build = parsed.value("build", 0LL);
        for (const auto& [stable_class, beta_class] : parsed.at("map").items()) m_table.map.emplace(stable_class, beta_class.get<std::string>());
        if (parsed.contains("multi")) {
            for (const auto& [stable_class, beta_classes] : parsed.at("multi").items()) m_table.multi.emplace(stable_class, beta_classes.get<std::vector<std::string>>());
        }
        for (const auto& [name, classes] : parsed.at("names").items()) m_table.names.emplace(name, classes.get<std::vector<std::string>>());
    } catch (const std::exception& error) {
        m_status = std::format("inactive, failed to load the class table: {}", error.what());
        return;
    }

    m_live = m_live_class_loader();
    if (m_live.empty()) {
        m_status = "inactive, this Steam UI does not use the module build";
        return;
    }

    std::unordered_set<std::string> targets;
    for (const auto& [stable_class, beta_class] : m_table.map) targets.insert(beta_class);
    if (targets.empty()) {
        m_status = "inactive, the class table is empty";
        return;
    }

    size_t present = 0;
    for (const auto& target : targets) present += m_live.contains(target) ? 1 : 0;
    const double ratio = static_cast<double>(present) / static_cast<double>(targets.size());

    m_active = true;
    m_status = std::format("active for table build {} ({}/{} mapped classes present{})", m_table.build, present, targets.size(),
                           ratio < k_outdated_table_presence ? ", the table is out of date for this Steam UI" : "");
}

const std::string& theme_class_remapper::status() const
{
    active();
    return m_status;
}

bool theme_class_remapper::active() const
{
    std::call_once(m_init_flag, [this]() { initialise(); });
    return m_active;
}

std::vector<std::string> theme_class_remapper::expand_multi(const std::string& token) const
{
    const auto found = m_table.multi.find(token);
    if (found == m_table.multi.end()) return {};

    std::vector<std::string> members;
    for (const auto& beta_class : found->second) {
        if (is_valid_identifier(beta_class)) members.push_back("." + beta_class);
    }

    return members;
}

std::vector<std::string> theme_class_remapper::expand_name(const std::string& token) const
{
    const auto named = m_table.names.find(token);
    if (named == m_table.names.end() || std::find(k_unexpanded_names.begin(), k_unexpanded_names.end(), token) != k_unexpanded_names.end()) return {};

    std::vector<std::string> members;
    members.push_back("." + token);
    for (const auto& beta_class : named->second) {
        if (is_valid_identifier(beta_class)) members.push_back("." + beta_class);
    }

    return members;
}

std::string theme_class_remapper::rewrite_animation_names(std::string_view text, stats& counters) const
{
    std::string out;
    out.reserve(text.size());
    size_t i = 0;

    while (i < text.size()) {
        if (!is_class_char(text[i])) {
            out.push_back(text[i++]);
            continue;
        }

        size_t j = i;
        while (j < text.size() && is_class_char(text[j])) j++;
        const std::string token(text.substr(i, j - i));
        i = j;

        if (!is_stable_hash_shape(token)) {
            out.append(token);
            continue;
        }

        const auto mapped = m_table.map.find(token);
        if (mapped == m_table.map.end()) {
            out.append(token);
            counters.unmapped++;
            continue;
        }
        out.append(mapped->second);
        counters.remapped++;
    }
    return out;
}

std::string theme_class_remapper::rewrite_selector(std::string_view selector, bool has_nested_rules, stats& counters) const
{
    std::string out;
    out.reserve(selector.size() + 32);
    std::vector<name_list> lists;
    size_t i = 0;

    while (i < selector.size()) {
        const char c = selector[i];

        if (c == '\\') {
            out.append(selector.substr(i, 2));
            i += 2;
            continue;
        }
        if (c == '/' && i + 1 < selector.size() && selector[i + 1] == '*') {
            const size_t end = skip_comment(selector, i);
            out.append(selector.substr(i, end - i));
            i = end;
            continue;
        }
        if (c == '"' || c == '\'') {
            const size_t end = skip_string(selector, i);
            out.append(selector.substr(i, end - i));
            i = end;
            continue;
        }
        if (c == '[') {
            size_t j = i + 1;
            while (j < selector.size() && selector[j] != ']') {
                if (selector[j] == '"' || selector[j] == '\'') j = skip_string(selector, j);
                else j++;
            }
            const size_t end = std::min(j + 1, selector.size());
            out.append(selector.substr(i, end - i));
            i = end;
            continue;
        }
        if (c == '.' && i + 1 < selector.size() && is_class_start(selector[i + 1])) {
            size_t j = i + 1;
            while (j < selector.size() && is_class_char(selector[j])) j++;
            const std::string token(selector.substr(i + 1, j - i - 1));

            if (const auto mapped = m_table.map.find(token); mapped != m_table.map.end() && is_valid_identifier(mapped->second)) {
                out.push_back('.');
                out.append(mapped->second);
                counters.remapped++;
            } else if (const auto tied = expand_multi(token); !tied.empty()) {
                const size_t begin = out.size();
                out.append(join_members(tied));
                if (tied.size() > 1) lists.push_back({ begin, out.size(), tied });
                counters.remapped++;
            } else if (is_stable_hash_shape(token)) {
                out.push_back('.');
                out.append(token);
                counters.unmapped++;
            } else if (const auto names = expand_name(token); !names.empty()) {
                const std::string expanded = join_members(names);
                const bool expanded_is_list = names.size() > 1;
                const std::string_view members = expanded_is_list ? std::string_view(expanded).substr(4, expanded.size() - 5) : std::string_view();
                const bool already_expanded = expanded_is_list && out.ends_with(":is(") && selector.substr(i).starts_with(members) &&
                                              selector.substr(i + members.size()).starts_with(')');
                const size_t begin = already_expanded ? out.size() - 4 : out.size();
                if (already_expanded) {
                    out.append(members).push_back(')');
                    lists.push_back({ begin, out.size(), names });
                    i += members.size() + 1;
                    continue;
                }
                out.append(expanded);
                if (expanded_is_list) lists.push_back({ begin, out.size(), names });
                counters.expanded++;
            } else {
                out.push_back('.');
                out.append(token);
            }
            i = j;
            continue;
        }

        out.push_back(c);
        i++;
    }
    return write_out_lists(std::move(out), lists, has_nested_rules);
}

namespace
{
bool is_identifier_char(char c)
{
    return std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '$';
}

bool regex_allowed_after(std::string_view emitted)
{
    size_t end = emitted.size();
    while (end > 0 && std::isspace(static_cast<unsigned char>(emitted[end - 1]))) end--;
    if (end == 0) return true;

    const char last = emitted[end - 1];
    if (is_identifier_char(last)) {
        size_t begin = end;
        while (begin > 0 && is_identifier_char(emitted[begin - 1])) begin--;
        if (begin > 0 && emitted[begin - 1] == '.') return false;
        static constexpr std::string_view keywords[] = { "return", "typeof", "instanceof", "in",    "of",    "new",   "delete",
                                                         "void",   "throw",  "case",       "do",    "else",  "yield", "await" };
        const std::string_view word = emitted.substr(begin, end - begin);
        return std::find(std::begin(keywords), std::end(keywords), word) != std::end(keywords);
    }
    return std::string_view("(,=:[!&|?{};+-*%<>~^").find(last) != std::string_view::npos;
}

size_t regex_literal_end(std::string_view script, size_t start)
{
    bool in_class = false;
    for (size_t i = start + 1; i < script.size(); i++) {
        const char c = script[i];
        if (c == '\\') {
            i++;
            continue;
        }
        if (c == '\n' || c == '\r') return std::string_view::npos;
        if (in_class) {
            if (c == ']') in_class = false;
        } else if (c == '[') {
            in_class = true;
        } else if (c == '/') {
            return i + 1;
        }
    }
    return std::string_view::npos;
}
}

std::string theme_class_remapper::rewrite_script(std::string_view script, stats* out_stats, bool expand_names) const
{
    stats counters;
    if (!active()) {
        if (out_stats) *out_stats = counters;
        return std::string(script);
    }

    enum class mode
    {
        code,
        quote,
        tmpl
    };
    struct frame
    {
        mode kind;
        char quote;
        int depth;
    };

    std::string out;
    out.reserve(script.size());

    std::vector<frame> stack{ { mode::code, 0, 0 } };
    size_t i = 0;
    while (i < script.size()) {
        const char c = script[i];
        frame& top = stack.back();

        if (top.kind == mode::quote) {
            if (c == '\\' && i + 1 < script.size()) {
                out.push_back(c);
                out.push_back(script[i + 1]);
                i += 2;
                continue;
            }
            if (c == top.quote) {
                stack.pop_back();
                out.push_back(c);
                i++;
                continue;
            }
        } else if (top.kind == mode::tmpl) {
            if (c == '\\' && i + 1 < script.size()) {
                out.push_back(c);
                out.push_back(script[i + 1]);
                i += 2;
                continue;
            }
            if (c == '`') {
                stack.pop_back();
                out.push_back(c);
                i++;
                continue;
            }
            if (c == '$' && i + 1 < script.size() && script[i + 1] == '{') {
                out.append("${");
                stack.push_back({ mode::code, 0, 0 });
                i += 2;
                continue;
            }
        } else {
            if (c == '"' || c == '\'') {
                stack.push_back({ mode::quote, c, 0 });
                out.push_back(c);
                i++;
                continue;
            }
            if (c == '`') {
                stack.push_back({ mode::tmpl, 0, 0 });
                out.push_back(c);
                i++;
                continue;
            }
            if (c == '{') {
                top.depth++;
            } else if (c == '}') {
                if (top.depth == 0 && stack.size() > 1) {
                    stack.pop_back();
                    out.push_back(c);
                    i++;
                    continue;
                }
                if (top.depth > 0) top.depth--;
            }
            if (c == '/' && i + 1 < script.size() && script[i + 1] == '/') {
                const size_t end = script.find('\n', i);
                const size_t stop = end == std::string_view::npos ? script.size() : end;
                out.append(script.substr(i, stop - i));
                i = stop;
                continue;
            }
            if (c == '/' && i + 1 < script.size() && script[i + 1] == '*') {
                const size_t end = script.find("*/", i + 2);
                const size_t stop = end == std::string_view::npos ? script.size() : end + 2;
                out.append(script.substr(i, stop - i));
                i = stop;
                continue;
            }
            if (c == '/' && regex_allowed_after(out)) {
                if (const size_t stop = regex_literal_end(script, i); stop != std::string_view::npos) {
                    out.append(script.substr(i, stop - i));
                    i = stop;
                    continue;
                }
            }
        }

        if (!is_class_char(c)) {
            out.push_back(c);
            i++;
            continue;
        }

        size_t j = i;
        while (j < script.size() && is_class_char(script[j])) j++;
        const std::string_view token = script.substr(i, j - i);
        const bool in_string = stack.back().kind != mode::code;
        const bool after_dot = in_string && i > 0 && script[i - 1] == '.';
        const bool selector_position = after_dot && (i == 1 || !is_class_char(script[i - 2]) || is_class_chain(script, i - 1));

        if (is_stable_hash_shape(token)) {
            if (const auto mapped = m_table.map.find(std::string(token)); mapped != m_table.map.end()) {
                out.append(mapped->second);
                counters.remapped++;
            } else if (const std::string tied = after_dot ? join_members(expand_multi(std::string(token))) : std::string(); !tied.empty()) {
                out.pop_back();
                out.append(tied);
                counters.remapped++;
            } else {
                out.append(token);
                counters.unmapped++;
            }
        } else if (selector_position && expand_names) {
            const std::string expanded = join_members(expand_name(std::string(token)));
            if (expanded.empty()) {
                out.append(token);
            } else {
                out.pop_back();
                out.append(expanded);
                counters.expanded++;
            }
        } else {
            out.append(token);
        }
        i = j;
    }

    if (out_stats) *out_stats = counters;
    return out;
}

std::string theme_class_remapper::rewrite(std::string_view css, stats* out_stats) const
{
    stats counters;
    if (!active()) {
        if (out_stats) *out_stats = counters;
        return std::string(css);
    }

    std::string out;
    out.reserve(css.size() + css.size() / 8);

    std::vector<block_kind> stack{ block_kind::root };
    size_t flushed = 0;
    size_t prelude_start = 0;
    size_t i = 0;

    const auto rewrite_declaration = [&](size_t begin, size_t end)
    {
        const std::string_view declaration = css.substr(begin, end - begin);
        const size_t colon = declaration.find(':');
        if (colon == std::string_view::npos) return;

        std::string property(trim(declaration.substr(0, colon)));
        std::transform(property.begin(), property.end(), property.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        if (!is_animation_property(property)) return;

        out.append(css.substr(flushed, begin + colon + 1 - flushed));
        out.append(rewrite_animation_names(declaration.substr(colon + 1), counters));
        flushed = end;
    };

    while (i < css.size()) {
        const char c = css[i];

        if (c == '/' && i + 1 < css.size() && css[i + 1] == '*') { i = skip_comment(css, i); continue; }
        if (c == '"' || c == '\'') { i = skip_string(css, i); continue; }
        if (c == '\\') { i += 2; continue; }
        if (starts_with_url(css, i)) { i = skip_url(css, i); continue; }

        if (c == ';') {
            if (stack.back() == block_kind::declarations) rewrite_declaration(prelude_start, i);
            prelude_start = i + 1;
            i++;
            continue;
        }

        if (c == '{') {
            const std::string_view prelude = css.substr(prelude_start, i - prelude_start);
            const block_kind context = stack.back();
            block_kind next = block_kind::opaque;

            if (context == block_kind::opaque) {
                next = block_kind::opaque;
            } else if (context == block_kind::declarations && is_custom_property_opening(prelude)) {
                next = block_kind::opaque;
            } else {
                const std::string at_rule = at_rule_name(prelude);
                if (!at_rule.empty()) {
                    const bool container = std::find(k_rule_container_at_rules.begin(), k_rule_container_at_rules.end(), at_rule) != k_rule_container_at_rules.end();
                    if (is_keyframes_at_rule(at_rule)) {
                        out.append(css.substr(flushed, prelude_start - flushed));
                        out.append(rewrite_animation_names(prelude, counters));
                        flushed = i;
                        next = block_kind::opaque;
                    } else if (!container) next = block_kind::opaque;
                    else next = context == block_kind::declarations ? block_kind::declarations : block_kind::rules;
                } else {
                    out.append(css.substr(flushed, prelude_start - flushed));
                    out.append(rewrite_selector(prelude, contains_nested_block(css, i + 1), counters));
                    flushed = i;
                    next = block_kind::declarations;
                }
            }

            stack.push_back(next);
            prelude_start = i + 1;
            i++;
            continue;
        }

        if (c == '}') {
            if (stack.back() == block_kind::declarations) rewrite_declaration(prelude_start, i);
            if (stack.size() > 1) stack.pop_back();
            prelude_start = i + 1;
            i++;
            continue;
        }

        i++;
    }

    out.append(css.substr(flushed));
    if (out_stats) *out_stats = counters;
    return out;
}
