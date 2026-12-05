//! The desktop's built-ins (Go: builtin_desktop.go): open windows, Start-menu
//! programs, and switching to or starting a program.

use std::collections::HashMap;
use std::io::Write;

use crate::args::join_args;
use crate::builtins::{Builtin, Ctx, FolderRow, usage_error};
use crate::desktop::{
    DesktopWindow, StartApp, WindowHandle, app_id_path, file_description, final_path, focus_window,
    list_windows, open_app, start_apps, start_program, window_exists,
};
use crate::said::{Cause, detail, fail, failf};

pub static WINDOWS: Builtin = Builtin {
    rows: Some(window_rows),
    searched: true,
    ..Builtin::new(
        "windows",
        "folder: every open window, on every virtual desktop, most recent first, named by its program",
    )
};

pub static FOCUS: Builtin = Builtin {
    usage: "<window>",
    run: Some(run_focus),
    ..Builtin::new("focus", "switch to a window the windows folder listed")
};

pub static PROGRAMS: Builtin = Builtin {
    rows: Some(program_rows),
    ..Builtin::new(
        "programs",
        "folder: every program in Windows' installed-apps list",
    )
};

pub static INSTALLED_APP: Builtin = Builtin {
    usage: "<name> <appid>",
    run: Some(run_installed_app),
    ..Builtin::new(
        "installed-app",
        "switch to an app from Windows' installed-apps list, or open it (the programs folder's rows)",
    )
};

pub static LAUNCH: Builtin = Builtin {
    usage: "<name> <program> [arguments...]",
    run: Some(run_launch),
    ..Builtin::new(
        "launch",
        "switch to a program's window, or start it: a tool:, a path or a link",
    )
};

/// Numbers repeats ("Notepad (2)"): fzt returns the picked name, so two rows
/// can't share one.
fn unique_names() -> impl FnMut(&str) -> String {
    let mut seen: HashMap<String, usize> = HashMap::new();
    move |name: &str| {
        let name = name.replace('\t', " ");
        let n = seen.entry(name.clone()).or_insert(0);
        *n += 1;
        if *n > 1 {
            format!("{name} ({n})")
        } else {
            name
        }
    }
}

fn window_rows(_: &Ctx, _: &[String]) -> Result<Vec<FolderRow>, Cause> {
    Ok(window_rows_of(&list_windows()?))
}

/// Each window named by its program's short name, with its title beside it;
/// a window whose program can't be read is named by its title.
pub fn window_rows_of(ws: &[DesktopWindow]) -> Vec<FolderRow> {
    let mut unique = unique_names();
    ws.iter()
        .map(|w| {
            let (mut name, mut description) =
                (short_program_name(&w.process_path), w.title.clone());
            if name.is_empty() {
                name = w.title.clone();
                description = format!("pid {}", w.pid);
            }
            FolderRow::new(
                unique(&name),
                description,
                join_args(&["focus", &window_id(w.handle)]),
            )
        })
        .collect()
}

/// A program's file name, lowercased, without its extension or a trailing
/// 64 or 32 after a letter: chrome, obs, windowsterminal.
pub fn short_program_name(path: &str) -> String {
    if path.is_empty() {
        return String::new();
    }
    let base = gopath::base(path);
    let ext = gopath::ext(path);
    let base = base[..base.len() - ext.len()].to_string();
    // (?i)([a-z])[-_]?x?(?:64|32)$, replaced by the letter: the leftmost
    // match starts at the letter, so the longest run between it and the
    // digits is tried first.
    let lower = base.to_lowercase();
    if let Some(head) = lower
        .strip_suffix("64")
        .or_else(|| lower.strip_suffix("32"))
    {
        for between in ["-x", "_x", "x", "-", "_", ""] {
            if let Some(rest) = head.strip_suffix(between)
                && rest.chars().last().is_some_and(|c| c.is_ascii_alphabetic())
            {
                return rest.to_string();
            }
        }
    }
    base.to_lowercase()
}

fn run_focus(_: &Ctx, _: &mut dyn Write, args: &[String]) -> Result<String, Cause> {
    if args.len() != 1 {
        return Err(usage_error("focus"));
    }
    let h = parse_window_id(&args[0])?;
    if !window_exists(h) {
        return Err(failf("that window has closed since the list was made"));
    }
    if !focus_window(h) {
        return Err(failf("Windows refused to switch to that window"));
    }
    Ok(String::new())
}

/// Web links, uninstallers, and the help files and documents some
/// installers add to the Start menu are not programs.
pub fn is_program(a: &StartApp) -> bool {
    let id = &a.app_id;
    let lower = id.to_lowercase();
    if lower.starts_with("http://") || lower.starts_with("https://") {
        return false;
    }
    if id.contains('\\') && !lower.ends_with(".exe") {
        return false;
    }
    if a.name.to_lowercase().starts_with("uninstall") {
        return false;
    }
    // \\unins[^\\]*\.exe$
    if let Some(i) = lower.rfind('\\')
        && lower[i + 1..].starts_with("unins")
        && lower.ends_with(".exe")
    {
        return false;
    }
    true
}

fn program_rows(_: &Ctx, _: &[String]) -> Result<Vec<FolderRow>, Cause> {
    let mut unique = unique_names();
    Ok(start_apps()?
        .iter()
        .filter(|a| is_program(a))
        .map(|a| {
            FolderRow::new(
                unique(&a.name),
                "",
                join_args(&["installed-app", &a.name, &a.app_id]),
            )
        })
        .collect())
}

/// Switches to the program's newest window, or starts it with its arguments
/// and returns at once.
fn run_launch(_: &Ctx, _: &mut dyn Write, args: &[String]) -> Result<String, Cause> {
    if args.len() < 2 {
        return Err(usage_error("launch"));
    }
    let (name, program) = (&args[0], &args[1]);
    let ws = list_windows()?;
    if let Some(w) = window_for(
        &ws,
        name,
        &[program.clone(), final_path(program)],
        &file_description,
    ) {
        if !focus_window(w.handle) {
            return Err(failf(format!(
                "{name} is open, but Windows refused to switch to it"
            )));
        }
        return Ok(String::new());
    }
    start_program(program, &args[2..]).map_err(|e| fail(format!("{name} didn't start"), e))?;
    Ok(format!("started {name}"))
}

/// The newest window of a program: one its own process shows, else one
/// titled `name`, or whose program describes itself as `name`.
pub fn window_for<'a>(
    ws: &'a [DesktopWindow],
    name: &str,
    paths: &[String],
    describe: &dyn Fn(&str) -> String,
) -> Option<&'a DesktopWindow> {
    for p in paths {
        if !gopath::is_abs(p) {
            continue;
        }
        if let Some(w) = ws.iter().find(|w| w.process_path.eq_ignore_ascii_case(p)) {
            return Some(w);
        }
    }
    ws.iter().find(|w| {
        w.title == name || (!w.process_path.is_empty() && describe(&w.process_path) == name)
    })
}

/// Switches to an app from Windows' installed-apps list, or opens it.
fn run_installed_app(_: &Ctx, _: &mut dyn Write, args: &[String]) -> Result<String, Cause> {
    if args.len() != 2 {
        return Err(usage_error("installed-app"));
    }
    let (name, app_id) = (&args[0], &args[1]);
    let ws = list_windows()?;
    let mut w = ws.iter().find(|w| &w.app_id == app_id);
    let exe = app_id_path(app_id);
    if w.is_none() && !exe.is_empty() {
        w = ws
            .iter()
            .find(|w| w.process_path.eq_ignore_ascii_case(&exe));
    }
    if w.is_none() {
        w = ws.iter().find(|w| {
            &w.title == name
                || (!w.process_path.is_empty() && &file_description(&w.process_path) == name)
        });
    }
    let Some(w) = w else {
        open_app(app_id).map_err(|e| fail(format!("{name} didn't open"), e))?;
        return Ok(format!("opened {name}"));
    };
    if !focus_window(w.handle) {
        return Err(failf(format!(
            "{name} is open, but Windows refused to switch to it"
        )));
    }
    Ok(String::new())
}

/// Go's strconv.ParseUint(s, 0, 64): decimal, or 0x, 0o, 0b, or a leading
/// 0 for octal, with underscores between digits.
fn parse_uint0(s: &str) -> Option<u64> {
    let (digits, radix) = if let Some(r) = s.strip_prefix("0x").or_else(|| s.strip_prefix("0X")) {
        (r, 16)
    } else if let Some(r) = s.strip_prefix("0o").or_else(|| s.strip_prefix("0O")) {
        (r, 8)
    } else if let Some(r) = s.strip_prefix("0b").or_else(|| s.strip_prefix("0B")) {
        (r, 2)
    } else if s.len() > 1 && s.starts_with('0') {
        (&s[1..], 8)
    } else {
        (s, 10)
    };
    if digits.is_empty()
        || digits.starts_with('_')
        || digits.ends_with('_')
        || digits.contains("__")
    {
        return None;
    }
    u64::from_str_radix(&digits.replace('_', ""), radix).ok()
}

pub fn parse_window_id(s: &str) -> Result<WindowHandle, Cause> {
    match parse_uint0(s) {
        Some(n) if n != 0 => Ok(n as WindowHandle),
        _ => Err(fail(
            "that row doesn't name a window",
            detail(format!(
                "{} is not a window handle",
                gostrings::strconv::quote(s)
            )),
        )),
    }
}

pub fn window_id(h: WindowHandle) -> String {
    (h as u64).to_string()
}
