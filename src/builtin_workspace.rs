//! The VS Code workspace file and its profiles (Go: builtin_workspace.go;
//! FZT-71). The workspace is D:/workspace/perpetual.code-workspace (or
//! $WORKSPACE_FILE); its first folder is the anchor, kept by every edit. A
//! profile is D:\profiles\shell-config-profile-<N>\ws-profiles\<name>\<name>.code-workspace,
//! whose folders after the first are its repos.

use std::collections::BTreeMap;
use std::io::Write;
use std::path::{Path, PathBuf};

use serde_json::{Map, Value};

use crate::args::join_args;
use crate::builtins::{Builtin, Ctx, FolderRow, usage_error};
use crate::said::{Cause, fail, failf};

pub static WORKSPACES: Builtin = Builtin {
    rows: Some(workspace_rows),
    ..Builtin::new(
        "workspaces",
        "folder: the workspace and every profile, each opened in VS Code",
    )
};

pub static WS_PROFILES: Builtin = Builtin {
    usage: "load|inject|clone",
    rows: Some(ws_profile_rows),
    ..Builtin::new(
        "ws-profiles",
        "folder: the workspace profiles, picking one loads, adds or replaces its repos",
    )
};

pub static WS_ENTRIES: Builtin = Builtin {
    rows: Some(ws_entry_rows),
    ..Builtin::new(
        "ws-entries",
        "folder: the workspace's repos, picking one removes it",
    )
};

pub static WORKSPACE: Builtin = Builtin {
    usage: "load|inject|clone <profile> | remove <path> | reset",
    run: Some(run_workspace),
    ..Builtin::new("workspace", "change the workspace's repos")
};

fn workspace_file() -> String {
    match std::env::var("WORKSPACE_FILE") {
        Ok(f) if !f.is_empty() => f,
        _ => "D:/workspace/perpetual.code-workspace".into(),
    }
}

fn profiles_dir() -> Result<PathBuf, Cause> {
    let n = std::env::var("PROFILE_NUM").unwrap_or_default();
    if n.is_empty() {
        return Err(failf(
            "PROFILE_NUM is not set, so this PC's profile isn't known",
        ));
    }
    Ok(Path::new(r"D:\profiles")
        .join(format!("shell-config-profile-{n}"))
        .join("ws-profiles"))
}

/// VS Code's own program; code.cmd would start cmd.exe for it.
pub fn code_program() -> String {
    Path::new(&std::env::var("LOCALAPPDATA").unwrap_or_default())
        .join("Programs")
        .join("Microsoft VS Code")
        .join("Code.exe")
        .to_string_lossy()
        .into_owned()
}

/// Every profile's name and file, by name.
fn workspace_profiles() -> Result<BTreeMap<String, String>, Cause> {
    let dir = profiles_dir()?;
    fn walk(d: &Path, found: &mut BTreeMap<String, String>) -> std::io::Result<()> {
        let mut entries: Vec<_> = std::fs::read_dir(d)?.flatten().collect();
        entries.sort_by_key(|e| e.file_name());
        for e in entries {
            let p = e.path();
            if p.is_dir() {
                walk(&p, found)?;
            } else {
                let name = e.file_name().to_string_lossy().into_owned();
                if let Some(stem) = name.strip_suffix(".code-workspace") {
                    found.insert(stem.to_string(), p.to_string_lossy().into_owned());
                }
            }
        }
        Ok(())
    }
    let mut found = BTreeMap::new();
    walk(&dir, &mut found)
        .map_err(|_| failf(format!("no workspace profiles in {}", dir.display())))?;
    Ok(found)
}

fn workspace_rows(_: &Ctx, _: &[String]) -> Result<Vec<FolderRow>, Cause> {
    let mut rows = vec![FolderRow::new(
        "perpetual",
        "the workspace",
        join_args(&[code_program(), workspace_file()]),
    )];
    // The workspace still opens on a PC with no profiles.
    if let Ok(profiles) = workspace_profiles() {
        for (n, file) in profiles {
            rows.push(FolderRow::new(
                n,
                "profile",
                join_args(&[code_program(), file]),
            ));
        }
    }
    Ok(rows)
}

fn ws_profile_rows(_: &Ctx, args: &[String]) -> Result<Vec<FolderRow>, Cause> {
    if args.len() != 1 || !["load", "inject", "clone"].contains(&args[0].as_str()) {
        return Err(usage_error("ws-profiles"));
    }
    Ok(workspace_profiles()?
        .into_keys()
        .map(|n| FolderRow::new(n.clone(), "", join_args(&["workspace", &args[0], &n])))
        .collect())
}

fn ws_entry_rows(_: &Ctx, _: &[String]) -> Result<Vec<FolderRow>, Cause> {
    let ws = read_workspace(&workspace_file())?;
    let rows: Vec<FolderRow> = ws
        .paths()
        .into_iter()
        .skip(1.min(ws.folders.len()))
        .map(|p| {
            FolderRow::new(
                gopath::base(&p),
                p.clone(),
                join_args(&["workspace", "remove", &p]),
            )
        })
        .collect();
    if rows.is_empty() {
        return Ok(vec![FolderRow::new("no repos in the workspace", "", "")]);
    }
    Ok(rows)
}

/// A .code-workspace file with its keys kept in order, so an edit changes
/// only its folders.
pub struct Workspace {
    keys: Vec<String>,
    values: BTreeMap<String, Value>,
    pub folders: Vec<Map<String, Value>>,
}

/// VS Code writes JSONC: a comma before a closing bracket is dropped (Go:
/// the pattern `,(\s*[}\]])`, applied to the whole text).
fn drop_trailing_commas(data: &str) -> String {
    let b: Vec<char> = data.chars().collect();
    let mut out = String::with_capacity(data.len());
    let mut i = 0;
    while i < b.len() {
        if b[i] == ',' {
            let mut j = i + 1;
            while j < b.len() && matches!(b[j], ' ' | '\t' | '\n' | '\r' | '\x0c') {
                j += 1;
            }
            if j < b.len() && (b[j] == '}' || b[j] == ']') {
                i += 1;
                continue;
            }
        }
        out.push(b[i]);
        i += 1;
    }
    out
}

pub fn read_workspace(path: &str) -> Result<Workspace, Cause> {
    let data = std::fs::read_to_string(path)
        .map_err(|e| fail(format!("workspace file not found: {path}"), e))?;
    let data = drop_trailing_commas(&data);
    let v: Value = serde_json::from_str(&data)
        .map_err(|e| fail(format!("{path} isn't a workspace file this can read"), e))?;
    let Value::Object(m) = v else {
        return Err(failf(format!("{path} is not a JSON object")));
    };
    let mut ws = Workspace {
        keys: Vec::new(),
        values: BTreeMap::new(),
        folders: Vec::new(),
    };
    for (k, v) in m {
        ws.keys.push(k.clone());
        ws.values.insert(k, v);
    }
    if let Some(raw) = ws.values.get("folders") {
        ws.folders = serde_json::from_value(raw.clone())
            .map_err(|e| fail(format!("{path}'s folders aren't a list of folders"), e))?;
    }
    Ok(ws)
}

fn normalize_path(p: &str) -> String {
    p.replace('\\', "/")
}

impl Workspace {
    pub fn paths(&self) -> Vec<String> {
        self.folders
            .iter()
            .map(|f| {
                f.get("path")
                    .and_then(Value::as_str)
                    .unwrap_or("")
                    .to_string()
            })
            .collect()
    }

    /// The folders up to and including the first, which edits keep.
    fn anchor(&self) -> Vec<Map<String, Value>> {
        self.folders[..1.min(self.folders.len())].to_vec()
    }

    pub fn add_path(&mut self, p: &str) -> bool {
        let p = normalize_path(p);
        if self.paths().iter().any(|e| normalize_path(e) == p) {
            return false;
        }
        let mut f = Map::new();
        f.insert("path".into(), Value::from(p));
        self.folders.push(f);
        true
    }

    /// Writes the file back: its keys in their order, the folders (each one's
    /// keys sorted, as encoding/json writes a map) in place, indented two
    /// spaces.
    pub fn write(&mut self, path: &str) -> std::io::Result<()> {
        let folders: Vec<Value> = self
            .folders
            .iter()
            .map(|f| {
                let sorted: BTreeMap<&String, &Value> = f.iter().collect();
                serde_json::to_value(sorted).unwrap_or_default()
            })
            .collect();
        if !self.values.contains_key("folders") {
            self.keys.push("folders".into());
        }
        self.values.insert("folders".into(), Value::Array(folders));
        let mut top = Map::new();
        for k in &self.keys {
            top.insert(k.clone(), self.values[k].clone());
        }
        let mut out = Vec::new();
        let mut ser = serde_json::Serializer::with_formatter(
            &mut out,
            serde_json::ser::PrettyFormatter::with_indent(b"  "),
        );
        serde::Serialize::serialize(&Value::Object(top), &mut ser)?;
        out.push(b'\n');
        std::fs::write(path, out)
    }
}

/// A profile's folders after its first.
fn profile_repos(name: &str) -> Result<Vec<String>, Cause> {
    let profiles = workspace_profiles()?;
    let Some(file) = profiles.get(name) else {
        return Err(failf(format!("no workspace profile named {name}")));
    };
    let repos = read_workspace(file)?.paths();
    if repos.len() < 2 {
        return Err(failf(format!("profile {name} has no repos")));
    }
    Ok(repos[1..].to_vec())
}

fn run_workspace(_: &Ctx, _: &mut dyn Write, args: &[String]) -> Result<String, Cause> {
    if args.is_empty() {
        return Err(usage_error("workspace"));
    }
    let file = workspace_file();
    let mut ws = read_workspace(&file)?;
    let done = match (args[0].as_str(), args.len()) {
        ("reset", 1) => {
            ws.folders = ws.anchor();
            "Workspace cleared.".to_string()
        }
        ("remove", 2) => {
            let target = normalize_path(&args[1]);
            let mut kept = ws.anchor();
            for f in &ws.folders[kept.len()..] {
                let p = f.get("path").and_then(Value::as_str).unwrap_or("");
                if normalize_path(p) != target {
                    kept.push(f.clone());
                }
            }
            ws.folders = kept;
            format!("Removed {} from the workspace.", gopath::base(&args[1]))
        }
        ("load" | "inject" | "clone", 2) => {
            let repos = profile_repos(&args[1])?;
            if args[0] != "inject" {
                ws.folders = ws.anchor();
            }
            for r in &repos {
                ws.add_path(r);
            }
            if args[0] == "inject" {
                format!("Added {}'s repos to the workspace.", args[1])
            } else {
                format!("Workspace has {}'s {} repos.", args[1], repos.len())
            }
        }
        _ => return Err(usage_error("workspace")),
    };
    ws.write(&file).map_err(Cause::from)?;
    Ok(done)
}
