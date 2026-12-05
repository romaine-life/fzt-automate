//! Where a tool's program and settings are (Go: tools.go). On Windows every
//! tool is an installed app: at-update's record names its program, in its
//! current folder under Program Files. Elsewhere the NAS names the release.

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

/// One app in the record of what is installed on this PC.
#[derive(Clone, Debug, Default, Deserialize)]
pub struct InstalledTool {
    #[serde(default)]
    pub tool: String,
    #[serde(default)]
    pub repo: String,
    #[serde(default)]
    pub entry: String,
}

/// at-update's record of the apps it installed, else home-sync's.
pub fn installed_files() -> (PathBuf, PathBuf) {
    (
        Path::new(&env("LOCALAPPDATA"))
            .join("at-update")
            .join("tools.json"),
        Path::new(&env("USERPROFILE"))
            .join(".home-sync")
            .join("tools.json"),
    )
}

/// What is installed, which installer's record said so, and where that record is.
pub type Installed = (Vec<InstalledTool>, String, PathBuf);

/// The record of what is installed on this PC: at-update's when that file
/// exists, else home-sync's; which installer's it was, and where.
pub fn read_installed() -> Result<Installed, (Cause, String, PathBuf)> {
    let (at_update, home_sync) = installed_files();
    let (installer, file) = if std::fs::metadata(&at_update).is_ok() {
        ("at-update", at_update)
    } else {
        ("home-sync", home_sync)
    };
    let data = match std::fs::read(&file) {
        Ok(d) => d,
        Err(e) => {
            return Err((
                fail(
                    format!("can't read {installer}'s record of installed apps"),
                    e,
                ),
                installer.into(),
                file,
            ));
        }
    };
    match serde_json::from_slice(&data) {
        Ok(v) => Ok((v, installer.into(), file)),
        Err(e) => Err((
            fail(
                format!(
                    "{installer}'s record of installed apps ({}) is unreadable",
                    file.display()
                ),
                e,
            ),
            installer.into(),
            file,
        )),
    }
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
    let (installed, installer, record) = read_installed().map_err(|(e, _, _)| e)?;
    for tool in installed {
        if tool.tool != name {
            continue;
        }
        let file = if file.is_empty() {
            if tool.entry.is_empty() {
                return Err(failf(format!(
                    "{installer}'s record doesn't name {name}'s program"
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
        "{name} isn't an app {installer} installs on this PC (not in {})",
        record.display()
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
