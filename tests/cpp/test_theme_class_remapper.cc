#include <catch2/catch_test_macros.hpp>

#include "millennium/theme_class_remapper.h"

#include <filesystem>
#include <fstream>

namespace
{
const std::string k_stable_a = "_3gY0aBuNR8_NPTpXIYfkby";
const std::string k_stable_b = "_1IigUZ3GHaZS2Y-3V3T2rT";
const std::string k_stable_tied = "_4TiedHashAbcdefghijKLm";
const std::string k_stable_unmapped = "_2KhPXikozxMpbIRo_6jPxW";

std::string table_json()
{
    return R"({"build":1,"map":{")" + k_stable_a + R"(":"cGtmpwuGgRg-",")" + k_stable_b +
           R"(":"_9wgVBRkm6zw-"},"multi":{"_4TiedHashAbcdefghijKLm":["TTTTTTTTTTT-","UUUUUUUUUUU-"]},"names":{"Title":["AAAAAAAAAAA-","BBBBBBBBBBB-"],"Solo":["SSSSSSSSSSS-"],"DialogButton":["DDDDDDDDDDD-"],"gpfocus":["GGGGGGGGGGG-"]}})";
}

theme_class_remapper make(std::unordered_set<std::string> live)
{
    return theme_class_remapper([]() { return table_json(); }, [live]() { return live; });
}

std::unordered_set<std::string> beta_live()
{
    return { "cGtmpwuGgRg-", "_9wgVBRkm6zw-", "AAAAAAAAAAA-", "BBBBBBBBBBB-", "SSSSSSSSSSS-", "DDDDDDDDDDD-", "DialogButton" };
}
} // namespace

TEST_CASE("remaps a stable hash selector to its beta class", "[theme_class_remapper]")
{
    auto remapper = make(beta_live());
    REQUIRE(remapper.active());
    theme_class_remapper::stats counters;
    const auto out = remapper.rewrite("." + k_stable_a + " { color: red; }", &counters);
    CHECK(out == ".cGtmpwuGgRg- { color: red; }");
    CHECK(counters.remapped == 1);
}

TEST_CASE("remaps every class in a compound and descendant selector", "[theme_class_remapper]")
{
    auto remapper = make(beta_live());
    const auto out = remapper.rewrite("." + k_stable_a + "." + k_stable_b + ":not(." + k_stable_a + ") ." + k_stable_b + ":hover{margin:0}");
    CHECK(out == ".cGtmpwuGgRg-._9wgVBRkm6zw-:not(.cGtmpwuGgRg-) ._9wgVBRkm6zw-:hover{margin:0}");
}

TEST_CASE("expands a readable name into every beta class that carried it", "[theme_class_remapper]")
{
    auto remapper = make(beta_live());
    CHECK(remapper.rewrite(".Title{a:b}") == ".Title,.AAAAAAAAAAA-,.BBBBBBBBBBB-{a:b}");
    CHECK(remapper.rewrite(".Solo{a:b}") == ".Solo,.SSSSSSSSSSS-{a:b}");
}

TEST_CASE("keeps the literal class when beta still defines it", "[theme_class_remapper]")
{
    auto remapper = make(beta_live());
    CHECK(remapper.rewrite(".DialogButton{a:b}") == ".DialogButton,.DDDDDDDDDDD-{a:b}");
}

TEST_CASE("never expands focus state classes", "[theme_class_remapper]")
{
    auto remapper = make(beta_live());
    CHECK(remapper.rewrite(".gpfocus{a:b}") == ".gpfocus{a:b}");
}

TEST_CASE("leaves unmapped stable hashes untouched and counts them", "[theme_class_remapper]")
{
    auto remapper = make(beta_live());
    theme_class_remapper::stats counters;
    const std::string css = "." + k_stable_unmapped + "{a:b}";
    CHECK(remapper.rewrite(css, &counters) == css);
    CHECK(counters.unmapped == 1);
    CHECK(counters.remapped == 0);
}

TEST_CASE("returns css that needs no change byte for byte", "[theme_class_remapper]")
{
    auto remapper = make(beta_live());
    const std::string css = "/* header */\n:root {\n\t--a: 1px !important;\n}\n\n.plain > .other  ,  .more {\n  color:  red ;\n}\n";
    CHECK(remapper.rewrite(css) == css);
}

TEST_CASE("only rewrites inside selectors", "[theme_class_remapper]")
{
    auto remapper = make(beta_live());
    const std::string css = ".x{content:\"." + k_stable_a + "\";background:url(." + k_stable_a + ".png);background:url('." + k_stable_a + "');--v:." + k_stable_a + "}";
    CHECK(remapper.rewrite(css) == css);
}

TEST_CASE("does not touch attribute selectors or comments", "[theme_class_remapper]")
{
    auto remapper = make(beta_live());
    const std::string css = "[class*=\"." + k_stable_a + "\"], /* ." + k_stable_a + " */ [class^='x']{a:b}";
    CHECK(remapper.rewrite(css) == css);
}

TEST_CASE("rewrites rules nested in container at-rules but not their prelude", "[theme_class_remapper]")
{
    auto remapper = make(beta_live());
    const auto out = remapper.rewrite("@media (min-width: 1.5em) { ." + k_stable_a + " { a: b } }");
    CHECK(out == "@media (min-width: 1.5em) { .cGtmpwuGgRg- { a: b } }");
}

TEST_CASE("leaves keyframes and font faces alone", "[theme_class_remapper]")
{
    auto remapper = make(beta_live());
    const std::string css = "@keyframes spin { from { transform: rotate(0deg) } 50% { opacity: .5 } to { transform: rotate(360deg) } }@font-face { font-family: x; src: url(a.woff2) }";
    CHECK(remapper.rewrite(css) == css);
}

TEST_CASE("remaps a stable keyframes name in animation declarations", "[theme_class_remapper]")
{
    auto remapper = make(beta_live());
    theme_class_remapper::stats counters;
    const auto out = remapper.rewrite(".x { animation: " + k_stable_a + " 0.75s ease-in !important; animation-name: " + k_stable_b + "; color: red }", &counters);
    CHECK(out == ".x { animation: cGtmpwuGgRg- 0.75s ease-in !important; animation-name: _9wgVBRkm6zw-; color: red }");
    CHECK(counters.remapped == 2);
}

TEST_CASE("remaps the name of a keyframes rule but not its steps", "[theme_class_remapper]")
{
    auto remapper = make(beta_live());
    CHECK(remapper.rewrite("@keyframes " + k_stable_a + " { from { opacity: 0 } to { opacity: 1 } }") == "@keyframes cGtmpwuGgRg- { from { opacity: 0 } to { opacity: 1 } }");
    CHECK(remapper.rewrite("@-webkit-keyframes " + k_stable_a + "{from{opacity:0}}") == "@-webkit-keyframes cGtmpwuGgRg-{from{opacity:0}}");
}

TEST_CASE("only animation properties have their values remapped", "[theme_class_remapper]")
{
    auto remapper = make(beta_live());
    const std::string css = ".x { content: \"" + k_stable_a + "\"; font-family: " + k_stable_a + "; --name: " + k_stable_a + " }";
    CHECK(remapper.rewrite(css) == css);
}

TEST_CASE("remaps an animation declaration without a trailing semicolon", "[theme_class_remapper]")
{
    auto remapper = make(beta_live());
    CHECK(remapper.rewrite(".x{animation:" + k_stable_a + " 1s}") == ".x{animation:cGtmpwuGgRg- 1s}");
}

TEST_CASE("rewrites nested style rules inside a declaration block", "[theme_class_remapper]")
{
    auto remapper = make(beta_live());
    const auto out = remapper.rewrite("." + k_stable_a + " { color: red; ." + k_stable_b + " { color: blue } &:hover { color: green } }");
    CHECK(out == ".cGtmpwuGgRg- { color: red; ._9wgVBRkm6zw- { color: blue } &:hover { color: green } }");
}

TEST_CASE("treats a custom property block value as opaque", "[theme_class_remapper]")
{
    auto remapper = make(beta_live());
    const std::string css = ".x { --blob: { ." + k_stable_a + " }; color: red }";
    CHECK(remapper.rewrite(css) == css);
}

TEST_CASE("is idempotent", "[theme_class_remapper]")
{
    auto remapper = make(beta_live());
    const auto once = remapper.rewrite("." + k_stable_a + " ." + k_stable_b + ", .Title { a: b }");
    CHECK(remapper.rewrite(once) == once);
}

TEST_CASE("survives malformed css without throwing", "[theme_class_remapper]")
{
    auto remapper = make(beta_live());
    CHECK_NOTHROW(remapper.rewrite("." + k_stable_a + " { color: red"));
    CHECK_NOTHROW(remapper.rewrite("}}} ." + k_stable_a + " {{{ \" unterminated"));
    CHECK_NOTHROW(remapper.rewrite(""));
    CHECK(remapper.rewrite("").empty());
}

TEST_CASE("reports an active status with the match ratio", "[theme_class_remapper]")
{
    auto remapper = make(beta_live());
    CHECK(remapper.status().starts_with("active"));
    CHECK(remapper.status().find("2/2") != std::string::npos);
}

TEST_CASE("stays active on a newer build and reports that the table is out of date", "[theme_class_remapper]")
{
    auto remapper = make({ "somethingelse" });
    CHECK(remapper.active());
    CHECK(remapper.status().starts_with("active"));
    CHECK(remapper.status().find("out of date") != std::string::npos);
}

TEST_CASE("keeps remapping the classes that survive on a newer build", "[theme_class_remapper]")
{
    auto remapper = make({ "somethingelse", "cGtmpwuGgRg-" });
    REQUIRE(remapper.active());
    CHECK(remapper.rewrite("." + k_stable_a + "{a:b}") != "." + k_stable_a + "{a:b}");
}

TEST_CASE("stays inactive when the steam ui has no module build classes", "[theme_class_remapper]")
{
    auto remapper = make({});
    CHECK_FALSE(remapper.active());
    CHECK(remapper.status().starts_with("inactive"));
}

TEST_CASE("rewrite returns the input unchanged when inactive", "[theme_class_remapper]")
{
    auto remapper = make({});
    const std::string css = "." + k_stable_a + "{a:b}";
    CHECK(remapper.rewrite(css) == css);
}

TEST_CASE("stays inactive when no table is bundled or it is corrupt", "[theme_class_remapper]")
{
    theme_class_remapper empty([]() { return std::string{}; }, []() { return beta_live(); });
    CHECK_FALSE(empty.active());

    theme_class_remapper corrupt([]() { return std::string("{not json"); }, []() { return beta_live(); });
    CHECK_FALSE(corrupt.active());
}

TEST_CASE("scans class tokens while skipping strings and comments", "[theme_class_remapper]")
{
    const auto found = theme_class_remapper::scan_class_tokens(".a .b-c{content:\".hidden\"} /* .commented */ .d_e:hover");
    CHECK(found.contains("a"));
    CHECK(found.contains("b-c"));
    CHECK(found.contains("d_e"));
    CHECK_FALSE(found.contains("hidden"));
    CHECK_FALSE(found.contains("commented"));
}

TEST_CASE("rewrite_script replaces mapped hashes inside string literals", "[theme_class_remapper]")
{
    auto remapper = make(beta_live());
    theme_class_remapper::stats counters;
    const std::string script = "document.querySelector('." + k_stable_a + "." + k_stable_b + " ." + k_stable_unmapped + "');";
    const auto out = remapper.rewrite_script(script, &counters);
    CHECK(out == "document.querySelector('.cGtmpwuGgRg-._9wgVBRkm6zw- ." + k_stable_unmapped + "');");
    CHECK(counters.remapped == 2);
    CHECK(counters.unmapped == 1);
}

TEST_CASE("rewrite_script leaves longer identifiers and ordinary code alone", "[theme_class_remapper]")
{
    auto remapper = make(beta_live());
    const std::string script = "const x = 'prefix" + k_stable_a + "'; el.classList.add('plain-name'); // done";
    CHECK(remapper.rewrite_script(script) == script);
}

TEST_CASE("rewrite_script is a no-op when the remapper is inactive", "[theme_class_remapper]")
{
    auto remapper = make({});
    const std::string script = "'." + k_stable_a + "'";
    CHECK(remapper.rewrite_script(script) == script);
}

TEST_CASE("rewrite_script expands readable names inside selector strings", "[theme_class_remapper]")
{
    auto remapper = make(beta_live());
    theme_class_remapper::stats counters;
    const auto out = remapper.rewrite_script("el.querySelector('.Solo .DialogButton'); a.querySelector(\".Title\");", &counters);
    CHECK(out == "el.querySelector(':is(.Solo,.SSSSSSSSSSS-) :is(.DialogButton,.DDDDDDDDDDD-)'); a.querySelector(\":is(.Title,.AAAAAAAAAAA-,.BBBBBBBBBBB-)\");");
    CHECK(counters.expanded == 3);
}

TEST_CASE("rewrite_script can leave readable names alone while still remapping hashes", "[theme_class_remapper]")
{
    auto remapper = make(beta_live());
    const std::string source = "includes(\"().Title\");q(\"." + k_stable_a + "\");q(\".Title\")";
    CHECK(remapper.rewrite_script(source, nullptr, false) == "includes(\"().Title\");q(\".cGtmpwuGgRg-\");q(\".Title\")");
    CHECK(remapper.rewrite_script(source) == "includes(\"():is(.Title,.AAAAAAAAAAA-,.BBBBBBBBBBB-)\");q(\".cGtmpwuGgRg-\");q(\":is(.Title,.AAAAAAAAAAA-,.BBBBBBBBBBB-)\")");
}

TEST_CASE("rewrite_script expands names chained after a class", "[theme_class_remapper]")
{
    auto remapper = make(beta_live());
    const auto out = remapper.rewrite_script("q('." + k_stable_a + ".Solo')");
    CHECK(out == "q('.cGtmpwuGgRg-:is(.Solo,.SSSSSSSSSSS-)')");
}

TEST_CASE("rewrite_script leaves property access and dotted words in strings alone", "[theme_class_remapper]")
{
    auto remapper = make(beta_live());
    const std::string script = "const v = obj.Solo; const f = 'file.Solo'; const g = 'a/b.Title';";
    CHECK(remapper.rewrite_script(script) == script);
}

TEST_CASE("rewrite_script does not expand names in comments", "[theme_class_remapper]")
{
    auto remapper = make(beta_live());
    const std::string script = "// find '.Solo' here\n/* '.Title' */ run();";
    CHECK(remapper.rewrite_script(script) == script);
}

TEST_CASE("a tied stable hash expands to every candidate", "[theme_class_remapper]")
{
    auto remapper = make(beta_live());
    theme_class_remapper::stats counters;
    const auto out = remapper.rewrite("." + k_stable_tied + " .x { a: b }", &counters);
    CHECK(out == ":is(.TTTTTTTTTTT-,.UUUUUUUUUUU-) .x { a: b }");
    CHECK(counters.remapped == 1);
    CHECK(counters.unmapped == 0);
}

TEST_CASE("rewrite_script expands a tied hash in a selector string only", "[theme_class_remapper]")
{
    auto remapper = make(beta_live());
    CHECK(remapper.rewrite_script("q('." + k_stable_tied + "')") == "q(':is(.TTTTTTTTTTT-,.UUUUUUUUUUU-)')");
    const std::string bare = "el.classList.add('" + k_stable_tied + "')";
    CHECK(remapper.rewrite_script(bare) == bare);
}

namespace
{
std::filesystem::path make_steam_ui(const std::string& name, const std::string& index_html)
{
    const auto root = std::filesystem::temp_directory_path() / name;
    std::filesystem::remove_all(root);
    std::filesystem::create_directories(root / "css");
    std::ofstream(root / "index.html") << index_html;
    std::ofstream(root / "css" / "a.css") << ".cGtmpwuGgRg- { color: red; }";
    return root;
}
} // namespace

TEST_CASE("scan_steam_ui reads the classes of a module based UI", "[theme_class_remapper]")
{
    const auto root = make_steam_ui("millennium_remap_module_ui", "<script type=\"module\" src=\"/library.js\"></script>");
    CHECK(theme_class_remapper::scan_steam_ui(root).contains("cGtmpwuGgRg-"));
    std::filesystem::remove_all(root);
}

TEST_CASE("scan_steam_ui ignores leftover module files in a webpack UI", "[theme_class_remapper]")
{
    const auto root = make_steam_ui("millennium_remap_webpack_ui", "<script defer=\"defer\" src=\"/library.js\"></script>");
    CHECK(theme_class_remapper::scan_steam_ui(root).empty());
    auto remapper = theme_class_remapper([]() { return table_json(); }, [root]() { return theme_class_remapper::scan_steam_ui(root); });
    CHECK_FALSE(remapper.active());
    std::filesystem::remove_all(root);
}

TEST_CASE("scan_steam_ui is empty without an index", "[theme_class_remapper]")
{
    CHECK(theme_class_remapper::scan_steam_ui("/nonexistent/steamui").empty());
}

TEST_CASE("rewrite_script leaves member access inside template expressions alone", "[theme_class_remapper]")
{
    auto remapper = make(beta_live());
    const std::string script = "const s = `div${CssClassNames.UserPanel.Solo} > div`; run(`${a.Solo}`);";
    CHECK(remapper.rewrite_script(script) == script);
}

TEST_CASE("rewrite_script still expands selectors in the text parts of a template", "[theme_class_remapper]")
{
    auto remapper = make(beta_live());
    const auto out = remapper.rewrite_script("q(`.Solo ${x.Title} .Solo`)");
    CHECK(out == "q(`:is(.Solo,.SSSSSSSSSSS-) ${x.Title} :is(.Solo,.SSSSSSSSSSS-)`)");
}

TEST_CASE("rewrite_script handles nested templates and strings inside expressions", "[theme_class_remapper]")
{
    auto remapper = make(beta_live());
    const std::string script = "const s = `a ${ f(`b ${ g('.Solo') } c`, {k: 1}) } .Solo`;";
    const auto out = remapper.rewrite_script(script);
    CHECK(out == "const s = `a ${ f(`b ${ g(':is(.Solo,.SSSSSSSSSSS-)') } c`, {k: 1}) } :is(.Solo,.SSSSSSSSSSS-)`;");
}

TEST_CASE("rewrite_script replaces mapped hashes inside template expressions", "[theme_class_remapper]")
{
    auto remapper = make(beta_live());
    const auto out = remapper.rewrite_script("const s = `${'." + k_stable_a + "'}`;");
    CHECK(out == "const s = `${'.cGtmpwuGgRg-'}`;");
}

TEST_CASE("a letter-only stable hash is recognised and remapped in scripts", "[theme_class_remapper]")
{
    const std::string letters = "NEMXhMlqXOCJwfgWlHXhT";
    auto remapper = theme_class_remapper([letters]() { return std::string(R"({"build":1,"map":{")") + letters + R"(":"jxUdB556VLE-"},"names":{}})"; }, []() { return std::unordered_set<std::string>{ "jxUdB556VLE-" }; });
    REQUIRE(remapper.active());
    CHECK(remapper.rewrite("." + letters + " { a: b }") == ".jxUdB556VLE- { a: b }");
    CHECK(remapper.rewrite_script("q('." + letters + "')") == "q('.jxUdB556VLE-')");
}

TEST_CASE("readable camel case names are not mistaken for letter-only hashes", "[theme_class_remapper]")
{
    auto remapper = make(beta_live());
    theme_class_remapper::stats counters;
    remapper.rewrite(".BroadcastDetailsSection { a: b }", &counters);
    CHECK(counters.unmapped == 0);
}

TEST_CASE("rewrite_script skips regular expression literals containing a quote mark", "[theme_class_remapper]")
{
    auto remapper = make(beta_live());
    const std::string script = "const ok = /^[^\"]+$/.test(v);\ninput.onkeydown = e => { if (e.key === 'Enter') e.target.Solo(); };";
    CHECK(remapper.rewrite_script(script) == script);

    const std::string single = "x = a.test(/[']/g) ? 1 : 2; return /\\/\"/.test(s); y.Title();";
    CHECK(remapper.rewrite_script(single) == single);
}

TEST_CASE("rewrite_script still treats division as division", "[theme_class_remapper]")
{
    auto remapper = make(beta_live());
    CHECK(remapper.rewrite_script("const r = a / b; q('.Solo'); const s = c / d;") == "const r = a / b; q(':is(.Solo,.SSSSSSSSSSS-)'); const s = c / d;");
}

TEST_CASE("keeps a readable name that no stylesheet defines but the table lists", "[theme_class_remapper]")
{
    auto remapper = make(beta_live());
    CHECK(remapper.rewrite(".Solo { a: b }") == ".Solo,.SSSSSSSSSSS- { a: b }");
    const auto once = remapper.rewrite(".Solo:hover, .Title > .Solo { a: b }");
    CHECK(remapper.rewrite(once) == once);
}

TEST_CASE("writes out one list in the last compound", "[theme_class_remapper]")
{
    auto remapper = make(beta_live());
    CHECK(remapper.rewrite(".Row .Solo:hover::before{a:b}") == ".Row .Solo:hover::before,.Row .SSSSSSSSSSS-:hover::before{a:b}");
    CHECK(remapper.rewrite(".Title.Solo{a:b}") == ":is(.Title,.AAAAAAAAAAA-,.BBBBBBBBBBB-).Solo,:is(.Title,.AAAAAAAAAAA-,.BBBBBBBBBBB-).SSSSSSSSSSS-{a:b}");
    CHECK(remapper.rewrite(".Title .Solo{a:b}") == ":is(.Title,.AAAAAAAAAAA-,.BBBBBBBBBBB-) .Solo,:is(.Title,.AAAAAAAAAAA-,.BBBBBBBBBBB-) .SSSSSSSSSSS-{a:b}");
    CHECK(remapper.rewrite("." + k_stable_tied + "{a:b}") == ".TTTTTTTTTTT-,.UUUUUUUUUUU-{a:b}");
}

TEST_CASE("keeps the list when the last compound has a class or an id", "[theme_class_remapper]")
{
    auto remapper = make(beta_live());
    CHECK(remapper.rewrite(".Row.Solo{a:b}") == ".Row:is(.Solo,.SSSSSSSSSSS-){a:b}");
    CHECK(remapper.rewrite(".Solo#id{a:b}") == ":is(.Solo,.SSSSSSSSSSS-)#id{a:b}");
    CHECK(remapper.rewrite(".Solo > .Row{a:b}") == ":is(.Solo,.SSSSSSSSSSS-) > .Row{a:b}");
}

TEST_CASE("writes out an ancestor list when the last compound has none", "[theme_class_remapper]")
{
    auto remapper = make(beta_live());
    CHECK(remapper.rewrite(".Solo > a{a:b}") == ".Solo > a,.SSSSSSSSSSS- > a{a:b}");
    CHECK(remapper.rewrite(".Title .Solo *{a:b}") == ":is(.Title,.AAAAAAAAAAA-,.BBBBBBBBBBB-) .Solo *,:is(.Title,.AAAAAAAAAAA-,.BBBBBBBBBBB-) .SSSSSSSSSSS- *{a:b}");
    CHECK(remapper.rewrite(".Row .Solo a{a:b}") == ".Row :is(.Solo,.SSSSSSSSSSS-) a{a:b}");
    CHECK(remapper.rewrite(".Solo + a{a:b}") == ":is(.Solo,.SSSSSSSSSSS-) + a{a:b}");
    CHECK(remapper.rewrite(".Solo ~ b + a{a:b}") == ":is(.Solo,.SSSSSSSSSSS-) ~ b + a{a:b}");
}

TEST_CASE("keeps lists inside functional pseudo-classes", "[theme_class_remapper]")
{
    auto remapper = make(beta_live());
    CHECK(remapper.rewrite("a:not(.Solo){a:b}") == "a:not(:is(.Solo,.SSSSSSSSSSS-)){a:b}");
    CHECK(remapper.rewrite("a:has(b, .Solo){a:b}") == "a:has(b, :is(.Solo,.SSSSSSSSSSS-)){a:b}");
    CHECK(remapper.rewrite(":where(.Solo){a:b}") == ":where(:is(.Solo,.SSSSSSSSSSS-)){a:b}");
    CHECK(remapper.rewrite(".Solo:not(.Solo){a:b}") == ".Solo:not(:is(.Solo,.SSSSSSSSSSS-)),.SSSSSSSSSSS-:not(:is(.Solo,.SSSSSSSSSSS-)){a:b}");
}

TEST_CASE("splits selectors only at top-level commas", "[theme_class_remapper]")
{
    auto remapper = make(beta_live());
    CHECK(remapper.rewrite("/* x, y */ b,\n.Solo[t=\"a,b ]\"]:is(i, u) /* , */{a:b}") ==
          "/* x, y */ b,\n.Solo[t=\"a,b ]\"]:is(i, u),.SSSSSSSSSSS-[t=\"a,b ]\"]:is(i, u) /* , */{a:b}");
}

TEST_CASE("does not make an invalid selector list valid", "[theme_class_remapper]")
{
    auto remapper = make(beta_live());
    CHECK(remapper.rewrite(".Solo,,b{a:b}") == ":is(.Solo,.SSSSSSSSSSS-),,b{a:b}");
    CHECK(remapper.rewrite(".Solo,{a:b}") == ":is(.Solo,.SSSSSSSSSSS-),{a:b}");
    CHECK(remapper.rewrite(".Solo){a:b}") == ":is(.Solo,.SSSSSSSSSSS-)){a:b}");
    CHECK(remapper.rewrite("b >, b, .Solo{a:b}") == "b >, b, .Solo,.SSSSSSSSSSS-{a:b}");
}

TEST_CASE("writes out lists around nested rules only where the parent keeps its index", "[theme_class_remapper]")
{
    auto remapper = make(beta_live());
    CHECK(remapper.rewrite(".Solo{&:hover{a:b}}") == ".Solo,.SSSSSSSSSSS-{&:hover{a:b}}");
    CHECK(remapper.rewrite("a.Solo{&:hover{a:b}}") == "a:is(.Solo,.SSSSSSSSSSS-){&:hover{a:b}}");
    CHECK(remapper.rewrite(".Solo a{&:hover{a:b}}") == ":is(.Solo,.SSSSSSSSSSS-) a{&:hover{a:b}}");
    CHECK(remapper.rewrite("a.Solo{b:url({);c:\"{\"/*{*/}i{&:hover{a:b}}") == "a.Solo,a.SSSSSSSSSSS-{b:url({);c:\"{\"/*{*/}i{&:hover{a:b}}");
    CHECK(remapper.rewrite(".x{&.Solo{a:b} > .Solo{a:b}}") == ".x{&:is(.Solo,.SSSSSSSSSSS-){a:b} > .Solo,> .SSSSSSSSSSS-{a:b}}");
}

TEST_CASE("limits how many selectors a rule can grow to", "[theme_class_remapper]")
{
    auto remapper = make(beta_live());
    std::string css;
    for (int i = 0; i < 200; i++) css += (i ? ",.r" : ".r") + std::to_string(i) + " .Solo";
    const auto out = remapper.rewrite(css + "{a:b}");
    CHECK(out.find(".r55 .Solo,.r55 .SSSSSSSSSSS-,") != std::string::npos);
    CHECK(out.find(".r56 :is(.Solo,.SSSSSSSSSSS-),") != std::string::npos);
}

TEST_CASE("rewriting written out lists again adds nothing", "[theme_class_remapper]")
{
    auto remapper = make(beta_live());
    for (const std::string css : { ".Title.Solo{a:b}", ".Title .Solo a{a:b}", ".Solo, .Title:not(.Solo) > b{a:b}", "a.Solo{&:hover{a:b}}" }) {
        const auto once = remapper.rewrite(css);
        CHECK(remapper.rewrite(once) == once);
    }
}
