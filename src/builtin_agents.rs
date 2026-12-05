//! OpenCode and Codex started in this tab (Go: builtin_opencode.go,
//! builtin_codex.go).

use std::io::Write;
use std::path::{Path, PathBuf};

use at_language::{Keep, Program};

use crate::builtin_workonapp::REPOS_ROOT;
use crate::builtins::{Builtin, Ctx, usage_error};
use crate::claude_app::respawn_here;
use crate::repo_picker::launch_folder;
use crate::said::{Cause, failf};
use crate::tools::which;

pub static LAUNCH_OPENCODE: Builtin = Builtin {
    usage: "[start-folder]",
    terminal: true,
    run: Some(run_launch_opencode),
    ..Builtin::new(
        "launch-opencode",
        "pick a repo from Forgejo (or a folder), then start OpenCode with the Anthropic API key in this tab",
    )
};

pub static LAUNCH_CODEX: Builtin = Builtin {
    usage: "[start-folder]",
    terminal: true,
    run: Some(run_launch_codex),
    ..Builtin::new(
        "launch-codex",
        "pick a repo from Forgejo (or a folder), then start Codex in this tab",
    )
};

pub static RESUME_CODEX: Builtin = Builtin {
    terminal: true,
    run: Some(run_resume_codex),
    ..Builtin::new(
        "resume-codex",
        "find and resume a past Codex session, across all folders",
    )
};

fn is_exe(p: &str) -> bool {
    Path::new(p)
        .extension()
        .is_some_and(|e| e.eq_ignore_ascii_case("exe"))
}

/// npm's Windows command is a .cmd shim: the package's executable is
/// started directly instead.
fn open_code_program() -> Result<String, Cause> {
    let program = which("opencode")
        .ok_or_else(|| failf("OpenCode isn't installed here (not on PATH); run sync-home"))?;
    if cfg!(windows) && !is_exe(&program) {
        let p = Path::new(&program)
            .parent()
            .unwrap_or(Path::new(""))
            .join("node_modules")
            .join("@opencode")
            .join("cli")
            .join("bin")
            .join("opencode.exe");
        if !std::fs::metadata(&p).is_ok_and(|m| !m.is_dir()) {
            return Err(failf(
                "OpenCode's npm executable is missing; run sync-home to repair @opencode/cli",
            ));
        }
        return Ok(p.to_string_lossy().into_owned());
    }
    Ok(program)
}

fn check_open_code_auth(file: &Path) -> Result<(), Cause> {
    let data = std::fs::read(file).map_err(|_| {
        failf("OpenCode's Anthropic API login can't be read; run sync-home to provision it")
    })?;
    // Never include the file contents or parser error: they may contain the key.
    let v: Option<serde_json::Value> = serde_json::from_slice(&data).ok();
    let a = v.as_ref().and_then(|v| v.get("anthropic"));
    let field = |k: &str| {
        a.and_then(|a| a.get(k))
            .and_then(|x| x.as_str())
            .unwrap_or("")
    };
    if v.is_none() || field("type") != "api" || field("key").trim().is_empty() {
        return Err(failf(
            "OpenCode has no Anthropic API key login; run sync-home to provision it",
        ));
    }
    Ok(())
}

fn home_dir() -> Result<String, Cause> {
    let var = if cfg!(windows) { "USERPROFILE" } else { "HOME" };
    match std::env::var(var) {
        Ok(h) if !h.is_empty() => Ok(h),
        _ => Err(format!("%{var}% is not defined").into()),
    }
}

fn run_launch_opencode(_: &Ctx, out: &mut dyn Write, args: &[String]) -> Result<String, Cause> {
    if args.len() > 1 {
        return Err(usage_error("launch-opencode"));
    }
    crate::world::caller_pane()?;
    let program = open_code_program()?;
    let home = home_dir()?;
    let data_home = match std::env::var("XDG_DATA_HOME") {
        Ok(d) if !d.is_empty() => PathBuf::from(d),
        _ => Path::new(&home).join(".local").join("share"),
    };
    check_open_code_auth(&data_home.join("opencode").join("auth.json"))?;
    let dir = launch_folder(out, "Claude in OpenCode (API key)", REPOS_ROOT, args)?;
    if dir.is_empty() {
        return Ok(String::new());
    }
    let _ = writeln!(
        out,
        "Starting Claude in OpenCode using the Anthropic API key…"
    );
    respawn_here(
        &dir,
        "OpenCode",
        Program {
            argv: vec![program],
            working_directory: dir.clone(),
            keep: Keep::Failed as i32,
            ..Default::default()
        },
    )?;
    Ok(String::new())
}

pub fn codex_program() -> Result<String, Cause> {
    let p = which("codex").ok_or_else(|| failf("Codex isn't installed here; run sync-home"))?;
    if !cfg!(windows) || is_exe(&p) {
        return Ok(p);
    }
    native_codex_program(Path::new(&p).parent().unwrap_or(Path::new("")))
}

/// The paths matching `pattern`'s parts, each `*` matching any run of
/// characters within one name (Go: filepath.Glob for these patterns).
fn glob(root: &Path, parts: &[&str]) -> Vec<PathBuf> {
    let Some((first, rest)) = parts.split_first() else {
        return vec![root.to_path_buf()];
    };
    let mut out = Vec::new();
    if first.contains('*') {
        let (pre, post) = first.split_once('*').unwrap();
        let Ok(entries) = std::fs::read_dir(root) else {
            return out;
        };
        let mut names: Vec<String> = entries
            .flatten()
            .map(|e| e.file_name().to_string_lossy().into_owned())
            .filter(|n| {
                n.len() >= pre.len() + post.len() && n.starts_with(pre) && n.ends_with(post)
            })
            .collect();
        names.sort();
        for n in names {
            out.extend(glob(&root.join(n), rest));
        }
    } else {
        let p = root.join(first);
        if std::fs::symlink_metadata(&p).is_ok() {
            out.extend(glob(&p, rest));
        }
    }
    out
}

fn native_codex_program(shims: &Path) -> Result<String, Cause> {
    let base = shims.join("node_modules").join("@openai").join("codex");
    for pattern in [
        &[
            "node_modules",
            "@openai",
            "codex-win32-*",
            "vendor",
            "*",
            "bin",
            "codex.exe",
        ][..],
        &["vendor", "*", "codex", "codex.exe"][..],
    ] {
        let matches = glob(&base, pattern);
        if matches.len() == 1 {
            return Ok(matches[0].to_string_lossy().into_owned());
        }
    }
    Err(failf(
        "Codex's native npm executable is missing; run sync-home",
    ))
}

fn run_launch_codex(ctx: &Ctx, out: &mut dyn Write, args: &[String]) -> Result<String, Cause> {
    if args.len() > 1 {
        return Err(usage_error("launch-codex"));
    }
    crate::world::caller_pane()?;
    let program = codex_program()?;
    let start = if ctx.dir.is_empty() {
        REPOS_ROOT
    } else {
        &ctx.dir
    };
    let dir = launch_folder(out, "Codex", start, args)?;
    if dir.is_empty() {
        return Ok(String::new());
    }
    start_codex(&program, &dir, &[])?;
    Ok(String::new())
}

fn run_resume_codex(ctx: &Ctx, _: &mut dyn Write, args: &[String]) -> Result<String, Cause> {
    if !args.is_empty() {
        return Err(usage_error("resume-codex"));
    }
    let program = codex_program()?;
    let dir = if ctx.dir.is_empty() {
        std::env::current_dir()
            .map_err(Cause::from)?
            .to_string_lossy()
            .into_owned()
    } else {
        ctx.dir.clone()
    };
    // Codex's own picker includes named sessions, previews and all projects.
    start_codex(&program, &dir, &["resume", "--all"])?;
    Ok(String::new())
}

/// The shared Codex daemon keeps the environment of its first terminal, so
/// this runtime stays in its pane (--no-daemon).
pub fn start_codex(program: &str, dir: &str, args: &[&str]) -> Result<(), Cause> {
    let mut argv = vec![program.to_string(), "--no-daemon".into()];
    argv.extend(args.iter().map(|a| a.to_string()));
    respawn_here(
        dir,
        "Codex",
        Program {
            argv,
            working_directory: dir.into(),
            keep: Keep::Failed as i32,
            ..Default::default()
        },
    )
}
