//! fzt-automate: the at menu, and the world's menu service, in Rust on the
//! Rust fzt (ATT-139; Go: app/fzt-automate). It loads its menu cache from a
//! config folder, presents the tree picker, and runs or prints the pick.
//!
//! ```text
//! fzt-automate
//! fzt-automate --title "What would you like to do?"
//! fzt-automate --sync    # pull the menu into the cache, without the picker
//! fzt-automate --run     # the menu as a tab's program (Ctrl+T Ctrl+A)
//! fzt-automate --popup --tab @3 --client /dev/pty0 [--open tmux] < rows
//! fzt-automate --serve   # stays running for the sessions role, which draws the menus it asks for
//! fzt-automate <built-in> [arguments]
//! ```
//!
//! In the world it is ordos's fzt-automate role: [`run`] for
//! `ordos fzt-automate ...`, [`run_as`] for a built-in reached by its own
//! name (`ordos lights off`).

pub mod args;
pub mod builtin_agents;
pub mod builtin_claude_resume;
pub mod builtin_claude_search;
pub mod builtin_desktop;
pub mod builtin_misc;
pub mod builtin_net;
pub mod builtin_workonapp;
pub mod builtin_workspace;
pub mod builtins;
pub mod claude_app;
pub mod desktop;
pub mod entry;
pub mod folders;
pub mod frontend;
pub mod handoff;
pub mod interrupt;
pub mod menu;
pub mod palette;
pub mod popup;
pub mod repo_picker;
pub mod roles;
pub mod run;
pub mod said;
pub mod serve;
pub mod stdio;
pub mod system;
pub mod tabdir;
pub mod tools;
pub mod world;

use std::ffi::OsString;
use std::path::Path;
use std::sync::{Arc, Mutex};

use builtins::Builtin;

pub use entry::{load_menu, read_menu_version, start_folder};

/// Every built-in.
pub fn builtin_list() -> Vec<&'static Builtin> {
    let mut v: Vec<&'static Builtin> = vec![
        &builtin_misc::RESTART_FZT_PICKER,
        &builtin_misc::SHOW,
        &builtin_misc::EXPLORE,
        &builtin_misc::LAUNCH_CLAUDE,
        &builtin_misc::OLLAMA_RUNNING,
        &builtin_misc::REBOOT,
        &builtin_misc::FNLOCK,
        &builtin_misc::GITPRUNE,
        &builtin_misc::GITREPO,
        &builtin_net::HUBITAT_DEVICE,
        &builtin_agents::LAUNCH_OPENCODE,
        &builtin_agents::LAUNCH_CODEX,
        &builtin_agents::RESUME_CODEX,
        &builtin_workonapp::WORK_ON_APP,
        &builtin_workspace::WORKSPACES,
        &builtin_workspace::WS_PROFILES,
        &builtin_workspace::WS_ENTRIES,
        &builtin_workspace::WORKSPACE,
        &builtin_desktop::WINDOWS,
        &builtin_desktop::FOCUS,
        &builtin_desktop::PROGRAMS,
        &builtin_desktop::INSTALLED_APP,
        &builtin_desktop::LAUNCH,
        &builtin_claude_search::CLAUDE_SEARCH,
        &builtin_claude_resume::RESUME_CLAUDE,
    ];
    // The lights are the home's, so only the PCs offer them.
    if cfg!(windows) {
        v.push(&builtin_net::LIGHTS);
    }
    v
}

/// fzt-automate's role in ordos.
pub const ROLE: &str = "fzt-automate";

/// The folder holding the menu cache and state: $FZT_CONFIG_DIR, else
/// %USERPROFILE%\.fzt-automate on Windows (Windows Terminal virtualizes
/// LOCALAPPDATA), else $XDG_CONFIG_HOME/fzt-automate or ~/.config/fzt-automate.
pub fn config_dir() -> String {
    let env = |k: &str| std::env::var(k).unwrap_or_default();
    if !env("FZT_CONFIG_DIR").is_empty() {
        return env("FZT_CONFIG_DIR");
    }
    if cfg!(windows) {
        return gopath::join(&[&env("USERPROFILE"), ".fzt-automate"]);
    }
    if !env("XDG_CONFIG_HOME").is_empty() {
        return gopath::join(&[&env("XDG_CONFIG_HOME"), "fzt-automate"]);
    }
    gopath::join(&[&env("HOME"), ".config", "fzt-automate"])
}

/// fzt-automate's release: buildinfo's tag, "dev" for a local build.
pub fn version() -> String {
    match buildinfo::tag() {
        "" => "dev".into(),
        t => t.into(),
    }
}

static SELF: Mutex<Option<Vec<String>>> = Mutex::new(None);

/// How this process starts fzt-automate again (a takeover's built-in): its
/// own executable, or, as ordos's role, this build's ordos.exe with the role.
pub fn self_argv() -> Vec<String> {
    SELF.lock()
        .unwrap()
        .clone()
        .unwrap_or_else(|| vec![run::self_program()])
}

/// Makes [`self_argv`] this build's ordos.exe with fzt-automate's role.
fn as_role() -> bool {
    match roles::role_argv(ROLE) {
        Ok(argv) => {
            *SELF.lock().unwrap() = Some(argv);
            true
        }
        Err(e) => {
            let err = said::fail(
                "fzt-automate can't find this build's ordos to start itself by",
                e,
            );
            eprintln!("{}", said::log_failure("", ROLE, "", err.as_ref()));
            false
        }
    }
}

fn strings(args: Vec<OsString>) -> Vec<String> {
    args.into_iter()
        .map(|a| a.to_string_lossy().into_owned())
        .collect()
}

/// `ordos fzt-automate ...`: `args` follow the role's name.
pub fn run(args: Vec<OsString>) -> i32 {
    if !as_role() {
        return 1;
    }
    entry::run(&strings(args))
}

/// One of fzt-automate's built-ins started by its own name (`ordos lights
/// off`, or a link named for it): `args` follow that name.
pub fn run_as(name: &str, args: Vec<OsString>) -> i32 {
    if !as_role() {
        return 1;
    }
    match builtins::bare(&tabdir::command_name(name)) {
        Some(b) => builtins::run_subcommand(b, &strings(args)),
        None => {
            eprintln!("fzt-automate: {name} is not one of its commands");
            2
        }
    }
}

/// fzt-automate as its own program, for the repo's tests and `cargo run`:
/// `argv` is the whole command line, its first the name it was started by,
/// which may be a built-in's.
pub fn main_argv(argv: Vec<OsString>) -> i32 {
    let mut argv = strings(argv);
    if !argv.is_empty() {
        if let Some(b) = builtins::bare(&tabdir::command_name(&argv[0])) {
            return builtins::run_subcommand(b, &argv[1..]);
        }
        argv.remove(0);
    }
    entry::run(&argv)
}

/// Go's %q of a list of strings: `["a" "b"]`.
pub fn go_quote_list(args: &[String]) -> String {
    let q: Vec<String> = args.iter().map(gostrings::strconv::quote).collect();
    format!("[{}]", q.join(" "))
}

/// The commands file a folder lists, for a test's eyes only.
#[doc(hidden)]
pub fn _unused(_: &Path, _: Arc<()>) {}
