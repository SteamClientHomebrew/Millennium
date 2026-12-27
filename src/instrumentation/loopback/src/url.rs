use std::path::{Component, Path, PathBuf};

fn path_after_host(url: &str) -> Option<&str> {
    let rest = url
        .strip_prefix("http://")
        .or_else(|| url.strip_prefix("https://"))?;
    let rest = rest.strip_prefix("steamloopback.host")?;
    if !rest.is_empty() && !rest.starts_with('/') {
        return None;
    }
    Some(rest)
}

fn ext_before_query(path: &str) -> &str {
    let q = path.find('?').unwrap_or(path.len());
    let before = &path[..q];
    let dot = before.rfind('.').unwrap_or(before.len());
    &before[dot..]
}

pub fn is_steamloopback_patchable(url: &str) -> bool {
    path_after_host(url).is_some()
}

pub fn is_js_url(url: &str) -> bool {
    matches!(
        path_after_host(url).map(ext_before_query),
        Some(".js") | Some(".mjs")
    )
}

pub fn mime_type_for_url(url: &str) -> &'static std::ffi::CStr {
    let path = path_after_host(url).unwrap_or("");
    match ext_before_query(path) {
        ".js" | ".mjs" => c"application/javascript",
        ".css" => c"text/css",
        ".json" => c"application/json",
        ".html" | ".htm" => c"text/html",
        ".svg" => c"image/svg+xml",
        ".wasm" => c"application/wasm",
        ".png" => c"image/png",
        ".jpg" | ".jpeg" => c"image/jpeg",
        ".gif" => c"image/gif",
        ".ico" => c"image/x-icon",
        ".ttf" => c"font/ttf",
        ".woff" => c"font/woff",
        ".woff2" => c"font/woff2",
        // Steam answers a route with its index page, and a route has no file extension to go by.
        // As application/octet-stream, the browser would download the page instead of showing it.
        _ if path.starts_with("/routes/") => c"text/html",
        _ => c"application/octet-stream",
    }
}

#[cfg(windows)]
fn steam_install_path() -> PathBuf {
    use std::sync::OnceLock;
    static PATH: OnceLock<PathBuf> = OnceLock::new();
    PATH.get_or_init(|| {
        (|| -> Option<PathBuf> {
            use winreg::enums::HKEY_CURRENT_USER;
            use winreg::RegKey;
            let hkcu = RegKey::predef(HKEY_CURRENT_USER);
            let key = hkcu.open_subkey("Software\\Valve\\Steam").ok()?;
            let path: String = key.get_value("SteamPath").ok()?;
            Some(PathBuf::from(path))
        })()
        .unwrap_or_else(|| PathBuf::from("C:\\Program Files (x86)\\Steam"))
    })
    .clone()
}

#[cfg(not(any(windows, target_os = "macos")))]
fn steam_install_path() -> PathBuf {
    let home = std::env::var("HOME").unwrap_or_else(|_| "/home".into());
    PathBuf::from(home).join(".steam/steam")
}

#[cfg(target_os = "macos")]
fn steam_install_path() -> PathBuf {
    // The browser runs from Steam.app/Contents/Frameworks/Steam Helper.app/Contents/MacOS.
    std::env::current_exe()
        .ok()
        .and_then(|exe| exe.ancestors().nth(5).map(|contents| contents.join("MacOS")))
        .unwrap_or_default()
}

pub fn local_path_from_lb_url(url: &str) -> Option<PathBuf> {
    let host_end = url.find("steamloopback.host")?;
    let slash = url[host_end..].find('/')? + host_end;
    let path = &url[slash..];
    let path = &path[..path.find('?').unwrap_or(path.len())];
    let rel = path.trim_start_matches('/');

    if rel.is_empty() {
        return None;
    }

    let mut sanitized = PathBuf::new();
    for component in Path::new(rel).components() {
        match component {
            Component::Normal(part) => sanitized.push(part),
            _ => return None,
        }
    }

    Some(steam_install_path().join("steamui").join(sanitized))
}

#[cfg(test)]
mod tests {
    use super::{local_path_from_lb_url, mime_type_for_url};

    #[test]
    fn resolves_a_normal_asset_path() {
        let resolved = local_path_from_lb_url("https://steamloopback.host/css/skin.css").unwrap();
        assert!(resolved.ends_with("steamui/css/skin.css"));
    }

    #[test]
    fn rejects_parent_directory_traversal() {
        assert!(local_path_from_lb_url("https://steamloopback.host/../../etc/passwd").is_none());
        assert!(local_path_from_lb_url("https://steamloopback.host/css/../../../etc/passwd").is_none());
    }

    #[cfg(windows)]
    #[test]
    fn rejects_windows_absolute_paths() {
        assert!(local_path_from_lb_url("https://steamloopback.host/C:/Windows/win.ini").is_none());
        assert!(local_path_from_lb_url("https://steamloopback.host/\\\\server\\share\\file").is_none());
    }

    #[test]
    fn serves_routes_as_html() {
        for route in ["library/tab/PS5", "library/home", "steamweb", "library/tab/PS5?a=1", "library/collection/v1.0"] {
            assert_eq!(mime_type_for_url(&format!("https://steamloopback.host/routes/{route}")), c"text/html");
        }
    }

    #[test]
    fn keeps_the_type_of_files() {
        assert_eq!(mime_type_for_url("https://steamloopback.host/index.html?a=1"), c"text/html");
        assert_eq!(mime_type_for_url("https://steamloopback.host/library.js"), c"application/javascript");
        assert_eq!(mime_type_for_url("https://steamloopback.host/routes/library/chunk.js"), c"application/javascript");
        assert_eq!(mime_type_for_url("https://steamloopback.host/assets/unknown"), c"application/octet-stream");
    }

    #[test]
    fn rejects_empty_path() {
        assert!(local_path_from_lb_url("https://steamloopback.host/").is_none());
    }
}
