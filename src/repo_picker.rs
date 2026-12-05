//! The agent launchers start in a repo picked from Forgejo (Go:
//! repo_picker.go; FZTA-17): Nelson's starred repos, then the repos this
//! PC's latest Claude and Codex sessions ran in, then the rest by latest
//! change. A pick opens this PC's checkout, else clones into D:\repos.

use std::collections::HashMap;
use std::io::{BufRead, BufReader, Write};
use std::path::{Path, PathBuf};
use std::process::{Command, Stdio};
use std::time::{Duration, SystemTime};

use fzt::state::{Config, Item, ItemAction};
use serde_json::Value;

use crate::builtin_claude_resume::ago;
use crate::builtin_claude_search::one_line;
use crate::builtin_misc::{hostname, pick_folder};
use crate::builtin_workonapp::{FORGEJO_BASE, HOME_STATE, REPOS_ROOT, repo_checkout};
use crate::said::{Cause, answered, fail, failf, log_failure, said_or};

const FORGEJO_TIMEOUT: Duration = Duration::from_secs(8);
const RECENT_WINDOW: Duration = Duration::from_secs(30 * 24 * 3600);
const RECENT_LIMIT: usize = 8;
const CODEX_RECENT_FILES: usize = 300;
const FORGEJO_PAGE_SIZE: usize = 50;

#[derive(Clone, Debug, Default)]
pub struct ForgejoRepo {
    pub full_name: String,
    pub name: String,
    pub about: String,
    pub mirror: bool,
    pub archived: bool,
    /// Unix nanoseconds; 0 when unknown.
    pub updated: i64,
}

/// One repo row: a Forgejo repo, a checkout on this PC, or both.
#[derive(Clone, Debug, Default)]
pub struct RepoChoice {
    pub name: String,
    pub full_name: String,
    pub about: String,
    pub dir: String,
    pub starred: bool,
    pub recent: Option<SystemTime>,
    pub updated: i64,
}

fn forgejo_api() -> String {
    format!("{FORGEJO_BASE}api/v1")
}

/// The token git holds for Forgejo, without prompting.
fn git_credential_token() -> Result<String, Cause> {
    let host = FORGEJO_BASE
        .trim_start_matches("https://")
        .trim_end_matches('/')
        .to_string();
    let mut child = Command::new("git")
        .args(["-c", "credential.interactive=false", "credential", "fill"])
        .env("GIT_TERMINAL_PROMPT", "0")
        .env("GCM_INTERACTIVE", "never")
        .stdin(Stdio::piped())
        .stdout(Stdio::piped())
        .stderr(Stdio::null())
        .spawn()
        .map_err(|e| fail(format!("git has no sign-in for {host}"), e))?;
    if let Some(mut stdin) = child.stdin.take() {
        let _ = write!(stdin, "protocol=https\nhost={host}\n\n");
    }
    let out = child
        .wait_with_output()
        .map_err(|e| fail(format!("git has no sign-in for {host}"), e))?;
    if !out.status.success() {
        return Err(fail(
            format!("git has no sign-in for {host}"),
            crate::said::detail(crate::folders::exit_text(&out.status)),
        ));
    }
    for line in String::from_utf8_lossy(&out.stdout).split('\n') {
        if let Some(v) = line.trim_end_matches('\r').strip_prefix("password=")
            && !v.is_empty()
        {
            return Ok(v.to_string());
        }
    }
    Err(failf(format!("git has no sign-in for {host}")))
}

fn client() -> netclient::Client {
    netclient::Client::new(netclient::Options {
        dial: FORGEJO_TIMEOUT,
        headers: FORGEJO_TIMEOUT,
        idle: FORGEJO_TIMEOUT,
        no_retry: true,
        ..Default::default()
    })
}

fn repo_of(v: &Value) -> ForgejoRepo {
    let s = |k: &str| v.get(k).and_then(Value::as_str).unwrap_or("").to_string();
    let b = |k: &str| v.get(k).and_then(Value::as_bool).unwrap_or(false);
    ForgejoRepo {
        full_name: s("full_name"),
        name: s("name"),
        about: s("description"),
        mirror: b("mirror"),
        archived: b("archived"),
        updated: gotime::parse(gotime::RFC3339, &s("updated_at"))
            .map(|t| t.unix_nanos())
            .unwrap_or(0),
    }
}

/// One page of a Forgejo list endpoint, and the total its answer says the
/// list has (None when it doesn't say).
fn forgejo_page(
    client: &netclient::Client,
    token: &str,
    endpoint: &str,
    wrapped: bool,
    n: usize,
) -> Result<(Vec<ForgejoRepo>, Option<usize>), Cause> {
    let sep = if endpoint.contains('?') { "&" } else { "?" };
    let url = format!(
        "{}{endpoint}{sep}limit={FORGEJO_PAGE_SIZE}&page={n}",
        forgejo_api()
    );
    let resp = client
        .send(netclient::Request::get(&url).header("Authorization", &format!("token {token}")))
        .map_err(|e| fail("Forgejo can't be reached", e))?;
    if resp.status() != 200 {
        return Err(answered("Forgejo", resp.status(), &[]));
    }
    let total = resp
        .header("X-Total-Count")
        .and_then(crate::builtin_net::atoi)
        .map(|t| t as usize);
    let body = resp
        .text()
        .map_err(|e| fail("Forgejo's answer can't be read", e))?;
    let v: Value =
        serde_json::from_str(&body).map_err(|e| fail("Forgejo's answer can't be read", e))?;
    let list = if wrapped {
        v.get("data").cloned().unwrap_or(Value::Null)
    } else {
        v
    };
    let repos = match list {
        Value::Array(a) => a.iter().map(repo_of).collect(),
        Value::Null => Vec::new(),
        _ => return Err(failf("Forgejo's answer can't be read")),
    };
    Ok((repos, total))
}

/// Every page of a Forgejo list endpoint: the first, then all the rest its
/// total says there are at once.
fn forgejo_list(
    client: &netclient::Client,
    token: &str,
    endpoint: &str,
    wrapped: bool,
) -> Result<Vec<ForgejoRepo>, Cause> {
    let (first, total) = forgejo_page(client, token, endpoint, wrapped, 1)?;
    let Some(total) = total else {
        let mut all = first.clone();
        let mut got = first;
        let mut n = 2;
        while got.len() == FORGEJO_PAGE_SIZE {
            got = forgejo_page(client, token, endpoint, wrapped, n)?.0;
            all.extend(got.iter().cloned());
            n += 1;
        }
        return Ok(all);
    };
    let pages = total.div_ceil(FORGEJO_PAGE_SIZE);
    let rest: Vec<Result<Vec<ForgejoRepo>, Cause>> = std::thread::scope(|s| {
        let handles: Vec<_> = (2..=pages)
            .map(|n| {
                s.spawn(move || forgejo_page(client, token, endpoint, wrapped, n).map(|p| p.0))
            })
            .collect();
        handles
            .into_iter()
            .map(|h| h.join().unwrap_or_else(|_| Err(failf("a page panicked"))))
            .collect()
    });
    let mut all = first;
    for r in rest {
        all.extend(r?);
    }
    Ok(all)
}

/// The repos Nelson can reach and the ones he starred; mirrors and archived
/// repos left out.
fn forgejo_repos() -> Result<(Vec<ForgejoRepo>, HashMap<String, bool>), Cause> {
    let token = git_credential_token()?;
    let c = client();
    let (stars, all) = std::thread::scope(|s| {
        let stars = s.spawn(|| forgejo_list(&c, &token, "/user/starred?brief=true", false));
        let all = forgejo_list(
            &c,
            &token,
            "/repos/search?sort=updated&order=desc&brief=true",
            true,
        );
        (
            stars
                .join()
                .unwrap_or_else(|_| Err(failf("the starred list panicked"))),
            all,
        )
    });
    let all = all?;
    let stars = stars?;
    let starred = stars
        .iter()
        .map(|r| (r.name.to_lowercase(), true))
        .collect();
    Ok((
        all.into_iter()
            .filter(|r| !r.mirror && !r.archived)
            .collect(),
        starred,
    ))
}

/// The repo name in a git remote URL: https, ssh or scp form.
pub fn remote_name(u: &str) -> String {
    let u = u.trim_end_matches('/');
    let u = u.strip_suffix(".git").unwrap_or(u);
    match u.rfind(['/', ':']) {
        Some(i) => u[i + 1..].to_string(),
        None => u.to_string(),
    }
}

/// The origin remote's URL in a git config (Go: the pattern
/// `(?m)^\[remote "origin"\][^\[]*?^\s*url\s*=\s*(\S+)`).
pub fn origin_url(config: &str) -> Option<String> {
    let start = config
        .match_indices("[remote \"origin\"]")
        .find(|(i, _)| *i == 0 || config.as_bytes()[i - 1] == b'\n')?
        .0
        + "[remote \"origin\"]".len();
    let rest = &config[start..];
    let mut offset = 0;
    for line in rest.split_inclusive('\n') {
        let at_line_start = offset > 0;
        offset += line.len();
        if !at_line_start {
            if line.contains('[') {
                return None;
            }
            continue;
        }
        let t = line.trim_start();
        if let Some(after) = t.strip_prefix("url") {
            let after = after.trim_start();
            if let Some(v) = after.strip_prefix('=') {
                let v = v.trim_start();
                let value: String = v.chars().take_while(|c| !c.is_whitespace()).collect();
                if !value.is_empty() {
                    return Some(value);
                }
            }
        }
        if line.contains('[') {
            return None;
        }
    }
    None
}

/// The repo checked out in `dir`, from its origin remote, else its folder;
/// None for a folder that isn't a checkout.
fn checkout_name(dir: &Path) -> Option<String> {
    let git_dir = dir.join(".git");
    let info = std::fs::metadata(&git_dir).ok()?;
    if info.is_dir()
        && let Ok(b) = std::fs::read_to_string(git_dir.join("config"))
        && let Some(u) = origin_url(&b)
    {
        let name = remote_name(&u);
        if !name.is_empty() {
            return Some(name);
        }
    }
    Some(dir.file_name()?.to_string_lossy().into_owned())
}

/// Each repo name, lower case, to this PC's checkout of it.
fn local_checkouts(root: &str, extra: &[String]) -> HashMap<String, String> {
    let mut found = HashMap::new();
    let mut dirs: Vec<PathBuf> = std::fs::read_dir(root)
        .map(|r| {
            r.flatten()
                .filter(|e| e.path().is_dir())
                .map(|e| e.path())
                .collect()
        })
        .unwrap_or_default();
    dirs.sort();
    dirs.extend(extra.iter().map(PathBuf::from));
    for dir in dirs {
        if let Some(name) = checkout_name(&dir) {
            found
                .entry(name.to_lowercase())
                .or_insert_with(|| dir.to_string_lossy().into_owned());
        }
    }
    found
}

/// The checkouts home-sync keeps outside D:\repos on this PC.
fn managed_checkouts(state_file: &str, computer: &str) -> Vec<String> {
    let Ok(data) = std::fs::read(state_file) else {
        return Vec::new();
    };
    let Ok(state) = serde_json::from_slice::<Value>(&data) else {
        return Vec::new();
    };
    let mut dirs = Vec::new();
    if let Some(s) = state
        .get("shellConfig")
        .and_then(Value::as_str)
        .filter(|s| !s.is_empty())
    {
        dirs.push(s.to_string());
    }
    if let Some(machines) = state.get("machines").and_then(Value::as_object) {
        for m in machines.values() {
            let c = m.get("computer").and_then(Value::as_str).unwrap_or("");
            if !c.eq_ignore_ascii_case(computer) {
                continue;
            }
            if let Some(profiles) = m.get("profiles").and_then(Value::as_object) {
                for file in profiles.values().filter_map(Value::as_str) {
                    let mut dir = gopath::dir(file);
                    while dir != gopath::dir(&dir) {
                        if std::fs::metadata(Path::new(&dir).join(".git")).is_ok() {
                            dirs.push(dir.clone());
                            break;
                        }
                        dir = gopath::dir(&dir);
                    }
                }
            }
        }
    }
    dirs
}

/// The folder name Claude Code files a working folder's sessions under.
pub fn claude_project_key(dir: &str) -> String {
    dir.chars()
        .map(|r| if r.is_ascii_alphanumeric() { r } else { '-' })
        .collect()
}

/// For each checkout, when a Claude session last ran in it or a worktree.
fn claude_recent(
    projects: &Path,
    checkouts: &HashMap<String, String>,
    since: SystemTime,
) -> HashMap<String, SystemTime> {
    let keys: HashMap<String, String> = checkouts
        .iter()
        .map(|(name, dir)| (claude_project_key(dir), name.clone()))
        .collect();
    let sep = std::path::MAIN_SEPARATOR;
    let worktree = claude_project_key(&format!("{sep}.claude{sep}worktrees{sep}"));
    let mut recent: HashMap<String, SystemTime> = HashMap::new();
    for e in std::fs::read_dir(projects).into_iter().flatten().flatten() {
        let mut key = e.file_name().to_string_lossy().into_owned();
        if let Some(i) = key.find(&worktree).filter(|&i| i > 0) {
            key.truncate(i);
        }
        let Some(name) = keys.get(&key) else { continue };
        if !e.path().is_dir() {
            continue;
        }
        for f in std::fs::read_dir(e.path()).into_iter().flatten().flatten() {
            if !f.file_name().to_string_lossy().ends_with(".jsonl") {
                continue;
            }
            if let Ok(m) = f.metadata().and_then(|m| m.modified())
                && m > since
                && recent.get(name).is_none_or(|r| m > *r)
            {
                recent.insert(name.clone(), m);
            }
        }
    }
    recent
}

/// For each checkout, when an interactive Codex session last started in it.
fn codex_recent(
    sessions: &Path,
    checkouts: &HashMap<String, String>,
    since: SystemTime,
) -> HashMap<String, SystemTime> {
    let mut newest: Vec<(PathBuf, SystemTime)> = Vec::new();
    let level = |p: &Path| -> Vec<PathBuf> {
        let mut v: Vec<PathBuf> = std::fs::read_dir(p)
            .into_iter()
            .flatten()
            .flatten()
            .map(|e| e.path())
            .collect();
        v.sort();
        v
    };
    for y in level(sessions) {
        for m in level(&y) {
            for d in level(&m) {
                for f in level(&d) {
                    if f.extension().is_some_and(|e| e == "jsonl")
                        && let Ok(t) = std::fs::metadata(&f).and_then(|m| m.modified())
                        && t > since
                    {
                        newest.push((f, t));
                    }
                }
            }
        }
    }
    newest.sort_by_key(|a| std::cmp::Reverse(a.1));
    newest.truncate(CODEX_RECENT_FILES);
    let mut recent: HashMap<String, SystemTime> = HashMap::new();
    for (path, modified) in newest {
        let (cwd, source) = codex_session_start(&path);
        if cwd.is_empty() || source == "exec" {
            continue;
        }
        for (name, dir) in checkouts {
            if in_checkout(&cwd, dir) && recent.get(name).is_none_or(|r| modified > *r) {
                recent.insert(name.clone(), modified);
            }
        }
    }
    recent
}

/// A Codex session's first line, its session_meta: its folder and source.
fn codex_session_start(file: &Path) -> (String, String) {
    let Ok(fh) = std::fs::File::open(file) else {
        return (String::new(), String::new());
    };
    let mut line = String::new();
    let _ = BufReader::with_capacity(64 << 10, fh).read_line(&mut line);
    let Ok(meta) = serde_json::from_str::<Value>(&line) else {
        return (String::new(), String::new());
    };
    if meta.get("type").and_then(Value::as_str) != Some("session_meta") {
        return (String::new(), String::new());
    }
    let p = meta.get("payload");
    let cwd = p
        .and_then(|p| p.get("cwd"))
        .and_then(Value::as_str)
        .unwrap_or("");
    let source = p
        .and_then(|p| p.get("source"))
        .and_then(Value::as_str)
        .unwrap_or("");
    (cwd.into(), source.into())
}

/// Whether `folder` is the checkout `dir` or one of its worktrees.
pub fn in_checkout(folder: &str, dir: &str) -> bool {
    let (folder, dir) = (gopath::clean(folder), gopath::clean(dir));
    if folder.eq_ignore_ascii_case(&dir) {
        return true;
    }
    let prefix = format!(
        "{}{}",
        gopath::join(&[&dir, ".claude", "worktrees"]),
        gopath::SEPARATOR
    );
    folder.len() > prefix.len()
        && folder.is_char_boundary(prefix.len())
        && folder[..prefix.len()].eq_ignore_ascii_case(&prefix)
}

/// What Forgejo lists merged with this PC's checkouts and sessions, in
/// picker order: starred by name, then recent, newest first, then the rest
/// by latest change.
pub fn repo_choices(
    repos: &[ForgejoRepo],
    starred: &HashMap<String, bool>,
    listed: bool,
    checkouts: &HashMap<String, String>,
    recent: &HashMap<String, SystemTime>,
) -> Vec<RepoChoice> {
    let mut out: Vec<RepoChoice> = if listed {
        repos
            .iter()
            .map(|r| {
                let key = r.name.to_lowercase();
                RepoChoice {
                    name: r.name.clone(),
                    full_name: r.full_name.clone(),
                    about: r.about.clone(),
                    dir: checkouts.get(&key).cloned().unwrap_or_default(),
                    starred: starred.get(&key).copied().unwrap_or(false),
                    recent: recent.get(&key).copied(),
                    updated: r.updated,
                }
            })
            .collect()
    } else {
        let mut keys: Vec<&String> = checkouts.keys().collect();
        keys.sort();
        keys.into_iter()
            .map(|key| RepoChoice {
                name: gopath::base(&checkouts[key]),
                dir: checkouts[key].clone(),
                recent: recent.get(key).copied(),
                ..Default::default()
            })
            .collect()
    };
    let rank = |c: &RepoChoice| {
        if c.starred {
            0
        } else if c.recent.is_some() {
            1
        } else {
            2
        }
    };
    out.sort_by(|a, b| {
        let (ra, rb) = (rank(a), rank(b));
        if ra != rb {
            return ra.cmp(&rb);
        }
        match ra {
            0 => a.name.to_lowercase().cmp(&b.name.to_lowercase()),
            1 => b.recent.cmp(&a.recent),
            _ => b
                .updated
                .cmp(&a.updated)
                .then_with(|| a.name.to_lowercase().cmp(&b.name.to_lowercase())),
        }
    });
    out
}

impl RepoChoice {
    pub fn describe(&self, now: SystemTime) -> String {
        let mut parts = Vec::new();
        if self.starred {
            parts.push("★ starred".to_string());
        }
        if let Some(r) = self.recent {
            parts.push(format!("last session {}", ago(r, now)));
        }
        if self.dir.is_empty() {
            parts.push(format!("not on this PC: clones into {REPOS_ROOT}"));
        }
        if !self.full_name.is_empty() {
            let owner = match self.full_name.rfind('/') {
                Some(i) if i > 0 => self.full_name[..i].to_string(),
                Some(_) => "/".into(),
                None => ".".into(),
            };
            parts.push(owner);
        }
        if !self.about.is_empty() {
            parts.push(one_line(&self.about, 80));
        }
        parts.join(" · ")
    }
}

const PICK_REPOS: &str = "repos";
const PICK_BROWSE: &str = "browse";

/// The picker's rows: the header, the two fixed rows, then one row per repo.
pub fn pick_items(choices: &[RepoChoice], now: SystemTime) -> Vec<Item> {
    let row = |name: &str, about: &str, action: &str| Item {
        fields: vec![name.into(), about.into()],
        parent_idx: -1,
        property_of: -1,
        action: Some(ItemAction {
            kind: "command".into(),
            target: action.into(),
        }),
        ..Default::default()
    };
    let mut items = vec![
        Item {
            fields: vec![
                "Repo".into(),
                "★ starred on Forgejo · last session here · owner · about".into(),
            ],
            depth: -1,
            ..Default::default()
        },
        row(
            REPOS_ROOT,
            "start in the repos folder itself, no repo",
            PICK_REPOS,
        ),
        row("browse folders…", "pick any folder", PICK_BROWSE),
    ];
    for (i, c) in choices.iter().enumerate() {
        items.push(row(&c.name, &c.describe(now), &i.to_string()));
    }
    items
}

/// Shows the picker and gives the folder to start `agent` in; "" when the
/// picker was closed.
fn choose_repo_folder(
    out: &mut dyn Write,
    agent: &str,
    browse_start: &str,
) -> Result<String, Cause> {
    let home =
        std::env::var(if cfg!(windows) { "USERPROFILE" } else { "HOME" }).unwrap_or_default();
    let computer = hostname().unwrap_or_default();
    let checkouts = local_checkouts(REPOS_ROOT, &managed_checkouts(HOME_STATE, &computer));
    let since = SystemTime::now() - RECENT_WINDOW;
    let (listed, mut recent) = std::thread::scope(|s| {
        let listed = s.spawn(forgejo_repos);
        let mut recent = claude_recent(
            &Path::new(&home).join(".claude").join("projects"),
            &checkouts,
            since,
        );
        for (name, t) in codex_recent(
            &Path::new(&home).join(".codex").join("sessions"),
            &checkouts,
            since,
        ) {
            if recent.get(&name).is_none_or(|r| t > *r) {
                recent.insert(name, t);
            }
        }
        (
            listed
                .join()
                .unwrap_or_else(|_| Err(failf("Forgejo's list panicked"))),
            recent,
        )
    });
    recent = newest_only(recent, RECENT_LIMIT);
    let (repos, starred, list_err) = match listed {
        Ok((r, s)) => (r, s, None),
        Err(e) => (Vec::new(), HashMap::new(), Some(e)),
    };
    let choices = repo_choices(&repos, &starred, list_err.is_none(), &checkouts, &recent);
    let mut title = format!("Start {agent} in ({} repos)", choices.len());
    if let Some(e) = list_err {
        let said = log_failure(
            "",
            &format!("repo picker for {agent}"),
            "",
            said_or(e, "Forgejo's list didn't load").as_ref(),
        );
        title = format!("Start {agent} in: {said}, so only this PC's repos are listed");
    }
    let cfg = Config {
        border: true,
        hide_palette: true,
        header_lines: 1,
        title,
        ..Default::default()
    };
    let pick = fzt::terminal::run(
        pick_items(&choices, SystemTime::now()),
        cfg,
        fzt::host::ENGINE_VERSION,
    )
    .map_err(Cause::from)?;
    let Some(action) = pick
        .item
        .as_ref()
        .and_then(|i| i.action.as_ref())
        .filter(|_| pick.kind == "select")
    else {
        return Ok(String::new());
    };
    match action.target.as_str() {
        PICK_REPOS => Ok(REPOS_ROOT.into()),
        PICK_BROWSE => {
            let title = format!("Start {agent} in");
            pick_folder(&["--title", &title, "--start-dir", browse_start])
        }
        target => {
            let i: usize = target
                .parse()
                .ok()
                .filter(|&i: &usize| i < choices.len())
                .ok_or_else(|| failf("the picker returned a row it wasn't given"))?;
            let c = &choices[i];
            if !c.dir.is_empty() {
                return Ok(c.dir.clone());
            }
            repo_checkout(out, REPOS_ROOT, &c.full_name)
        }
    }
}

/// The `limit` most recent entries.
fn newest_only(recent: HashMap<String, SystemTime>, limit: usize) -> HashMap<String, SystemTime> {
    let mut names: Vec<(String, SystemTime)> = recent.into_iter().collect();
    names.sort_by_key(|a| std::cmp::Reverse(a.1));
    names.truncate(limit);
    names.into_iter().collect()
}

/// Where a launcher starts `agent`: given a folder, the folder browser opens
/// there; otherwise the repo picker.
pub fn launch_folder(
    out: &mut dyn Write,
    agent: &str,
    browse_start: &str,
    args: &[String],
) -> Result<String, Cause> {
    if args.len() == 1 {
        let title = format!("Start {agent} in");
        return pick_folder(&["--title", &title, "--start-dir", &args[0]]);
    }
    choose_repo_folder(out, agent, browse_start)
}
