//! A work machine's menu (Go: workmachine.go). A work machine (the EA Linux
//! laptop, the work Mac) never reaches home services (AT-7), so it can't sign
//! in to the tree API. Its menu is trees/profile-<PROFILE_NUM>-menu.json in
//! romaine-life/at, read from the repo's private GitHub copy with the
//! machine's own GitHub login, from the same checkout the shell's `at` reads.
//! Saving pushes the next version to the GitHub copy's main. The home PCs run
//! Windows; the work machines don't.

use std::path::{Path, PathBuf};
use std::process::Command;

use serde_json::Value;

use crate::frontend::failure::{Cause, plain};
use crate::frontend::sync::menu_to_yaml;

/// The tree store's GitHub copy.
pub const WORK_REMOTE: &str = "https://github.com/romaine-life/at.git";

/// This machine's tree file when it is a work machine.
pub fn work_machine_tree() -> Option<String> {
    let n = std::env::var("PROFILE_NUM").unwrap_or_default();
    let n = n.trim();
    if cfg!(windows) || n.is_empty() {
        return None;
    }
    Some(format!("trees/profile-{n}-menu.json"))
}

/// The checkout the shell's `at` keeps too.
fn work_store() -> PathBuf {
    let cache = match std::env::var("XDG_CACHE_HOME") {
        Ok(c) if !c.is_empty() => PathBuf::from(c),
        _ => PathBuf::from(std::env::var("HOME").unwrap_or_default()).join(".cache"),
    };
    cache.join("at-menu").join("store")
}

/// A tree file: its version, when it was saved and the tree.
#[derive(Debug, Default, serde::Serialize)]
pub struct TreeDoc {
    pub version: i64,
    #[serde(rename = "updatedAt")]
    pub updated_at: String,
    #[serde(serialize_with = "tree_json")]
    pub tree: Vec<Value>,
}

fn tree_json<S: serde::Serializer>(tree: &[Value], s: S) -> Result<S::Ok, S::Error> {
    serde::Serialize::serialize(&crate::frontend::sync::tree_value(tree), s)
}

/// A tree file's text as encoding/json's Encoder writes it with two-space
/// indent and no HTML escaping (which still escapes U+2028 and U+2029), and
/// a newline.
#[doc(hidden)]
pub fn work_file(doc: &TreeDoc) -> Result<Vec<u8>, serde_json::Error> {
    let mut text = Vec::new();
    let mut ser = serde_json::Serializer::with_formatter(
        &mut text,
        serde_json::ser::PrettyFormatter::with_indent(b"  "),
    );
    serde::Serialize::serialize(doc, &mut ser)?;
    let text = String::from_utf8(text)
        .unwrap_or_default()
        .replace('\u{2028}', "\\u2028")
        .replace('\u{2029}', "\\u2029");
    let mut bytes = text.into_bytes();
    bytes.push(b'\n');
    Ok(bytes)
}

fn git(dir: &Path, args: &[&str]) -> Result<Vec<u8>, Cause> {
    let out = Command::new("git")
        .arg("-C")
        .arg(dir)
        .args(args)
        .output()
        .map_err(|e| plain(format!("git {}: {e}: ", args[0])))?;
    if !out.status.success() {
        let code = out
            .status
            .code()
            .map_or_else(|| "signal".to_string(), |c| format!("exit status {c}"));
        return Err(plain(format!(
            "git {}: {code}: {}",
            args[0],
            String::from_utf8_lossy(&out.stderr).trim()
        )));
    }
    Ok(out.stdout)
}

/// The tree as GitHub's main has it now.
pub fn fetch_work(tree: &str) -> Result<TreeDoc, Cause> {
    let store = work_store();
    if std::fs::metadata(store.join(".git")).is_err() {
        let parent = store.parent().unwrap_or(Path::new("."));
        std::fs::create_dir_all(parent).map_err(Cause::from)?;
        git(
            parent,
            &[
                "clone",
                "-q",
                "--depth",
                "1",
                "--no-checkout",
                WORK_REMOTE,
                &store.to_string_lossy(),
            ],
        )?;
    }
    git(&store, &["fetch", "-q", "--depth", "1", "origin", "main"])?;
    let raw = git(&store, &["show", &format!("FETCH_HEAD:{tree}")])?;
    let v: Value =
        serde_json::from_slice(&raw).map_err(|e| plain(format!("{tree} isn't a tree: {e}")))?;
    let mut doc = TreeDoc::default();
    if let Value::Object(m) = v {
        doc.version = m.get("version").and_then(Value::as_i64).unwrap_or(0);
        doc.updated_at = m
            .get("updatedAt")
            .and_then(Value::as_str)
            .unwrap_or("")
            .to_string();
        doc.tree = m
            .get("tree")
            .and_then(Value::as_array)
            .cloned()
            .unwrap_or_default();
    }
    Ok(doc)
}

/// A save whose base isn't the version GitHub has.
const STALE_MENU: &str = "conflict — sync first";

/// Pushes `menu` as the next version of the tree; `base_version` must be
/// GitHub's.
pub fn save_work(tree: &str, menu: &[Value], base_version: i64) -> Result<i64, Cause> {
    let current = fetch_work(tree)?;
    if current.version != base_version {
        return Err(plain(STALE_MENU));
    }
    let doc = TreeDoc {
        version: current.version + 1,
        updated_at: gotime::Time::now().utc().format("2006-01-02T15:04:05.000Z"),
        tree: menu.to_vec(),
    };
    let text = work_file(&doc).map_err(Cause::from)?;
    let store = work_store();
    let name = Path::new(tree)
        .file_name()
        .map(|n| n.to_string_lossy().trim_end_matches(".json").to_string())
        .unwrap_or_default();
    let who = name.trim_end_matches("-menu").to_string();
    let user = format!("user.name={who} work machine");
    let email = format!("user.email={who}@machine.romaine.life");
    git(
        &store,
        &["checkout", "-q", "-f", "-B", "menu-save", "FETCH_HEAD"],
    )?;
    std::fs::write(store.join(tree), &text).map_err(Cause::from)?;
    let message = format!("Update {name} to v{}", doc.version);
    git(
        &store,
        &[
            "-c", &user, "-c", &email, "commit", "-q", "-m", &message, "--", tree,
        ],
    )?;
    if git(&store, &["push", "-q", "origin", "menu-save:main"]).is_err() {
        // Main moved since the fetch: another save got there first.
        return Err(plain(STALE_MENU));
    }
    Ok(doc.version)
}

/// Writes the menu and its version to the local cache.
pub fn write_menu_cache(
    config_dir: &str,
    menu: &[Value],
    version: i64,
) -> Result<(usize, i64), Cause> {
    let data = menu_to_yaml(menu);
    std::fs::write(Path::new(config_dir).join("menu-cache.yaml"), data)
        .map_err(|e| plain(format!("failed to write cache: {e}")))?;
    let _ = std::fs::write(
        Path::new(config_dir).join(".menu-version"),
        version.to_string(),
    );
    Ok((menu.len(), version))
}
