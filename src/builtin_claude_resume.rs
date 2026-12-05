//! Resume a Claude Code session on this PC (Go: builtin_claude_resume.go;
//! HOMECFG-129). Each session is listed by its name: the one Nelson gave it,
//! else the tab name claude-pane gave it from the first prompt, else
//! Claude's generated title. A session with none was a one-shot run and
//! isn't listed; nor is one whose folder is gone (SES-320).

use std::io::{Read, Seek, SeekFrom, Write};
use std::path::{Path, PathBuf};
use std::time::SystemTime;

use fzt::state::{Config, Item, ItemAction};
use serde_json::Value;

use crate::builtin_claude_search::one_line;
use crate::builtins::{Builtin, Ctx, usage_error};
use crate::claude_app::start_claude;
use crate::said::{Cause, failf};

pub static RESUME_CLAUDE: Builtin = Builtin {
    usage: "[<session id> [--chrome]]",
    terminal: true,
    run: Some(run_resume_claude),
    ..Builtin::new(
        "resume-claude",
        "pick a past Claude session on this PC by its name, or name one, then resume it in this tab",
    )
};

#[derive(Clone, Debug, Default)]
pub struct ClaudeSession {
    pub id: String,
    pub name: String,
    pub folder: String,
    pub prompt: String,
    pub active: Option<SystemTime>,
}

/// The first prompt is near the top, and the titles are rewritten all
/// through a transcript, so its tail has the newest.
const SESSION_HEAD: u64 = 2 << 20;
const SESSION_TAIL: u64 = 256 << 10;
/// The name at-claude gives a new session until it has a real one.
const AT_CLAUDE_UNNAMED: &str = "at-claude";

fn claude_home() -> String {
    let var = if cfg!(windows) { "USERPROFILE" } else { "HOME" };
    std::env::var(var).unwrap_or_default()
}

/// The sessions in `projects`, newest first.
pub fn claude_sessions(projects: &Path, titles: &Path) -> Vec<ClaudeSession> {
    let mut files: Vec<PathBuf> = Vec::new();
    if let Ok(dirs) = std::fs::read_dir(projects) {
        for d in dirs.flatten() {
            if let Ok(entries) = std::fs::read_dir(d.path()) {
                for e in entries.flatten() {
                    if e.file_name().to_string_lossy().ends_with(".jsonl") {
                        files.push(e.path());
                    }
                }
            }
        }
    }
    files.sort();
    let chunk = files.len().div_ceil(8).max(1);
    let mut out: Vec<ClaudeSession> = std::thread::scope(|scope| {
        let handles: Vec<_> = files
            .chunks(chunk)
            .map(|part| {
                scope.spawn(move || {
                    part.iter()
                        .filter_map(|f| read_session(f, titles))
                        .collect::<Vec<_>>()
                })
            })
            .collect();
        handles
            .into_iter()
            .flat_map(|h| h.join().unwrap_or_default())
            .collect()
    });
    out.sort_by_key(|a| std::cmp::Reverse(a.active));
    out
}

#[derive(Default)]
struct Scan {
    custom: String,
    ai: String,
}

/// Reads one transcript; None for one with no prompt typed.
fn read_session(file: &Path, titles: &Path) -> Option<ClaudeSession> {
    let mut fh = std::fs::File::open(file).ok()?;
    let info = fh.metadata().ok()?;
    let size = info.len();
    let mut s = ClaudeSession {
        id: file
            .file_name()?
            .to_string_lossy()
            .trim_end_matches(".jsonl")
            .to_string(),
        active: info.modified().ok(),
        ..Default::default()
    };
    let mut found = Scan::default();
    let mut head = Vec::new();
    (&mut fh).take(SESSION_HEAD).read_to_end(&mut head).ok()?;
    scan(&head, true, size, &mut s, &mut found);
    if s.prompt.is_empty() {
        return None;
    }
    if size > SESSION_TAIL && fh.seek(SeekFrom::End(-(SESSION_TAIL as i64))).is_ok() {
        let mut tail = Vec::new();
        if fh.read_to_end(&mut tail).is_ok() {
            scan(&tail, false, size, &mut s, &mut found);
        }
    }
    let placeholder = found.custom == AT_CLAUDE_UNNAMED;
    s.name = if placeholder {
        String::new()
    } else {
        found.custom.clone()
    };
    if s.name.is_empty()
        && let Ok(b) = std::fs::read_to_string(titles.join(&s.id))
    {
        s.name = b.trim().to_string();
    }
    if s.name.is_empty() {
        s.name = found.ai.clone();
    }
    if s.name.is_empty() {
        if !placeholder {
            return None;
        }
        s.name = one_line(&s.prompt, 40);
    }
    // Claude resumes a session in its folder, so one whose folder is gone
    // can't be resumed and isn't listed.
    if !std::fs::metadata(&s.folder).is_ok_and(|m| m.is_dir()) {
        return None;
    }
    Some(s)
}

fn scan(data: &[u8], first: bool, size: u64, s: &mut ClaudeSession, found: &mut Scan) {
    for line in data.split(|&b| b == b'\n') {
        let line = line.strip_suffix(b"\r").unwrap_or(line);
        if !line.starts_with(b"{") || !contains(line, b"\"type\":\"") {
            continue; // the tail starts mid-line
        }
        if !contains(line, b"-title\"") && !(first && contains(line, b"\"type\":\"user\"")) {
            continue;
        }
        let Ok(e) = serde_json::from_slice::<Value>(line) else {
            continue;
        };
        let st = |k: &str| e.get(k).and_then(Value::as_str).unwrap_or("").to_string();
        match st("type").as_str() {
            "custom-title" => found.custom = st("customTitle"),
            "ai-title" => found.ai = st("aiTitle"),
            "user" => {
                if first && s.folder.is_empty() {
                    s.folder = st("cwd");
                }
                let meta = e.get("isMeta").and_then(Value::as_bool).unwrap_or(false);
                if first && s.prompt.is_empty() && !meta {
                    let p = typed_prompt(e.get("message"));
                    if !p.is_empty() {
                        s.prompt = p;
                        if size > SESSION_TAIL {
                            return; // the tail has the titles
                        }
                    }
                }
            }
            _ => {}
        }
    }
}

fn contains(hay: &[u8], needle: &[u8]) -> bool {
    hay.windows(needle.len()).any(|w| w == needle)
}

/// The text of a prompt Nelson typed, or "" for a tool result or a
/// command's output, which Claude Code records as user lines too.
pub fn typed_prompt(message: Option<&Value>) -> String {
    let Some(content) = message.and_then(|m| m.get("content")) else {
        return String::new();
    };
    let mut text = String::new();
    match content {
        Value::String(t) => text = t.clone(),
        Value::Array(blocks) => {
            for b in blocks {
                let Value::Object(m) = b else {
                    return String::new();
                };
                let field = |k: &str| {
                    m.iter()
                        .find(|(name, _)| name.eq_ignore_ascii_case(k))
                        .and_then(|(_, v)| v.as_str())
                        .unwrap_or("")
                        .to_string()
                };
                if field("type") != "text" {
                    return String::new();
                }
                text += &field("text");
            }
        }
        _ => return String::new(),
    }
    let text = text.trim().to_string();
    if text.starts_with('<') {
        return String::new();
    }
    text
}

/// A session's folder: its last part, or the repo for a worktree.
pub fn folder_label(folder: &str) -> String {
    let f = folder.replace('\\', "/");
    let base = |p: &str| -> String {
        let p = p.trim_end_matches('/');
        if p.is_empty() {
            return if f.starts_with('/') {
                "/".into()
            } else {
                ".".into()
            };
        }
        p.rsplit('/').next().unwrap_or(p).to_string()
    };
    if let Some((repo, _)) = f.split_once("/.claude/worktrees/") {
        return format!("{} (worktree)", base(repo));
    }
    base(&f)
}

/// How long ago `t` was: minutes, hours, days, else the date.
pub fn ago(t: SystemTime, now: SystemTime) -> String {
    let secs = now.duration_since(t).map_or(0, |d| d.as_secs()) as i64;
    if secs < 3600 {
        return format!("{} min ago", secs / 60);
    }
    if secs < 24 * 3600 {
        return format!("{} h ago", secs / 3600);
    }
    if secs < 14 * 24 * 3600 {
        return format!("{} days ago", secs / 3600 / 24);
    }
    let d = t.duration_since(SystemTime::UNIX_EPOCH).unwrap_or_default();
    gotime::Time::unix(d.as_secs() as i64, i64::from(d.subsec_nanos()))
        .local()
        .format("2006-01-02")
}

fn run_resume_claude(_: &Ctx, _: &mut dyn Write, args: &[String]) -> Result<String, Cause> {
    match args.len() {
        0 => {}
        1 | 2 if !args[0].starts_with('-') && (args.len() == 1 || args[1] == "--chrome") => {
            let dir = std::env::current_dir().map_err(Cause::from)?;
            start_claude(&dir.to_string_lossy(), &args[0], args.len() == 2)?;
            return Ok(String::new());
        }
        _ => return Err(usage_error("resume-claude")),
    }
    let home = claude_home();
    let sessions = claude_sessions(
        &Path::new(&home).join(".claude").join("projects"),
        &Path::new(&home)
            .join(".local")
            .join("state")
            .join("claude-title"),
    );
    if sessions.is_empty() {
        return Err(failf("no Claude sessions on this PC"));
    }
    let now = SystemTime::now();
    let mut items = vec![Item {
        fields: vec!["Name".into(), "Folder · last active · first prompt".into()],
        depth: -1,
        ..Default::default()
    }];
    for (i, s) in sessions.iter().enumerate() {
        items.push(Item {
            fields: vec![
                one_line(&s.name, 40),
                format!(
                    "{} · {} · {}",
                    one_line(&folder_label(&s.folder), 24),
                    ago(s.active.unwrap_or(now), now),
                    one_line(&s.prompt, 120)
                ),
            ],
            parent_idx: -1,
            property_of: -1,
            action: Some(ItemAction {
                kind: "command".into(),
                target: i.to_string(),
            }),
            ..Default::default()
        });
    }
    let cfg = Config {
        border: true,
        hide_palette: true,
        header_lines: 1,
        title: format!(
            "Resume a Claude session ({} on this PC, newest first)",
            sessions.len()
        ),
        ..Default::default()
    };
    let pick = fzt::terminal::run(items, cfg, fzt::host::ENGINE_VERSION).map_err(Cause::from)?;
    let Some(action) = pick
        .item
        .as_ref()
        .and_then(|i| i.action.as_ref())
        .filter(|_| pick.kind == "select")
    else {
        return Ok(String::new());
    };
    let i: usize = action.target.parse().unwrap_or(0);
    let s = &sessions[i.min(sessions.len() - 1)];
    if !std::fs::metadata(&s.folder).is_ok_and(|m| m.is_dir()) {
        return Err(failf(format!(
            "{}'s folder {} is gone, so Claude can't resume it there",
            s.name, s.folder
        )));
    }
    start_claude(&s.folder, &s.id, false)?;
    Ok(String::new())
}
