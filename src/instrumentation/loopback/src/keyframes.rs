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

// Steam's CSS modules export `@keyframes` names next to class names, and the two cannot be told
// apart in the script that holds the exports. Its style sheets can: a name that only ever follows
// `@keyframes`, and is never a class selector, is an animation name.

use std::collections::HashSet;
use std::path::Path;
use std::sync::OnceLock;

#[inline]
fn is_ident_char(c: u8) -> bool {
    c.is_ascii_alphanumeric() || c == b'_' || c == b'-'
}

fn ident_end(css: &[u8], mut p: usize) -> usize {
    while p < css.len() && is_ident_char(css[p]) {
        p += 1;
    }
    p
}

/// The name of the `@keyframes` (or `@-webkit-keyframes`) rule that starts at `at`, if one does.
fn keyframes_name(css: &[u8], at: usize) -> Option<&[u8]> {
    let rest = css.get(at + 1..)?;
    let rest = rest.strip_prefix(b"-webkit-").unwrap_or(rest);
    let rest = rest.strip_prefix(b"keyframes")?;
    let ws = rest.iter().take_while(|b| b.is_ascii_whitespace()).count();
    if ws == 0 {
        return None;
    }
    let name = &rest[ws..];
    let end = ident_end(name, 0);
    (end > 0).then(|| &name[..end])
}

/// The names the given style sheets use for `@keyframes` rules and never as a class selector.
fn animation_only<S: AsRef<[u8]>>(sheets: &[S]) -> HashSet<Vec<u8>> {
    let mut names: HashSet<Vec<u8>> = HashSet::new();
    for sheet in sheets {
        let css = sheet.as_ref();
        let mut p = 0usize;
        while let Some(rel) = css[p..].iter().position(|&b| b == b'@') {
            p += rel;
            if let Some(name) = keyframes_name(css, p) {
                names.insert(name.to_vec());
            }
            p += 1;
        }
    }
    if names.is_empty() {
        return names;
    }

    // A second pass, so a class selector in one sheet rules out a name declared in another.
    for sheet in sheets {
        let css = sheet.as_ref();
        let mut p = 0usize;
        while let Some(rel) = css[p..].iter().position(|&b| b == b'.') {
            p += rel + 1;
            let end = ident_end(css, p);
            if end > p {
                names.remove(&css[p..end]);
                p = end;
            }
        }
    }
    names
}

fn read_sheets(dir: &Path) -> Vec<Vec<u8>> {
    let Ok(entries) = std::fs::read_dir(dir) else {
        log::warn!("keyframes: cannot list {}", dir.display());
        return Vec::new();
    };
    entries
        .flatten()
        .map(|entry| entry.path())
        .filter(|path| path.extension().is_some_and(|ext| ext == "css"))
        .filter_map(|path| std::fs::read(path).ok())
        .collect()
}

/// Names from Steam's own style sheets that are animation names and nothing else.
/// Read once: the sheets only change with a client update, which restarts the process.
pub fn animation_only_names() -> &'static HashSet<Vec<u8>> {
    static NAMES: OnceLock<HashSet<Vec<u8>>> = OnceLock::new();
    NAMES.get_or_init(|| {
        let t0 = std::time::Instant::now();
        let sheets = read_sheets(&crate::url::steamui_path().join("css"));
        let names = animation_only(&sheets);
        log::info!(
            "keyframes: {} animation-only name(s) in {} style sheet(s), {:.2}ms",
            names.len(),
            sheets.len(),
            t0.elapsed().as_secs_f64() * 1000.0,
        );
        names
    })
}

#[cfg(test)]
mod tests {
    use super::*;

    fn names(sheets: &[&str]) -> Vec<String> {
        let mut out: Vec<String> = animation_only(sheets)
            .into_iter()
            .map(|name| String::from_utf8(name).unwrap())
            .collect();
        out.sort();
        out
    }

    #[test]
    fn keeps_a_name_only_used_for_keyframes() {
        let css = "._2abc{animation:_3nfC3h6b3ggmMPL1nP37YZ 1s}@keyframes _3nfC3h6b3ggmMPL1nP37YZ{0%{opacity:0}to{opacity:1}}";
        assert_eq!(names(&[css]), ["_3nfC3h6b3ggmMPL1nP37YZ"]);
    }

    #[test]
    fn drops_a_name_that_is_also_a_class() {
        let css = "._2xvrsayL_RcEFyqGFvBu4N{animation:_2xvrsayL_RcEFyqGFvBu4N 1s}@keyframes _2xvrsayL_RcEFyqGFvBu4N{to{opacity:0}}";
        assert!(names(&[css]).is_empty());
    }

    #[test]
    fn drops_a_name_that_is_a_class_in_another_sheet() {
        let a = "@keyframes ioCYZzrMW1sGR7VpkN806{to{opacity:0}}";
        let b = ".Parent.ioCYZzrMW1sGR7VpkN806:hover{color:red}";
        assert!(names(&[a, b]).is_empty());
        assert!(names(&[b, a]).is_empty());
    }

    #[test]
    fn reads_prefixed_and_spaced_rules() {
        let css = "@-webkit-keyframes rg81nzgOXfwG175buoVFR{to{top:0}}\n@keyframes   -Qu9XW8iGoKiYxflCDUb- {to{top:0}}";
        assert_eq!(names(&[css]), ["-Qu9XW8iGoKiYxflCDUb-", "rg81nzgOXfwG175buoVFR"]);
    }

    #[test]
    fn ignores_other_at_rules_and_decimals() {
        let css = "@media (min-width:1px){.a{transition:.5s}}@keyframesX{}@keyframes{}@keyframes Vo179IEU6N5e6421ih5zK{12.5%{top:0}}";
        assert_eq!(names(&[css]), ["Vo179IEU6N5e6421ih5zK"]);
    }

    #[test]
    fn empty_without_sheets() {
        assert!(names(&[]).is_empty());
        assert!(names(&["", "@"]).is_empty());
    }
}
