//! The roles of the build this process runs from (Go: roles.go; ordos.md
//! 2.1). A menu action's `tool:<name>` that names one runs it from this
//! build's own file with the role first. work-on-app reads which repo a
//! pane's role is from the world's list of running roles and each one's
//! build record.

use std::collections::{HashMap, HashSet};
use std::path::{Path, PathBuf};

use serde::Deserialize;

use crate::said::{Cause, fail};

/// roles.json's name in a build's folder.
pub const RECORD_FILE: &str = "roles.json";

/// A build folder's roles.json: each role's record, by role name.
#[derive(Clone, Debug, Default, Deserialize)]
pub struct BuildRecord {
    #[serde(default)]
    pub roles: HashMap<String, RoleRecord>,
}

#[derive(Clone, Debug, Default, Deserialize)]
pub struct RoleRecord {
    #[serde(default)]
    pub component: String,
}

pub fn read_build_record(folder: &Path) -> Result<BuildRecord, Cause> {
    let data = std::fs::read(folder.join(RECORD_FILE)).map_err(Cause::from)?;
    serde_json::from_slice(&data).map_err(|e| {
        fail(
            format!("{RECORD_FILE} in {} is unreadable", folder.display()),
            e,
        )
    })
}

/// The folder of the build this process runs from.
pub fn this_build() -> Result<PathBuf, String> {
    at_language::role::folder()
}

/// The command line that runs `role` in this build.
pub fn role_argv(role: &str) -> Result<Vec<String>, String> {
    let file = at_language::role::file().map_err(|e| format!("starting {role}: {e}"))?;
    Ok(vec![file.to_string_lossy().into_owned(), role.to_string()])
}

/// The roles of the build this process runs from; none when it runs from no
/// world's folder (a component's own build, a test).
pub fn build_roles() -> HashSet<String> {
    let Ok(folder) = this_build() else {
        return HashSet::new();
    };
    match read_build_record(&folder) {
        Ok(r) => r.roles.into_keys().collect(),
        Err(_) => HashSet::new(),
    }
}

/// The role a `tool:` reference names: the app itself (tool:tuner), or a
/// program in it named for a role (tool:feed/feed.exe).
pub fn tool_role(reference: &str, roles: &HashSet<String>) -> (String, bool) {
    let (mut name, file) = reference.split_once('/').unwrap_or((reference, ""));
    let owned;
    if !file.is_empty() {
        let ext = Path::new(file)
            .extension()
            .map(|e| e.to_string_lossy().into_owned())
            .unwrap_or_default();
        if !ext.eq_ignore_ascii_case("exe") || file.contains('/') {
            return (String::new(), false);
        }
        owned = file[..file.len() - ext.len() - 1].to_string();
        name = &owned;
    }
    (name.to_string(), roles.contains(name))
}

/// The command line a `tool:` reference to a role runs as: this build's
/// ordos.exe, then the role. None for any other word.
pub fn role_words(arg: &str, roles: &HashSet<String>) -> Result<Option<Vec<String>>, Cause> {
    let Some(reference) = arg.strip_prefix("tool:") else {
        return Ok(None);
    };
    let (role, true) = tool_role(reference, roles) else {
        return Ok(None);
    };
    role_argv(&role).map(Some).map_err(Cause::from)
}

/// One role the world runs now.
#[derive(Clone, Debug)]
pub struct RunningRole {
    pub role: String,
    pub folder: String,
    pub pid: u32,
}

/// The pid of each role running in the world to its owner/name repo: the
/// component its build's record names for it.
pub fn role_repos(running: &[RunningRole]) -> HashMap<u32, String> {
    let mut records: HashMap<String, BuildRecord> = HashMap::new();
    let mut repos = HashMap::new();
    for r in running {
        let record = records
            .entry(r.folder.clone())
            .or_insert_with(|| read_build_record(Path::new(&r.folder)).unwrap_or_default());
        if let Some(c) = record
            .roles
            .get(&r.role)
            .filter(|c| !c.component.is_empty())
        {
            repos.insert(r.pid, format!("romaine-life/{}", c.component));
        }
    }
    repos
}

/// The owner/name repo of a process the world holds that is a role someone
/// started by hand (`ordos <role>`, or a role's own name, the hard link to
/// ordos.exe): its image is the world's own file (by file identity), and the
/// role is the image's name when its build has a role of that name, else
/// its first argument. Empty for anything else.
pub fn hand_role(image: &str, command_line: &str) -> String {
    if image.is_empty() {
        return String::new();
    }
    let image_path = Path::new(image);
    let folder = image_path.parent().unwrap_or(Path::new(""));
    if !same_file(image_path, &at_language::role::file_in(folder)) {
        return String::new();
    }
    let Ok(record) = read_build_record(folder) else {
        return String::new();
    };
    let mut role = image_path
        .file_stem()
        .map(|s| s.to_string_lossy().to_lowercase())
        .unwrap_or_default();
    if !record.roles.contains_key(&role) {
        role = first_argument(command_line);
    }
    match record.roles.get(&role).filter(|c| !c.component.is_empty()) {
        Some(c) => format!("romaine-life/{}", c.component),
        None => String::new(),
    }
}

#[cfg(windows)]
fn same_file(a: &Path, b: &Path) -> bool {
    use std::os::windows::io::AsRawHandle;
    use windows_sys::Win32::Storage::FileSystem::{
        BY_HANDLE_FILE_INFORMATION, GetFileInformationByHandle,
    };
    let info = |p: &Path| -> Option<(u32, u32, u32)> {
        let f = std::fs::File::open(p).ok()?;
        let mut i: BY_HANDLE_FILE_INFORMATION = unsafe { std::mem::zeroed() };
        // SAFETY: the handle is the open file's, valid for this call.
        if unsafe { GetFileInformationByHandle(f.as_raw_handle() as _, &mut i) } == 0 {
            return None;
        }
        Some((i.dwVolumeSerialNumber, i.nFileIndexHigh, i.nFileIndexLow))
    };
    matches!((info(a), info(b)), (Some(x), Some(y)) if x == y)
}

#[cfg(unix)]
fn same_file(a: &Path, b: &Path) -> bool {
    use std::os::unix::fs::MetadataExt;
    match (std::fs::metadata(a), std::fs::metadata(b)) {
        (Ok(x), Ok(y)) => x.dev() == y.dev() && x.ino() == y.ino(),
        _ => false,
    }
}

/// The word after the program in a recorded command line, as Windows splits
/// one: the program is up to its closing quote if quoted, else up to a space.
pub fn first_argument(command_line: &str) -> String {
    let mut rest = command_line.trim_start_matches([' ', '\t']);
    if let Some(after) = rest.strip_prefix('"') {
        let Some((_, after)) = after.split_once('"') else {
            return String::new();
        };
        rest = after;
    } else if let Some(i) = rest.find([' ', '\t']) {
        rest = &rest[i..];
    } else {
        return String::new();
    }
    let mut rest = rest.trim_start_matches([' ', '\t']);
    if let Some(i) = rest.find([' ', '\t']) {
        rest = &rest[..i];
    }
    rest.trim_matches('"').to_string()
}
