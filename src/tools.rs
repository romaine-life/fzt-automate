//! Where a tool's program and settings are (Go: tools.go). On Windows every
//! tool is an installed app: at-update (`at-update list`) names its program, in
//! its current folder under Program Files. Elsewhere the NAS names the release.

use std::path::{Path, PathBuf};

use serde::Deserialize;

use crate::said::{Cause, fail, failf};

const TOOLS_NAS: &str = r"\\NelsonNAS\tools";
const CONFIG_NAS: &str = r"\\NelsonNAS";

fn env(name: &str) -> String {
    std::env::var(name).unwrap_or_default()
}

fn tools_local() -> PathBuf {
    Path::new(&env("USERPROFILE")).join("tools")
}

#[derive(Default, Deserialize)]
struct ToolCurrent {
    #[serde(default)]
    version: String,
    #[serde(default)]
    entry: String,
}

fn read_tool_current(root: &Path, name: &str) -> Option<ToolCurrent> {
    let data = std::fs::read(root.join(name).join("current.json")).ok()?;
    let c: ToolCurrent = serde_json::from_slice(&data).ok()?;
    (!c.version.is_empty()).then_some(c)
}

/// One app at-update has installed on this PC.
#[derive(Clone, Debug, Default)]
pub struct InstalledTool {
    pub tool: String,
    pub repo: String,
    /// Its program in its current folder, "" for an app with none (a mod).
    pub entry: String,
}

/// at-update's program, in its current folder under Program Files.
pub fn at_update_program() -> PathBuf {
    installed_folder("at-update").join("at-update.exe")
}

/// What at-update has installed on this PC, as it answers `at-update list` (AU-11): one
/// TOML table per app. at-update's record is its own store, which nothing else reads.
pub fn read_installed() -> Result<Vec<InstalledTool>, Cause> {
    let exe = at_update_program();
    let out = std::process::Command::new(&exe)
        .arg("list")
        .stdin(std::process::Stdio::null())
        .output()
        .map_err(|e| {
            fail(
                format!("can't ask at-update ({}) what is installed", exe.display()),
                e,
            )
        })?;
    if !out.status.success() {
        return Err(failf(format!(
            "at-update list failed ({}): {}",
            out.status,
            String::from_utf8_lossy(&out.stderr).trim()
        )));
    }
    parse_list(&String::from_utf8_lossy(&out.stdout))
}

/// `at-update list`'s answer: each app's name, repo and entry.
pub fn parse_list(text: &str) -> Result<Vec<InstalledTool>, Cause> {
    let table: toml::Table = text
        .parse()
        .map_err(|e| fail("at-update list's answer is unreadable", e))?;
    Ok(table
        .into_iter()
        .map(|(tool, app)| {
            let field = |k: &str| {
                app.get(k)
                    .and_then(toml::Value::as_str)
                    .unwrap_or("")
                    .to_string()
            };
            InstalledTool {
                repo: field("repo"),
                entry: field("entry"),
                tool,
            }
        })
        .collect())
}

/// An installed app's current release, under Program Files.
pub fn installed_folder(name: &str) -> PathBuf {
    Path::new(&env("ProgramFiles"))
        .join("at-home")
        .join(name)
        .join("current")
}

/// A file in a tool's current release, its program when `file` is empty.
pub fn tool_path(name: &str, file: &str) -> Result<String, Cause> {
    if cfg!(windows) {
        return managed_tool_path(name, file);
    }
    let c = match read_tool_current(Path::new(TOOLS_NAS), name)
        .or_else(|| read_tool_current(&tools_local(), name))
    {
        Some(c) => c,
        None => {
            if file.is_empty()
                && let Some(p) = which(name)
            {
                return Ok(p);
            }
            return Err(failf(format!(
                "tool {name} is not published in {TOOLS_NAS} or on the PATH"
            )));
        }
    };
    let file = if file.is_empty() { &c.entry } else { file };
    for root in [tools_local(), PathBuf::from(TOOLS_NAS)] {
        let p = root.join(name).join(&c.version).join(file);
        if std::fs::metadata(&p).is_ok() {
            return Ok(p.to_string_lossy().into_owned());
        }
    }
    Err(failf(format!(
        "{name} {} has no {file} in {} or {TOOLS_NAS}",
        c.version,
        tools_local().display()
    )))
}

fn managed_tool_path(name: &str, file: &str) -> Result<String, Cause> {
    let installed = read_installed()?;
    for tool in installed {
        if tool.tool != name {
            continue;
        }
        let file = if file.is_empty() {
            if tool.entry.is_empty() {
                return Err(failf(format!(
                    "at-update's record doesn't name {name}'s program"
                )));
            }
            tool.entry.clone()
        } else {
            file.to_string()
        };
        let p = installed_folder(name).join(&file);
        if std::fs::metadata(&p).is_ok_and(|m| !m.is_dir()) {
            return Ok(p.to_string_lossy().into_owned());
        }
        return Err(failf(format!(
            "installed tool {name} is missing {}",
            p.display()
        )));
    }
    Err(failf(format!(
        "{name} isn't an app at-update installs on this PC (not in at-update list)"
    )))
}

/// A tool's shared, unversioned settings folder, from the NAS (the Drive
/// copy when the NAS can't be read).
pub fn tool_config_dir(name: &str) -> Result<String, Cause> {
    let share = Path::new(CONFIG_NAS).join(format!("{name}-config"));
    for dir in [share.clone(), tools_local().join(name).join("config")] {
        if std::fs::metadata(&dir).is_ok_and(|m| m.is_dir()) {
            return Ok(dir.to_string_lossy().into_owned());
        }
    }
    Err(failf(format!(
        "tool {name} has no config folder {}",
        share.display()
    )))
}

/// A program's path on PATH (Go: exec.LookPath): with PATHEXT on Windows.
pub fn which(name: &str) -> Option<String> {
    let p = Path::new(name);
    let exts: Vec<String> = if cfg!(windows) {
        let pathext = std::env::var("PATHEXT").unwrap_or(".COM;.EXE;.BAT;.CMD".into());
        let mut e: Vec<String> = pathext
            .split(';')
            .filter(|s| !s.is_empty())
            .map(|s| s.to_lowercase())
            .collect();
        if p.extension()
            .is_some_and(|x| e.contains(&format!(".{}", x.to_string_lossy().to_lowercase())))
        {
            e.insert(0, String::new());
        }
        e
    } else {
        vec![String::new()]
    };
    let found = |base: &Path| -> Option<String> {
        for ext in &exts {
            let c = PathBuf::from(format!("{}{ext}", base.display()));
            if std::fs::metadata(&c).is_ok_and(|m| m.is_file()) {
                return Some(c.to_string_lossy().into_owned());
            }
        }
        None
    };
    if name.contains(['/', '\\']) {
        return found(p);
    }
    let path = std::env::var_os("PATH")?;
    std::env::split_paths(&path).find_map(|dir| found(&dir.join(name)))
}

#[cfg(test)]
mod list_tests {
    use super::parse_list;

    /// at-update v0.1.87's own answer, cut to a program with a log and a mod.
    #[test]
    fn reads_at_update_list() {
        let text = r#"[tmux]
repo = "ordos/sessions"
tag = "v3.6a.130"
kind = "program"
entry = "tmux.exe"
folder = 'C:\Program Files\at-home\tmux\current'
program = 'C:\Program Files\at-home\tmux\current\tmux.exe'

[[tmux.logs]]
app = "tmux"
path = '%LOCALAPPDATA%\tmux\tmux.log'

[spirelens]
repo = "romaine-life/spirelens"
tag = "v0.5.16"
kind = "sts2-mod"
"#;
        let apps = parse_list(text).unwrap();
        let mut got: Vec<(&str, &str, &str)> = apps
            .iter()
            .map(|a| (a.tool.as_str(), a.repo.as_str(), a.entry.as_str()))
            .collect();
        got.sort();
        assert_eq!(
            got,
            [
                ("spirelens", "romaine-life/spirelens", ""),
                ("tmux", "ordos/sessions", "tmux.exe")
            ]
        );
        assert!(parse_list("").unwrap().is_empty());
        assert!(parse_list("[x\n").is_err());
    }
}
