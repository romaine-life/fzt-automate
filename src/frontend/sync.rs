//! The menu against the menu service (Go: sync.go): fetch and save a tree at
//! `/fzt/tree/:id`, the caller's menu synced into the local cache
//! (`menu-cache.yaml` and `.menu-version`), and the check for a newer one.

use std::path::Path;
use std::sync::OnceLock;
use std::time::Duration;

use serde_json::{Map, Value};

use crate::frontend::failure::{Cause, answered, fail, plain, sign_in_failed};
use crate::frontend::workmachine::{fetch_work, save_work, work_machine_tree};

pub const API_BASE: &str = "https://fzt-frontend.home.romaine.life/fzt";

/// The menu service's client: one try, bounded at 10 seconds, as Go's
/// http.Client{Timeout: 10s}.
fn client() -> &'static netclient::Client {
    static CLIENT: OnceLock<netclient::Client> = OnceLock::new();
    CLIENT.get_or_init(|| {
        let ten = Duration::from_secs(10);
        netclient::Client::new(netclient::Options {
            dial: ten,
            headers: ten,
            idle: ten,
            no_retry: true,
            ..Default::default()
        })
    })
}

/// A JSON value with every object's keys in order, as Go's encoding/json
/// writes a map.
pub(crate) fn sorted(v: &Value) -> Value {
    match v {
        Value::Object(m) => {
            let mut keys: Vec<&String> = m.keys().collect();
            keys.sort();
            let mut out = Map::new();
            for k in keys {
                out.insert(k.clone(), sorted(&m[k]));
            }
            Value::Object(out)
        }
        Value::Array(a) => Value::Array(a.iter().map(sorted).collect()),
        other => other.clone(),
    }
}

/// Removes keys starting with "_" from bookmark objects, all the way down
/// (Go: StripMetadata).
pub fn strip_metadata(items: &[Value]) -> Vec<Value> {
    items
        .iter()
        .map(|item| match item {
            Value::Object(m) => {
                let mut clean = Map::new();
                for (k, v) in m {
                    if k.starts_with('_') {
                        continue;
                    }
                    match (k.as_str(), v) {
                        ("children", Value::Array(c)) => {
                            clean.insert(k.clone(), Value::Array(strip_metadata(c)));
                        }
                        _ => {
                            clean.insert(k.clone(), v.clone());
                        }
                    }
                }
                Value::Object(clean)
            }
            other => other.clone(),
        })
        .collect()
}

/// What a GET of a tree answers: its tree, version and when it was saved
/// ("" when never).
#[derive(Debug, Default)]
pub struct Fetched {
    pub tree: Vec<Value>,
    pub version: i64,
    pub updated_at: String,
}

/// Reads the answer's fields as Go's encoding/json fills its struct: a
/// field of the wrong type is an error, a missing or null one its zero.
#[doc(hidden)]
pub fn read_answer(body: &[u8]) -> Result<Fetched, Cause> {
    let v: Value = serde_json::from_slice(body).map_err(Cause::from)?;
    let Value::Object(m) = v else {
        return match v {
            Value::Null => Ok(Fetched::default()),
            other => Err(plain(format!(
                "json: cannot unmarshal {} into Go value",
                kind(&other)
            ))),
        };
    };
    let get = |name: &str| {
        m.get(name).or_else(|| {
            m.iter()
                .find(|(k, _)| k.eq_ignore_ascii_case(name))
                .map(|(_, v)| v)
        })
    };
    let tree = match get("tree") {
        None | Some(Value::Null) => Vec::new(),
        Some(Value::Array(a)) => a.clone(),
        Some(other) => {
            return Err(plain(format!(
                "json: cannot unmarshal {} into Go struct field .tree of type []interface {{}}",
                kind(other)
            )));
        }
    };
    let version = match get("version") {
        None | Some(Value::Null) => 0,
        Some(Value::Number(n)) => n.as_i64().ok_or_else(|| {
            plain(format!(
                "json: cannot unmarshal number {n} into Go struct field .version of type int"
            ))
        })?,
        Some(other) => {
            return Err(plain(format!(
                "json: cannot unmarshal {} into Go struct field .version of type int",
                kind(other)
            )));
        }
    };
    let updated_at = match get("updatedAt") {
        None | Some(Value::Null) => String::new(),
        Some(Value::String(s)) => s.clone(),
        Some(other) => {
            return Err(plain(format!(
                "json: cannot unmarshal {} into Go struct field .updatedAt of type string",
                kind(other)
            )));
        }
    };
    Ok(Fetched {
        tree,
        version,
        updated_at,
    })
}

fn kind(v: &Value) -> &'static str {
    match v {
        Value::Null => "null",
        Value::Bool(_) => "bool",
        Value::Number(_) => "number",
        Value::String(_) => "string",
        Value::Array(_) => "array",
        Value::Object(_) => "object",
    }
}

/// GETs a tree (Go: FetchTree).
pub fn fetch_tree(token: &str, tree_id: &str) -> Result<Fetched, Cause> {
    let req = netclient::Request::get(&format!("{API_BASE}/tree/{tree_id}"))
        .header("Authorization", &format!("Bearer {token}"));
    let resp = client()
        .send(req)
        .map_err(|e| fail("can't reach the menu service", e))?;
    if resp.status() != 200 {
        return Err(answered(resp.status()));
    }
    let body = resp
        .text()
        .map_err(|e| fail("the menu service's answer was cut short", e))?;
    read_answer(body.as_bytes()).map_err(|e| fail("the menu service's answer was unreadable", e))
}

/// A menu as a JSON value: an empty one is null, as Go writes a nil slice.
pub(crate) fn tree_value(tree: &[Value]) -> Value {
    if tree.is_empty() {
        Value::Null
    } else {
        sorted(&Value::Array(tree.to_vec()))
    }
}

/// A save's body: the tree and the version it replaces.
#[doc(hidden)]
pub fn save_body(tree: &[Value], base_version: i64) -> Result<Vec<u8>, serde_json::Error> {
    let mut body = Map::new();
    body.insert("baseVersion".into(), Value::from(base_version));
    body.insert("tree".into(), tree_value(tree));
    serde_json::to_vec(&Value::Object(body))
}

/// PUTs a tree as the next version after `base_version` and gives the new
/// version (Go: SaveTree).
pub fn save_tree(
    token: &str,
    tree_id: &str,
    tree: &[Value],
    base_version: i64,
) -> Result<i64, Cause> {
    let bytes = save_body(tree, base_version).map_err(|e| fail("the menu couldn't be sent", e))?;
    let req = netclient::Request::new("PUT", &format!("{API_BASE}/tree/{tree_id}"))
        .header("Authorization", &format!("Bearer {token}"))
        .header("Content-Type", "application/json")
        .body(bytes);
    let resp = client()
        .send(req)
        .map_err(|e| fail("can't reach the menu service", e))?;
    let status = resp.status();
    let text = resp
        .text()
        .map_err(|e| fail("the menu service's answer was cut short", e))?;
    if status != 200 {
        return Err(answered(status));
    }
    let v: Value = serde_json::from_str(&text)
        .map_err(|e| fail("the menu service's answer was unreadable", e))?;
    match v.get("version") {
        None | Some(Value::Null) => Ok(0),
        Some(Value::Number(n)) if n.as_i64().is_some() => Ok(n.as_i64().unwrap()),
        Some(other) => Err(fail(
            "the menu service's answer was unreadable",
            plain(format!(
                "json: cannot unmarshal {} into Go struct field .version of type int",
                kind(other)
            )),
        )),
    }
}

/// The tree id of the caller's menu: "<sub>-menu" (Go: MenuTreeID).
pub fn menu_tree_id(sub: &str) -> String {
    format!("{sub}-menu")
}

/// Signs in and finds whose menu it is, each failure said under `said`.
fn signed_in(said: &str) -> Result<(String, String), Cause> {
    let token = crate::frontend::credential::read_auth_token()
        .map_err(|e| fail(said, sign_in_failed(e)))?;
    let sub = crate::frontend::credential::sub_from_token(&token).map_err(|e| {
        fail(
            said,
            fail("this PC's sign-in doesn't say whose menu it is", e),
        )
    })?;
    Ok((token, sub))
}

fn write_cache_files(config_dir: &str, data: &[u8], version: i64) -> std::io::Result<()> {
    std::fs::write(Path::new(config_dir).join("menu-cache.yaml"), data)?;
    let _ = std::fs::write(
        Path::new(config_dir).join(".menu-version"),
        version.to_string(),
    );
    Ok(())
}

/// Fetches the caller's menu and writes the cache (Go: SyncMenu): the
/// number of entries and the menu's version.
pub fn sync_menu(config_dir: &str) -> Result<(usize, i64), Cause> {
    if let Some(tree) = work_machine_tree() {
        let doc = fetch_work(&tree).map_err(|e| fail("the menu didn't sync", e))?;
        return crate::frontend::workmachine::write_menu_cache(config_dir, &doc.tree, doc.version);
    }
    let (token, sub) = signed_in("the menu didn't sync")?;
    let fetched =
        fetch_tree(&token, &menu_tree_id(&sub)).map_err(|e| fail("the menu didn't sync", e))?;
    let data = menu_to_yaml(&fetched.tree);
    write_cache_files(config_dir, data.as_bytes(), fetched.version).map_err(|e| {
        fail(
            "the menu didn't sync",
            fail("the menu couldn't be saved on this PC", e),
        )
    })?;
    Ok((fetched.tree.len(), fetched.version))
}

/// Saves the caller's menu as the next version and updates the cache (Go:
/// SaveMenu); the new version.
pub fn save_menu(config_dir: &str, menu: &[Value], base_version: i64) -> Result<i64, Cause> {
    if let Some(tree) = work_machine_tree() {
        let version =
            save_work(&tree, menu, base_version).map_err(|e| fail("the menu wasn't saved", e))?;
        let _ = crate::frontend::workmachine::write_menu_cache(config_dir, menu, version);
        return Ok(version);
    }
    let (token, sub) = signed_in("the menu wasn't saved")?;
    let version = save_tree(&token, &menu_tree_id(&sub), menu, base_version)
        .map_err(|e| fail("the menu wasn't saved", e))?;
    // Saved to the service; a cache that can't be written is left as it was.
    let _ = write_cache_files(config_dir, menu_to_yaml(menu).as_bytes(), version);
    Ok(version)
}

/// Whether the service has a newer menu than the cache, or there is no
/// cache (Go: CheckMenuStale). A failure is returned, not read as "not
/// stale", so the menu can say it couldn't check.
pub fn check_menu_stale(config_dir: &str) -> Result<bool, Cause> {
    let said = "couldn't check for a newer menu";
    if let Some(tree) = work_machine_tree() {
        let doc = fetch_work(&tree).map_err(|e| fail(said, e))?;
        return menu_newer_than_cache(config_dir, &doc.updated_at);
    }
    let (token, sub) = signed_in(said)?;
    let fetched = fetch_tree(&token, &menu_tree_id(&sub)).map_err(|e| fail(said, e))?;
    menu_newer_than_cache(config_dir, &fetched.updated_at)
}

/// Whether a tree saved at `updated_at` is newer than the cache.
#[doc(hidden)]
pub fn menu_newer_than_cache(config_dir: &str, updated_at: &str) -> Result<bool, Cause> {
    if updated_at.is_empty() {
        return Ok(false); // never saved
    }
    let server = gotime::parse(gotime::RFC3339_NANO, updated_at).map_err(|e| {
        fail(
            "couldn't check for a newer menu",
            fail(
                "the menu service's answer was unreadable",
                plain(format!("updatedAt {updated_at:?}: {e}")),
            ),
        )
    })?;
    let Ok(modified) =
        std::fs::metadata(Path::new(config_dir).join("menu-cache.yaml")).and_then(|m| m.modified())
    else {
        return Ok(true); // no cache = stale
    };
    let cached = match modified.duration_since(std::time::UNIX_EPOCH) {
        Ok(d) => d.as_nanos() as i64,
        Err(e) => -(e.duration().as_nanos() as i64),
    };
    Ok(server.unix_nanos() > cached)
}

/// The menu as YAML fzt's loader reads (Go: MenuToYAML, yaml.v3 writing
/// core.YAMLEntry): each object's name, description, url, action, hidden,
/// quick, input, tags and children, in that order; anything else is left
/// out. Strings are written double-quoted, which reads back the same.
pub fn menu_to_yaml(items: &[Value]) -> String {
    let mut out = String::new();
    write_entries(&mut out, items, 0);
    if out.is_empty() {
        return "[]\n".into();
    }
    out
}

fn quote(s: &str) -> String {
    let mut q = String::with_capacity(s.len() + 2);
    q.push('"');
    for c in s.chars() {
        match c {
            '"' => q.push_str("\\\""),
            '\\' => q.push_str("\\\\"),
            '\n' => q.push_str("\\n"),
            '\t' => q.push_str("\\t"),
            '\r' => q.push_str("\\r"),
            c if (c as u32) < 0x20 || c == '\u{7f}' => q.push_str(&format!("\\x{:02x}", c as u32)),
            '\u{feff}' => q.push_str("\\ufeff"),
            c => q.push(c),
        }
    }
    q.push('"');
    q
}

fn write_entries(out: &mut String, items: &[Value], indent: usize) {
    let pad = " ".repeat(indent);
    for item in items {
        let Value::Object(m) = item else { continue };
        let text = |k: &str| m.get(k).and_then(Value::as_str).unwrap_or("").to_string();
        let flag = |k: &str| m.get(k).and_then(Value::as_bool).unwrap_or(false);
        let mut lines: Vec<String> = vec![format!("name: {}", quote(&text("name")))];
        for k in ["description", "url", "action"] {
            let v = text(k);
            if !v.is_empty() {
                lines.push(format!("{k}: {}", quote(&v)));
            }
        }
        for k in ["hidden", "quick"] {
            if flag(k) {
                lines.push(format!("{k}: true"));
            }
        }
        let input = text("input");
        if !input.is_empty() {
            lines.push(format!("input: {}", quote(&input)));
        }
        let tags: Vec<&str> = m
            .get("tags")
            .and_then(Value::as_array)
            .map(|a| a.iter().filter_map(Value::as_str).collect())
            .unwrap_or_default();
        for (i, line) in lines.iter().enumerate() {
            out.push_str(&pad);
            out.push_str(if i == 0 { "- " } else { "  " });
            out.push_str(line);
            out.push('\n');
        }
        if !tags.is_empty() {
            out.push_str(&format!("{pad}  tags:\n"));
            for t in tags {
                out.push_str(&format!("{pad}    - {}\n", quote(t)));
            }
        }
        if let Some(children) = m.get("children").and_then(Value::as_array)
            && !children.is_empty()
        {
            let mut inner = String::new();
            write_entries(&mut inner, children, indent + 4);
            if inner.is_empty() {
                // Children that are none of them entries: an empty list.
                out.push_str(&format!("{pad}  children: []\n"));
            } else {
                out.push_str(&format!("{pad}  children:\n"));
                out.push_str(&inner);
            }
        }
    }
}
