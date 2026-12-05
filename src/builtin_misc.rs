//! Small built-ins (Go: builtin_apps.go, builtin_reboot.go,
//! builtin_fnlock.go, builtin_git.go).

use std::io::{BufRead, Write};
use std::process::{Command, Stdio};

use crate::args::{expand_args, join_args};
use crate::builtins::{Builtin, Ctx, FolderRow, usage_error};
use crate::claude_app::{APP_AT_CLAUDE, claude_argv, read_claude_app, respawn_as, start_claude};
use crate::handoff::open_url;
use crate::run::{Step, StepKind, program_command};
use crate::said::{Cause, fail, failf, ran_failed};
use crate::tools::tool_path;

pub static RESTART_FZT_PICKER: Builtin = Builtin {
    run: Some(run_fzt_picker),
    ..Builtin::new(
        "restart-fzt-picker",
        "restart fzt-picker, the file-dialog injector, on its current release",
    )
};

// show's bare name is the sessions role's, its old alias for option show,
// so this one is fzt-automate show.
pub static SHOW: Builtin = Builtin {
    usage: "<program> [arguments]",
    terminal: true,
    prefixed: true,
    run: Some(run_show),
    ..Builtin::new(
        "show",
        "run a program in its own tab and keep its output there until Enter",
    )
};

pub static EXPLORE: Builtin = Builtin {
    terminal: true,
    run: Some(run_explore),
    ..Builtin::new("explore", "pick a folder, then open it in Explorer")
};

pub static LAUNCH_CLAUDE: Builtin = Builtin {
    usage: "[start-folder]",
    terminal: true,
    run: Some(run_launch_claude),
    ..Builtin::new(
        "launch-claude",
        "pick a repo from Forgejo (or a folder), then start the Claude app state.json names there in this tab",
    )
};

pub static OLLAMA_RUNNING: Builtin = Builtin {
    rows: Some(ollama_running_rows),
    ..Builtin::new(
        "ollama-running",
        "folder: the ollama models running now; picking one stops it",
    )
};

pub static REBOOT: Builtin = Builtin {
    rows: Some(reboot_rows),
    ..Builtin::new(
        "reboot",
        "folder: restarting this PC, one pick inside it so no search can start it",
    )
};

pub static FNLOCK: Builtin = Builtin {
    run: Some(run_fn_lock),
    ..Builtin::new("fnlock", "turn Fn lock on for the Logitech K400+ keyboards")
};

pub static GITPRUNE: Builtin = Builtin {
    run: Some(run_git_prune),
    ..Builtin::new(
        "gitprune",
        "delete every local branch but main and the one checked out, in the tab's repo",
    )
};

pub static GITREPO: Builtin = Builtin {
    run: Some(run_git_repo),
    ..Builtin::new("gitrepo", "open the tab's repo on GitHub")
};

fn run_fzt_picker(_: &Ctx, _: &mut dyn Write, args: &[String]) -> Result<String, Cause> {
    if !args.is_empty() {
        return Err(usage_error("restart-fzt-picker"));
    }
    let path = tool_path("fzt-picker", "")?;
    crate::system::stop_processes("fzt-picker.exe")?;
    // Started by the shell, as Start-Process did, so it outlives the menu.
    open_url(&path).map_err(|e| fail("fzt-picker didn't start", e))?;
    Ok(
        "fzt-picker restarted. Apps already running keep the hook they loaded until they restart."
            .into(),
    )
}

/// Runs a program with the tab's terminal, then holds the tab until Enter.
fn run_show(_: &Ctx, out: &mut dyn Write, args: &[String]) -> Result<String, Cause> {
    if args.is_empty() {
        return Err(usage_error("show"));
    }
    let args = expand_args(args)?;
    let mut cmd = program_command(&args)?;
    let run = cmd.status();
    let _ = write!(out, "\n[press Enter to close]");
    let _ = out.flush();
    let mut line = String::new();
    let _ = std::io::stdin().lock().read_line(&mut line);
    let label = Step {
        kind: StepKind::Program,
        b: None,
        args: args.clone(),
        line: String::new(),
        dir: String::new(),
        app: String::new(),
    }
    .label();
    match run {
        Ok(s) if s.success() => Ok(String::new()),
        Ok(s) => Err(fail(
            format!("{label} failed"),
            crate::said::detail(crate::folders::exit_text(&s)),
        )),
        Err(e) => Err(fail(format!("{label} failed"), e)),
    }
}

/// Runs fzt-picker's folder picker in this terminal: the folder picked,
/// empty when it was closed without one.
pub fn pick_folder(extra: &[&str]) -> Result<String, Cause> {
    let picker = tool_path("fzt-picker", "fzt-picker-frontend.exe")?;
    let out = Command::new(picker)
        .arg("--folders-only")
        .args(extra)
        .stdin(Stdio::inherit())
        .stderr(Stdio::inherit())
        .output()
        .map_err(|e| fail("the folder picker didn't run", e))?;
    let picked = String::from_utf8_lossy(&out.stdout).trim().to_string();
    if !out.status.success() {
        if picked.is_empty() {
            return Ok(String::new()); // closed without a pick
        }
        return Err(fail(
            "the folder picker didn't run",
            crate::said::detail(crate::folders::exit_text(&out.status)),
        ));
    }
    Ok(picked)
}

fn run_explore(_: &Ctx, _: &mut dyn Write, _: &[String]) -> Result<String, Cause> {
    let dir = pick_folder(&[])?;
    if dir.is_empty() {
        return Ok(String::new());
    }
    open_url(&dir)?;
    Ok(String::new())
}

/// Starts the Claude app in the folder picked, in this tab. at-claude picks
/// the repo itself (ATC-194); only Claude Code, or a folder to browse from,
/// uses this picker.
fn run_launch_claude(_: &Ctx, out: &mut dyn Write, args: &[String]) -> Result<String, Cause> {
    if args.len() > 1 {
        return Err(usage_error("launch-claude"));
    }
    crate::world::caller_pane()?;
    if args.is_empty() {
        let app = read_claude_app()?;
        if app == APP_AT_CLAUDE {
            let mut argv = claude_argv(&app, "", false)?;
            argv.push("-pick-repo".into());
            respawn_as(crate::builtin_workonapp::REPOS_ROOT, &app, argv)?;
            return Ok(String::new());
        }
    }
    let dir = crate::repo_picker::launch_folder(
        out,
        "Claude",
        crate::builtin_workonapp::REPOS_ROOT,
        args,
    )?;
    if dir.is_empty() {
        return Ok(String::new());
    }
    start_claude(&dir, "", false)?;
    Ok(String::new())
}

fn ollama_running_rows(_: &Ctx, _: &[String]) -> Result<Vec<FolderRow>, Cause> {
    let out = Command::new("ollama")
        .arg("ps")
        .stdin(Stdio::null())
        .stderr(Stdio::null())
        .output()
        .map_err(|e| fail("ollama couldn't list its running models", e))?;
    if !out.status.success() {
        return Err(fail(
            "ollama couldn't list its running models",
            crate::said::detail(crate::folders::exit_text(&out.status)),
        ));
    }
    let text = String::from_utf8_lossy(&out.stdout);
    let mut rows: Vec<FolderRow> = text
        .trim()
        .split('\n')
        .skip(1) // the header
        .filter_map(|l| l.split_whitespace().next())
        .map(|name| FolderRow::new(name, "stop it", join_args(&["ollama", "stop", name])))
        .collect();
    if rows.is_empty() {
        rows.push(FolderRow::new("no models running", "", ""));
    }
    Ok(rows)
}

/// Restarts the PC the way Start's Restart does: no delay, and an app with
/// unsaved work can still hold it.
pub const REBOOT_ACTION: &str = "shutdown /r /t 0";

fn reboot_rows(_: &Ctx, args: &[String]) -> Result<Vec<FolderRow>, Cause> {
    if !args.is_empty() {
        return Err(usage_error("reboot"));
    }
    let name = hostname()
        .filter(|n| !n.is_empty())
        .map_or_else(|| "this PC".to_string(), |n| n.to_lowercase());
    Ok(vec![FolderRow::new(
        "restart now",
        format!("Restart {name}; your tabs come back when you sign in"),
        REBOOT_ACTION,
    )])
}

/// This PC's name (Go: os.Hostname).
pub fn hostname() -> Option<String> {
    if cfg!(windows) {
        return std::env::var("COMPUTERNAME").ok();
    }
    std::fs::read_to_string("/proc/sys/kernel/hostname")
        .ok()
        .map(|s| s.trim().to_string())
        .or_else(|| std::env::var("HOSTNAME").ok())
}

const LOGITECH_VENDOR: u16 = 0x046d;
const UNIFYING_RECEIVER: u16 = 0xc52b;
const FN_LOCK_REPORTS: [[u8; 7]; 2] = [
    [0x10, 0x01, 0x09, 0x19, 0x00, 0x00, 0x00],
    [0x10, 0x02, 0x09, 0x19, 0x00, 0x00, 0x00],
];

fn run_fn_lock(_: &Ctx, _: &mut dyn Write, _: &[String]) -> Result<String, Cause> {
    for i in crate::system::hid_interfaces()? {
        if i.vendor == LOGITECH_VENDOR
            && i.product == UNIFYING_RECEIVER
            && i.usage_page == 0xFF00
            && i.usage == 1
        {
            let reports: Vec<&[u8]> = FN_LOCK_REPORTS.iter().map(|r| &r[..]).collect();
            crate::system::write_hid(&i.path, &reports)
                .map_err(|e| fail("the K400+ receiver didn't take the Fn lock setting", e))?;
            return Ok("Fn lock enabled on all K400+ keyboards".into());
        }
    }
    Err(failf("no K400+ receiver is plugged in"))
}

fn no_tab_folder() -> Cause {
    failf("the tab you're on hasn't said which folder it's in")
}

/// Runs git in `dir` and returns its output; on failure git's own message
/// is the cause, for the log.
pub fn git(dir: &str, args: &[&str]) -> Result<String, Cause> {
    let out = Command::new("git")
        .arg("-C")
        .arg(dir)
        .args(args)
        .stdin(Stdio::null())
        .output()
        .map_err(|e| ran_failed(&format!("git {}", args[0]), &e, &[]))?;
    let mut combined = out.stdout.clone();
    combined.extend_from_slice(&out.stderr);
    if !out.status.success() {
        return Err(ran_failed(
            &format!("git {}", args[0]),
            &crate::folders::exit_text(&out.status),
            &combined,
        ));
    }
    Ok(String::from_utf8_lossy(&combined).trim().to_string())
}

fn run_git_prune(ctx: &Ctx, _: &mut dyn Write, _: &[String]) -> Result<String, Cause> {
    let dir = &ctx.dir;
    if dir.is_empty() {
        return Err(no_tab_folder());
    }
    let list = git(dir, &["branch", "--format=%(refname:short)"])
        .map_err(|e| fail(format!("git couldn't list the branches in {dir}"), e))?;
    let current = git(dir, &["branch", "--show-current"]).unwrap_or_default();
    let mut deleted = Vec::new();
    for b in list.split('\n') {
        let b = b.trim();
        if b.is_empty() || b == "main" || b == current {
            continue;
        }
        git(dir, &["branch", "-D", b]).map_err(|e| fail(format!("git couldn't delete {b}"), e))?;
        deleted.push(b.to_string());
    }
    if deleted.is_empty() {
        return Ok("no branches to delete".into());
    }
    Ok(format!("deleted {}: {}", deleted.len(), deleted.join(", ")))
}

/// A remote's address in a browser: an ssh remote becomes https, and .git
/// goes.
pub fn web_url(remote: &str) -> String {
    let mut remote = remote.to_string();
    // ^[^@/]+@([^:/]+):(.+)$
    if let Some((user, rest)) = remote.split_once('@')
        && !user.is_empty()
        && !user.contains('/')
        && let Some((host, path)) = rest.split_once(':')
        && !host.is_empty()
        && !host.contains('/')
        && !path.is_empty()
    {
        remote = format!("https://{host}/{path}");
    }
    let mut remote = remote
        .strip_prefix("ssh://git@")
        .map(String::from)
        .unwrap_or(remote);
    if !remote.contains("://") {
        remote = format!("https://{remote}");
    }
    remote
        .strip_suffix(".git")
        .map(String::from)
        .unwrap_or(remote)
}

fn run_git_repo(ctx: &Ctx, _: &mut dyn Write, _: &[String]) -> Result<String, Cause> {
    let dir = &ctx.dir;
    if dir.is_empty() {
        return Err(no_tab_folder());
    }
    let remote = git(dir, &["config", "--get", "remote.origin.url"])
        .map_err(|e| fail(format!("{dir} has no origin remote"), e))?;
    let u = web_url(&remote);
    open_url(&u)?;
    Ok(format!("opened {u}"))
}
