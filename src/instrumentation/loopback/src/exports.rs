use oxc_allocator::Allocator;
use oxc_ast::ast::{Expression, ObjectPropertyKind, PropertyKey, Statement};
use oxc_parser::Parser;
use oxc_span::{GetSpan, SourceType};
use regex::Regex;
use std::collections::HashMap;
use std::sync::OnceLock;

use crate::wrappers;

const INTERNAL_PREFIX: &str = "__millennium_internal_";
const CLASS_MAP_PREFIX: &str = "__millennium_classmap_";
const COMPAT_PREFIX: &str = "__millennium_compat_";
const EXPORT_ALL_PREFIX: &str = "__millennium_x_";
const WRAPPER_CALLEES: &[&str] = &["forwardRef", "memo", "lazy", "observer"];
const ESM_TAIL_BYTES: usize = 256 * 1024;
const MIN_CLASS_MAP_PROPERTIES: usize = 3;
const MIN_HASH_CONSTANTS: usize = 20;

struct InternalDef {
    name: &'static str,
    needle: &'static str,
    pattern: &'static str,
}

const INTERNALS: &[InternalDef] = &[
    InternalDef {
        name: LIBRARY_CONTEXT_MENU,
        needle: "{navigator:",
        pattern: r"^function [\w$]+\([\w$]+\)\{let [\w$]+=[\w$]+\(\),[\w$]+=[\w$]+\(\);return\(0,[\w$]+\.jsx\)\([\w$]+,\{navigator:[\w$]+,instance:[\w$]+,\.\.\.[\w$]+\}\)\}$",
    },
    InternalDef {
        name: "LibraryItemSortMetric",
        needle: "sortByType:",
        pattern: r"^[\w$]+\(function\([\w$]+\)\{let\{app:[\w$]+,sortByType:[\w$]+,context:[\w$]+,id:[\w$]+,onClick:[\w$]+\}=[\w$]+;",
    },
];

const LIBRARY_CONTEXT_MENU: &str = "LibraryContextMenu";
const LIBRARY_CONTEXT_MENU_MARKER: &str = "function __millennium_library_context_menu_marker(){return\"().LibraryContextMenu\"}";

fn internal_patterns() -> &'static Vec<Regex> {
    static PATTERNS: OnceLock<Vec<Regex>> = OnceLock::new();
    PATTERNS.get_or_init(|| INTERNALS.iter().map(|def| Regex::new(def.pattern).expect("internal pattern must compile")).collect())
}

fn class_hash() -> &'static Regex {
    static HASH: OnceLock<Regex> = OnceLock::new();
    HASH.get_or_init(|| Regex::new(r"^[A-Za-z0-9_-]{11,12}-$").expect("class hash pattern must compile"))
}

fn hash_literal_counter() -> &'static Regex {
    static COUNTER: OnceLock<Regex> = OnceLock::new();
    COUNTER.get_or_init(|| Regex::new(r"`[A-Za-z0-9_-]{11,12}-`").expect("hash literal pattern must compile"))
}

fn first_class_token(value: &str) -> Option<&str> {
    let token = value.split(' ').next()?;
    class_hash().is_match(token).then_some(token)
}

fn string_value<'a>(expression: &'a Expression<'a>) -> Option<&'a str> {
    match expression {
        Expression::StringLiteral(literal) => Some(literal.value.as_str()),
        Expression::TemplateLiteral(template) if template.expressions.is_empty() => {
            template.quasis.first().and_then(|quasi| quasi.value.cooked.as_ref()).map(|cooked| cooked.as_str())
        }
        _ => None,
    }
}

fn has_esm_exports(text: &str) -> bool {
    let mut start = text.len().saturating_sub(ESM_TAIL_BYTES);
    while !text.is_char_boundary(start) {
        start += 1;
    }
    text[start..].contains("export{")
}

fn is_component_like(expression: &Expression) -> bool {
    match expression {
        Expression::FunctionExpression(_) | Expression::ArrowFunctionExpression(_) | Expression::ClassExpression(_) => true,
        Expression::CallExpression(call) => {
            let wrapped_callee = match &call.callee {
                Expression::Identifier(identifier) => WRAPPER_CALLEES.contains(&identifier.name.as_str()),
                Expression::StaticMemberExpression(member) => WRAPPER_CALLEES.contains(&member.property.name.as_str()),
                _ => false,
            };
            wrapped_callee
                || call.arguments.iter().any(|argument| {
                    matches!(
                        argument.as_expression(),
                        Some(Expression::FunctionExpression(_) | Expression::ArrowFunctionExpression(_) | Expression::ClassExpression(_))
                    )
                })
        }
        _ => false,
    }
}

fn is_class_factory_call(expression: &Expression, constants: &HashMap<&str, &str>) -> bool {
    let Expression::CallExpression(call) = expression else { return false };
    matches!(call.arguments.as_slice(), [argument] if matches!(argument.as_expression(), Some(Expression::Identifier(reference)) if constants.contains_key(reference.name.as_str())))
}

fn has_candidate(text: &str) -> bool {
    if INTERNALS.iter().any(|def| text.contains(def.needle)) {
        return true;
    }
    wrappers::has_candidate(text) || hash_literal_counter().find_iter(text).take(MIN_HASH_CONSTANTS).count() >= MIN_HASH_CONSTANTS
}

struct Found {
    binding: String,
    internal: usize,
}

struct Analysis {
    found: Vec<Found>,
    class_maps: Vec<String>,
    wrappers: Vec<wrappers::Wrapper>,
    react: Option<String>,
    all: Vec<String>,
}

fn analyse(text: &str) -> Result<Analysis, String> {
    let allocator = Allocator::default();
    let parsed = Parser::new(&allocator, text, SourceType::mjs()).parse();
    if parsed.panicked || !parsed.errors.is_empty() {
        let first = parsed.errors.first().map(|error| error.to_string()).unwrap_or_else(|| "parser panicked".to_string());
        return Err(format!("{} error(s), first: {}", parsed.errors.len(), first));
    }

    let mut constants: HashMap<&str, &str> = HashMap::new();
    for statement in &parsed.program.body {
        let Statement::VariableDeclaration(declaration) = statement else { continue };
        for declarator in &declaration.declarations {
            let (Some(name), Some(init)) = (declarator.id.get_identifier_name(), declarator.init.as_ref()) else { continue };
            if let Some(hash) = string_value(init).and_then(first_class_token) {
                constants.insert(name.as_str(), hash);
            }
        }
    }

    let patterns = internal_patterns();
    let mut matches: Vec<Vec<String>> = vec![Vec::new(); INTERNALS.len()];
    let mut class_maps: Vec<String> = Vec::new();

    let mut consider = |binding: &str, source: &str| {
        for (index, def) in INTERNALS.iter().enumerate() {
            if source.contains(def.needle) && patterns[index].is_match(source) {
                matches[index].push(binding.to_string());
            }
        }
    };

    for statement in &parsed.program.body {
        match statement {
            Statement::FunctionDeclaration(function) => {
                if let Some(id) = &function.id {
                    consider(id.name.as_str(), &text[function.span.start as usize..function.span.end as usize]);
                }
            }
            Statement::VariableDeclaration(declaration) => {
                for declarator in &declaration.declarations {
                    let (Some(name), Some(init)) = (declarator.id.get_identifier_name(), declarator.init.as_ref()) else { continue };
                    match init {
                        Expression::FunctionExpression(_) | Expression::ArrowFunctionExpression(_) | Expression::ClassExpression(_) | Expression::CallExpression(_) => {
                            let span = init.span();
                            consider(name.as_str(), &text[span.start as usize..span.end as usize]);
                        }
                        Expression::ObjectExpression(object) => {
                            let mut total = 0usize;
                            let mut hashed = 0usize;
                            for property in &object.properties {
                                let ObjectPropertyKind::ObjectProperty(property) = property else { continue };
                                if property.computed || !matches!(property.key, PropertyKey::StaticIdentifier(_) | PropertyKey::StringLiteral(_)) {
                                    continue;
                                }
                                total += 1;
                                let resolved = match &property.value {
                                    Expression::Identifier(reference) => constants.get(reference.name.as_str()).copied(),
                                    other => string_value(other).and_then(first_class_token),
                                };
                                if resolved.is_some() {
                                    hashed += 1;
                                }
                            }
                            if hashed >= MIN_CLASS_MAP_PROPERTIES && hashed * 10 >= total * 6 {
                                class_maps.push(name.to_string());
                            }
                        }
                        _ => {}
                    }
                }
            }
            _ => {}
        }
    }

    let mut found = Vec::new();
    for (index, bindings) in matches.into_iter().enumerate() {
        match bindings.len() {
            0 => {}
            1 => found.push(Found { binding: bindings.into_iter().next().unwrap(), internal: index }),
            count => log::warn!("internal '{}' matched {} bindings, not exporting", INTERNALS[index].name, count),
        }
    }
    let mut exported_locals: std::collections::HashSet<String> = std::collections::HashSet::new();
    let mut is_module = false;
    for statement in &parsed.program.body {
        match statement {
            Statement::ExportNamedDeclaration(declaration) => {
                is_module = true;
                for specifier in &declaration.specifiers {
                    exported_locals.insert(specifier.local.name().to_string());
                }
                match &declaration.declaration {
                    Some(oxc_ast::ast::Declaration::FunctionDeclaration(function)) => {
                        if let Some(id) = &function.id {
                            exported_locals.insert(id.name.to_string());
                        }
                    }
                    Some(oxc_ast::ast::Declaration::ClassDeclaration(class)) => {
                        if let Some(id) = &class.id {
                            exported_locals.insert(id.name.to_string());
                        }
                    }
                    _ => {}
                }
            }
            Statement::ExportDefaultDeclaration(_) | Statement::ExportAllDeclaration(_) => is_module = true,
            _ => {}
        }
    }
    for item in &found {
        exported_locals.insert(item.binding.clone());
    }
    for binding in &class_maps {
        exported_locals.insert(binding.clone());
    }

    let mut all: Vec<String> = Vec::new();
    if is_module {
        let mut seen: std::collections::HashSet<String> = std::collections::HashSet::new();
        let mut push = |name: &str| {
            if !exported_locals.contains(name) && seen.insert(name.to_string()) {
                all.push(name.to_string());
            }
        };
        for statement in &parsed.program.body {
            match statement {
                Statement::FunctionDeclaration(function) => {
                    if let Some(id) = &function.id {
                        push(id.name.as_str());
                    }
                }
                Statement::ClassDeclaration(class) => {
                    if let Some(id) = &class.id {
                        push(id.name.as_str());
                    }
                }
                Statement::VariableDeclaration(declaration) => {
                    for declarator in &declaration.declarations {
                        let (Some(name), Some(init)) = (declarator.id.get_identifier_name(), declarator.init.as_ref()) else { continue };
                        if is_component_like(init) || is_class_factory_call(init, &constants) {
                            push(name.as_str());
                        }
                    }
                }
                _ => {}
            }
        }
    }

    let (wrappers, react) = if wrappers::has_candidate(text) {
        (wrappers::find(&parsed.program, text), wrappers::react_alias(&parsed.program, text))
    } else {
        (Vec::new(), None)
    };
    Ok(Analysis { found, class_maps, wrappers, react, all })
}

pub fn patch(name: &str, content: &[u8]) -> (Vec<u8>, usize) {
    let Ok(text) = std::str::from_utf8(content) else {
        return (content.to_vec(), 0);
    };
    if !has_esm_exports(text) {
        if let Some(patched) = wrappers::patch_webpack_root_menu(text) {
            log::info!("{}: wrapping the Steam root menu content", name);
            return (patched.into_bytes(), 1);
        }
    }
    if !has_candidate(text) && !has_esm_exports(text) {
        return (content.to_vec(), 0);
    }
    let Analysis { found, class_maps, wrappers: wrap_targets, react, all } = match analyse(text) {
        Ok(analysis) => analysis,
        Err(reason) => {
            log::warn!("{}: not exporting internals or wrapping components, the file does not parse ({})", name, reason);
            return (content.to_vec(), 0);
        }
    };
    let wrap_source = match (&react, wrap_targets.is_empty()) {
        (Some(alias), false) => Some(wrappers::apply(text, &wrap_targets, alias)),
        (None, false) => {
            log::warn!("{}: found {} wrapper target(s) but no React alias, not wrapping", name, wrap_targets.len());
            None
        }
        _ => None,
    };
    let wrapped = if wrap_source.is_some() { wrap_targets.len() } else { 0 };
    if found.is_empty() && class_maps.is_empty() && all.is_empty() && wrapped == 0 {
        return (content.to_vec(), 0);
    }

    let mut specifiers: Vec<String> = found.iter().map(|f| format!("{} as {}{}", f.binding, INTERNAL_PREFIX, INTERNALS[f.internal].name)).collect();
    specifiers.extend(class_maps.iter().enumerate().map(|(index, binding)| format!("{} as {}{}", binding, CLASS_MAP_PREFIX, index)));

    specifiers.extend(all.iter().map(|binding| format!("{} as {}{}", binding, EXPORT_ALL_PREFIX, binding)));

    let count = specifiers.len() + wrapped;
    if wrapped > 0 {
        log::info!("{}: wrapping {} component(s) [{}]", name, wrapped, wrap_targets.iter().map(|w| format!("{}={}", w.key, w.binding)).collect::<Vec<_>>().join(", "));
    }
    log::info!(
        "{}: exporting {} internal(s) [{}] and {} class map(s)",
        name,
        found.len(),
        found.iter().map(|f| INTERNALS[f.internal].name).collect::<Vec<_>>().join(", "),
        class_maps.len()
    );
    if !all.is_empty() {
        log::info!("{}: exporting {} additional binding(s)", name, all.len());
    }

    let exports_library_context_menu = found.iter().any(|f| INTERNALS[f.internal].name == LIBRARY_CONTEXT_MENU);
    if exports_library_context_menu {
        specifiers.push(format!("__millennium_library_context_menu_marker as {}{}", COMPAT_PREFIX, LIBRARY_CONTEXT_MENU));
    }

    let base = wrap_source.as_deref().unwrap_or(text);
    let mut out = Vec::with_capacity(base.len() + 160 + count * 48);
    out.extend_from_slice(base.as_bytes());
    if exports_library_context_menu {
        out.extend_from_slice(format!("\n{}\n", LIBRARY_CONTEXT_MENU_MARKER).as_bytes());
    }
    if !specifiers.is_empty() {
        out.extend_from_slice(format!("\nexport{{{}}};\n", specifiers.join(",")).as_bytes());
    }
    (out, count)
}

#[cfg(test)]
mod tests {
    use super::*;

    fn patched(source: &str) -> (String, usize) {
        let (out, count) = patch("test.js", source.as_bytes());
        (String::from_utf8(out).unwrap(), count)
    }

    #[test]
    fn exports_a_matching_call_expression_as_an_internal() {
        let source = "var a=1,ama=V(function(e){let{app:t,sortByType:n,context:r,id:i,onClick:o}=e;return null});export{a as unrelated};";
        let (out, count) = patched(source);
        assert_eq!(count, 1);
        assert!(out.ends_with("export{ama as __millennium_internal_LibraryItemSortMetric};\n"));
        assert!(crate::syntax::check(&out).is_empty());
    }

    #[test]
    fn exports_the_library_context_menu_wrapper_with_a_marker_for_older_plugins() {
        let source = "function kG(e){let t=yA(),n=HN();return(0,Y.jsx)(AG,{navigator:t,instance:n,...e})}var AG=class extends q.Component{};";
        let (out, count) = patched(source);
        assert_eq!(count, 1);
        assert!(out.contains("kG as __millennium_internal_LibraryContextMenu"));
        assert!(out.contains("__millennium_library_context_menu_marker as __millennium_compat_LibraryContextMenu"));
        assert!(out.contains("().LibraryContextMenu"));
        assert!(crate::syntax::check(&out).is_empty());
    }

    #[test]
    fn exports_components_and_internals_together() {
        let source = "var yV=1,bV=class extends q.Component{OnChange(e){this.props.onSortChangeCallback(e.data)}render(){}};var d7=class extends q.Component{};var ama=V(function(e){let{app:t,sortByType:n,context:r,id:i,onClick:a}=e;return null});export{yV as one};";
        let (out, count) = patched(source);
        assert_eq!(count, 3);
        assert!(out.contains("bV as __millennium_x_bV"));
        assert!(out.contains("d7 as __millennium_x_d7"));
        assert!(out.contains("ama as __millennium_internal_LibraryItemSortMetric"));
        assert!(!out.contains("ama as __millennium_x_ama"));
        assert!(crate::syntax::check(&out).is_empty());
    }

    #[test]
    fn ignores_unrelated_call_expressions_and_classes() {
        let source = "var a=V(function(e){let{app:t,other:n}=e;return t});var b=class extends q.Component{OnChange(e){this.props.onChange(e)}};";
        let (out, count) = patched(source);
        assert_eq!(count, 0);
        assert_eq!(out, source);
    }

    #[test]
    fn exports_every_top_level_component_in_an_es_module() {
        let source = "function a(e){return e}class b{}var c=class{},d=(e)=>e,f=U.forwardRef(function(e,t){return e}),g=memo(h),i=5,j={k:1},l=foo();export{a as keep};";
        let (out, _) = patched(source);
        for binding in ["b", "c", "d", "f", "g"] {
            assert!(out.contains(&format!("{} as __millennium_x_{}", binding, binding)), "missing {}", binding);
        }
        for binding in ["a", "i", "j", "l"] {
            assert!(!out.contains(&format!("{} as __millennium_x_{}", binding, binding)), "unexpected {}", binding);
        }
        assert!(crate::syntax::check(&out).is_empty());
    }

    #[test]
    fn does_not_export_a_binding_twice() {
        let source = "function a(e){return e}var b=class extends q.Component{OnChange(e){this.props.onSortChangeCallback(e.data)}};export{a as one,b as two};";
        let (out, _) = patched(source);
        assert!(!out.contains("__millennium_x_a"));
        assert!(!out.contains("__millennium_x_b"));
    }

    #[test]
    fn leaves_scripts_without_exports_alone() {
        let source = "function a(e){return e}var b=class{};(function(){})();";
        let (out, count) = patched(source);
        assert_eq!(count, 0);
        assert_eq!(out, source);
    }

    #[test]
    fn leaves_other_navigator_wrappers_alone() {
        let source = "function kG(e){let t=yA();return(0,Y.jsx)(AG,{navigator:t,...e})}";
        let (out, count) = patched(source);
        assert_eq!(count, 0);
        assert_eq!(out, source);
    }

    #[test]
    fn exports_an_arrow_function_from_a_variable_list() {
        let source = "var a=1,FB=e=>{let{className:t,children:n}=e;return t};export{a as one};";
        let (out, count) = patched(source);
        assert_eq!(count, 1);
        assert!(out.contains("FB as __millennium_x_FB"));
        assert!(crate::syntax::check(&out).is_empty());
    }

    #[test]
    fn exports_class_maps_built_from_hash_constants() {
        let mut source = String::new();
        for i in 0..24 {
            source.push_str(&format!("var h{}=`{}aaaaaaaaaa-`;", i, (b'a' + (i % 26) as u8) as char));
        }
        source.push_str("var M={Foo:h0,Bar:h1,Baz:h2,Qux:`bbbbbbbbbbb-`};");
        let (out, count) = patched(&source);
        assert_eq!(count, 1);
        assert!(out.contains("export{M as __millennium_classmap_0};"));
        assert!(crate::syntax::check(&out).is_empty());
    }

    #[test]
    fn exports_class_maps_whose_hashes_have_a_leading_underscore() {
        let mut source = String::new();
        for i in 0..24 {
            source.push_str(&format!("var h{}=`{}aaaaaaaaaa-`;", i, (b'a' + (i % 26) as u8) as char));
        }
        source.push_str("var M={Foo:`_5TOP1rhjK9g-`,Bar:`_6e5Lw2oBEA8-`,Baz:`_7IQ7dO6JJsQ-`,Qux:`bbbbbbbbbbb-`};");
        let (out, count) = patched(&source);
        assert_eq!(count, 1);
        assert!(out.contains("export{M as __millennium_classmap_0};"));
    }

    #[test]
    fn exports_a_class_factory_call_made_from_a_hash_constant() {
        let source = "var c=`ccccccccccc-`;var mC=oue(c);export{c as one};";
        let (out, count) = patched(source);
        assert_eq!(count, 1);
        assert!(out.contains("mC as __millennium_x_mC"));
        assert!(crate::syntax::check(&out).is_empty());
    }

    #[test]
    fn exports_a_class_factory_call_from_a_longer_var_list() {
        let source = "var c=`_ccccccccccc-`;var mC=oue(c),Xgt=1,Zgt=void 0;export{Xgt as one};";
        let (out, _) = patched(source);
        assert!(out.contains("mC as __millennium_x_mC"));
        assert!(!out.contains("Zgt as __millennium_x_Zgt"));
    }

    #[test]
    fn does_not_export_calls_that_are_not_class_factories() {
        let source = "var a=`aaaaaaaaaaa-`;var mC=other(1,2),nC=other(zzz);export{a as one};";
        let (out, count) = patched(source);
        assert_eq!(count, 0);
        assert_eq!(out, source);
    }

    #[test]
    fn exports_a_class_expression_bound_to_a_variable() {
        let source = "var zXn=class e extends q.Component{parser;render(){return null}},other=1;export{other as one};";
        let (out, count) = patched(source);
        assert_eq!(count, 1);
        assert!(out.contains("zXn as __millennium_x_zXn"));
        assert!(crate::syntax::check(&out).is_empty());
    }

    #[test]
    fn leaves_a_candidate_that_does_not_parse_untouched() {
        let source = "function kG(e){let t=yA(),n=HN();return(0,Y.jsx)(AG,{navigator:t,instance:n,...e})}}}";
        let (out, count) = patched(source);
        assert_eq!(count, 0);
        assert_eq!(out, source);
        assert!(analyse(source).is_err());
    }

    #[test]
    fn leaves_unrelated_files_untouched() {
        let source = "function add(a,b){return a+b}export{add};";
        let (out, count) = patched(source);
        assert_eq!(count, 0);
        assert_eq!(out, source);
    }

    #[test]
    fn skips_an_internal_that_matches_more_than_once() {
        let source = "function a(e){return{routePath:e.match?.path}}function b(e){return{routePath:e.match?.path}}";
        let (out, count) = patched(source);
        assert_eq!(count, 0);
        assert_eq!(out, source);
    }

    #[test]
    fn exports_from_a_real_steamui_directory() {
        let Ok(dir) = std::env::var("MILLENNIUM_STEAMUI_DIR") else { return };
        let mut internals: HashMap<String, usize> = HashMap::new();
        let mut class_maps = 0usize;
        let mut files = 0usize;
        let mut invalid = Vec::new();
        let started = std::time::Instant::now();

        for entry in std::fs::read_dir(&dir).unwrap().flatten() {
            let path = entry.path();
            if path.extension().and_then(|e| e.to_str()) != Some("js") {
                continue;
            }
            let content = std::fs::read(&path).unwrap();
            let name = path.file_name().unwrap().to_string_lossy().to_string();
            let before = std::time::Instant::now();
            let (out, count) = patch(&name, &content);
            let elapsed = before.elapsed().as_millis();
            if count == 0 {
                continue;
            }
            files += 1;
            let text = std::str::from_utf8(&out).unwrap();
            if !crate::syntax::check(text).is_empty() {
                invalid.push(name.clone());
            }
            let additional = text.matches(EXPORT_ALL_PREFIX).count();
            if additional > 0 {
                println!("  {} additional binding(s) in {} ({} ms)", additional, name, elapsed);
            }
            let tail = text.rfind("\nexport{").map(|index| &text[index..]).unwrap_or("");
            for specifier in tail.trim().trim_start_matches("export{").trim_end_matches("};").split(',') {
                if let Some((binding, alias)) = specifier.split_once(" as ") {
                    if let Some(internal) = alias.strip_prefix(INTERNAL_PREFIX) {
                        println!("  {} -> {} ({} ms) in {}", internal, binding, elapsed, name);
                        *internals.entry(internal.to_string()).or_default() += 1;
                    } else if alias.starts_with(CLASS_MAP_PREFIX) {
                        class_maps += 1;
                    }
                }
            }
        }
        println!("files patched: {}, class maps: {}, total {} ms, invalid: {:?}", files, class_maps, started.elapsed().as_millis(), invalid);
        assert!(invalid.is_empty());
        for def in INTERNALS {
            assert_eq!(internals.get(def.name).copied().unwrap_or(0), 1, "{} should be exported exactly once", def.name);
        }
    }

    #[test]
    fn ignores_nested_functions() {
        let source = "function outer(){function bL(e){let{nProgress:t,nTransitionSec:n=1,margin:r=`none`}=e;return t}return bL}";
        let (_, count) = patched(source);
        assert_eq!(count, 0);
    }
}
