//! work-on-app opens an agent in the repo of the app running in the tab it
//! was started from (Go: builtin_workonapp.go; TMUX-102).

use std::collections::HashMap;
use std::io::Write;
use std::path::Path;
use std::process::Command;

use at_language::{Query, RoleList, RoleProcesses};

use crate::builtins::{Builtin, Ctx, usage_error};
use crate::roles::{RunningRole, hand_role, role_repos};
use crate::said::{Cause, detail, fail, failf};
use crate::world::{ask, caller_target, known, lookup, parse_tab, text, user};

/// The tab option a work-on-app tab is opened with, naming the tab it came
/// from (@3).
pub const ORIGIN_TAB_OPTION: &str = "@at-origin-tab";
pub const FORGEJO_BASE: &str = "https://forgejo.romaine.life/";

/// Where repos are checked out: D:\repos on the PCs, /d/repos elsewhere.
#[cfg(windows)]
pub const REPOS_ROOT: &str = r"D:\repos";
#[cfg(not(windows))]
pub const REPOS_ROOT: &str = "/d/repos";

/// home-sync's machine/state.json, read live from the NAS.
pub const HOME_STATE: &str = r"\\NelsonNAS\files\shell-config-profile-home\machine\state.json";

pub static WORK_ON_APP: Builtin = Builtin {
    usage: "claude|codex",
    terminal: true,
    run: Some(run_work_on_app),
    ..Builtin::new(
        "work-on-app",
        "start an agent in the repo of the app running in the tab you came from",
    )
};

/// One running program.
#[derive(Clone, Debug, Default)]
pub struct Process {
    pub pid: u32,
    pub parent: u32,
    pub exe: String,
    pub started: u64,
    pub repo: String,
}

/// A program's file name, lower case, to its owner/name repo.
pub fn app_repos(file: &str) -> Result<HashMap<String, String>, Cause> {
    let (installed, _, _) = crate::tools::read_installed()
        .map_err(|(e, _, _)| fail("can't read which repo each app is in", e))?;
    let data = std::fs::read(file).map_err(|e| fail("can't read which repo each app is in", e))?;
    let state: serde_json::Value =
        serde_json::from_slice(&data).map_err(|e| fail(format!("can't read {file}"), e))?;
    let mut repos = HashMap::new();
    for tool in installed {
        if tool.repo.is_empty() {
            continue;
        }
        let mut programs = vec![tool.entry.clone()];
        if let Ok(entries) = std::fs::read_dir(crate::tools::installed_folder(&tool.tool)) {
            for e in entries.flatten() {
                if !e.path().is_dir() {
                    programs.push(e.file_name().to_string_lossy().into_owned());
                }
            }
        }
        for program in programs {
            if Path::new(&program)
                .extension()
                .is_some_and(|e| e.eq_ignore_ascii_case("exe"))
            {
                repos.insert(gopath::base(&program).to_lowercase(), tool.repo.clone());
            }
        }
    }
    if let Some(m) = state.get("appRepos").and_then(|v| v.as_object()) {
        for (exe, repo) in m {
            repos.insert(exe.to_lowercase(), repo.as_str().unwrap_or("").to_string());
        }
    }
    Ok(repos)
}

/// Walks down from the pane's own process, newest child first, and gives the
/// first known program; the pane's own process counts only when nothing
/// below it does. The second value names what the pane runs when no app was
/// recognized.
pub fn find_app(
    procs: &[Process],
    root: u32,
    repos: &HashMap<String, String>,
    roles: &HashMap<u32, String>,
) -> (String, String) {
    let known = |p: &Process| -> Option<String> {
        if let Some(r) = roles.get(&p.pid) {
            return Some(r.clone());
        }
        if !p.repo.is_empty() {
            return Some(p.repo.clone());
        }
        repos.get(&p.exe.to_lowercase()).cloned()
    };
    let mut children: HashMap<u32, Vec<Process>> = HashMap::new();
    let mut top: Option<Process> = None;
    for p in procs {
        if p.pid == root {
            top = Some(p.clone());
        } else {
            children.entry(p.parent).or_default().push(p.clone());
        }
    }
    let Some(top) = top else {
        return (String::new(), String::new());
    };
    let jobs = |p: &Process| -> Vec<Process> {
        let mut kids: Vec<Process> = children
            .get(&p.pid)
            .into_iter()
            .flatten()
            .filter(|k| k.started >= p.started && !k.exe.eq_ignore_ascii_case("conhost.exe"))
            .cloned()
            .collect();
        kids.sort_by_key(|a| std::cmp::Reverse(a.started));
        kids
    };
    let mut running = String::new();
    let mut queue: std::collections::VecDeque<Process> = jobs(&top).into();
    while let Some(p) = queue.pop_front() {
        if let Some(repo) = known(&p) {
            return (repo, String::new());
        }
        if running.is_empty() {
            running = p.exe.clone();
        }
        queue.extend(jobs(&p));
    }
    if let Some(repo) = known(&top) {
        return (repo, String::new());
    }
    if running.is_empty() {
        running = top.exe.clone();
    }
    (String::new(), running)
}

fn not_said(e: impl Into<Cause>) -> Cause {
    fail(
        "the world can't say what the tab you came from is running",
        e,
    )
}

/// What runs in the active pane of `tab`, by the world's record, and the
/// pane's own program among it.
pub fn pane_processes(tab: &str) -> Result<(Vec<Process>, u32), Cause> {
    let target = parse_tab(tab).map_err(not_said)?;
    let id = known(at_language::Field::PaneId);
    let r = ask(|w| {
        w.query(Query {
            target: Some(target),
            fields: vec![id.clone()],
        })
    })
    .map_err(not_said)?;
    let Some(at_language::value::Value::Pane(pane)) = lookup(&r, &id) else {
        return Err(not_said(detail(format!("no pane for tab {tab}"))));
    };
    let n = pane.id;
    let recorded = ask(|w| {
        w.role_processes(RoleProcesses {
            pane: Some(n),
            running: true,
            ..Default::default()
        })
    })
    .map_err(not_said)?;
    let mut procs = Vec::new();
    let mut root = 0;
    for r in &recorded.processes {
        procs.push(Process {
            pid: r.pid,
            parent: r.parent,
            exe: image_name(&r.image),
            started: r.started as u64,
            repo: hand_role(&r.image, &r.command_line),
        });
        if r.pid == r.owner {
            root = r.pid;
        }
    }
    if root == 0 {
        return Err(failf("the world recorded no program running in that tab"));
    }
    Ok((procs, root))
}

/// A recorded image's file name.
pub fn image_name(image: &str) -> String {
    match image.rfind(['\\', '/']) {
        Some(i) => image[i + 1..].to_string(),
        None => image.to_string(),
    }
}

/// The tab the one this runs in was opened from, empty when the world can't
/// say.
fn origin_tab() -> String {
    let field = user(ORIGIN_TAB_OPTION.trim_start_matches('@'));
    ask(|w| {
        w.query(Query {
            target: Some(caller_target()),
            fields: vec![field.clone()],
        })
    })
    .map(|r| text(&r, &field))
    .unwrap_or_default()
}

/// The repo of each role the world runs now, by its pid.
fn world_role_repos() -> HashMap<u32, String> {
    let Ok(r) = ask(|w| w.role_list(RoleList::default())) else {
        return HashMap::new();
    };
    let running: Vec<RunningRole> = r
        .roles
        .iter()
        .map(|role| RunningRole {
            role: role.role.clone(),
            folder: role.folder.clone(),
            pid: role.pid,
        })
        .collect();
    role_repos(&running)
}

/// The local checkout of an owner/name repo, cloned when this PC has none.
pub fn repo_checkout(out: &mut dyn Write, root: &str, repo: &str) -> Result<String, Cause> {
    let base = repo.rsplit('/').next().unwrap_or(repo);
    let dir = gopath::join(&[root, base]);
    if std::fs::metadata(Path::new(&dir).join(".git")).is_ok() {
        return Ok(dir);
    }
    if std::fs::metadata(&dir).is_ok() {
        return Err(failf(format!("{dir} exists but isn't a git checkout")));
    }
    let _ = writeln!(out, "Cloning {repo} into {dir}");
    let status = Command::new("git")
        .args(["clone", &format!("{FORGEJO_BASE}{repo}.git"), &dir])
        .status();
    match status {
        Ok(s) if s.success() => Ok(dir),
        Ok(s) => Err(fail(
            format!("couldn't clone {repo} (git's reason is above)"),
            detail(crate::folders::exit_text(&s)),
        )),
        Err(e) => Err(fail(
            format!("couldn't clone {repo} (git's reason is above)"),
            e,
        )),
    }
}

fn agent_name(agent: &str) -> &'static str {
    if agent == "codex" { "Codex" } else { "Claude" }
}

/// The folder the agent starts in: the app's repo, else one the person
/// picks, the picker saying why it appeared.
fn work_folder(out: &mut dyn Write, agent: &str, tab: &str) -> Result<String, Cause> {
    let repos = app_repos(HOME_STATE)?;
    let (procs, pid) = pane_processes(tab)?;
    let (repo, running) = find_app(&procs, pid, &repos, &world_role_repos());
    if !repo.is_empty() {
        return repo_checkout(out, REPOS_ROOT, &repo);
    }
    let mut start = crate::tabdir::tab_folder(tab);
    if start.is_empty() {
        start = REPOS_ROOT.into();
    }
    let running = if running.is_empty() {
        "nothing".into()
    } else {
        running
    };
    let title = format!(
        "No app recognized (that tab is running {running}). Start {} in",
        agent_name(agent)
    );
    crate::builtin_misc::pick_folder(&["--title", &title, "--start-dir", &start])
}

fn run_work_on_app(_: &Ctx, out: &mut dyn Write, args: &[String]) -> Result<String, Cause> {
    if args.len() != 1 || (args[0] != "claude" && args[0] != "codex") {
        return Err(usage_error("work-on-app"));
    }
    let agent = args[0].as_str();
    let tab = origin_tab();
    if tab.is_empty() {
        return Err(failf(
            "the world didn't say which tab this was started from: use the at menu or the Ctrl+T chord",
        ));
    }
    let dir = work_folder(out, agent, &tab)?;
    if dir.is_empty() {
        return Ok(String::new());
    }
    if agent == "claude" {
        crate::claude_app::start_claude(&dir, "", false)?;
        return Ok(String::new());
    }
    let program = crate::builtin_agents::codex_program()?;
    crate::builtin_agents::start_codex(&program, &dir, &[])?;
    Ok(String::new())
}
