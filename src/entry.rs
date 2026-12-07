//! fzt-automate's command line (Go: entry.go and typed_folder.go): the menu
//! in a terminal, its sync, the popup, the resident, and a built-in by name.

use std::collections::HashMap;
use std::io::{BufRead, IsTerminal, Write};
use std::path::Path;
use std::sync::Arc;

use at_language::{Batch, OptionScope, OptionSet, PaneRespawn, Program, Request, TabNew, request};
use fzt::state::{Config, Item};
use fzt::terminal::Pick;

use crate::builtins::{builtin_list, builtins, run_subcommand};
use crate::folders::CommandFolders;
use crate::menu::{
    MENU_CACHE_FILE, MenuIo, add_scripts_to_path, closed_code, menu_config, parse_menu_args,
    popup_main,
};
use crate::palette::graft_palette;
use crate::popup::{app_request, classify, item_name, open_system_session, takeover_program};
use crate::run::{Step, StepKind, program_command, resolve, script_command};
use crate::said::{Cause, fail, log_failure, on_screen};
use crate::serve::{SERVE_ARG, serve_main};
use crate::world::{ask, caller_client, caller_pane, pane_target, text_value};

pub fn run(args: &[String]) -> i32 {
    if let Some(first) = args.first() {
        if first == SERVE_ARG {
            return serve_main();
        }
        if let Some(b) = builtins().get(first.as_str()) {
            return run_subcommand(b, &args[1..]);
        }
        if first == "--help" || first == "-h" {
            print!(
                "fzt-automate: the at menu. Its built-in commands:\n\n{}",
                builtin_list()
            );
            return 0;
        }
    }
    let o = parse_menu_args(args);
    if o.version {
        println!("{}", crate::version());
        return 0;
    }
    let cfg_dir = crate::config_dir();
    if let Err(e) = std::fs::create_dir_all(&cfg_dir) {
        let err = fail(format!("the at menu couldn't make its folder {cfg_dir}"), e);
        eprintln!("{}", on_screen(err.as_ref()));
        return 1;
    }
    if o.sync_only {
        return match crate::handoff::sync_menu(&cfg_dir) {
            Err(e) => {
                let err = fail("the menu didn't sync", e);
                eprintln!("{}", log_failure(&cfg_dir, "menu sync", "", err.as_ref()));
                1
            }
            Ok((n, _)) => {
                println!("synced the menu: {n} entries");
                0
            }
        };
    }
    if o.popup || o.run_all {
        add_scripts_to_path();
    }
    if o.popup {
        return popup_main(
            &o,
            &cfg_dir,
            MenuIo {
                stdin: Box::new(std::io::stdin()),
                stdout: Box::new(std::io::stdout()),
                stderr: Box::new(std::io::stderr()),
                screen: None,
                live: None,
                resident: false,
            },
        );
    }
    let folders = Arc::new(CommandFolders::default());
    let cache = Path::new(&cfg_dir)
        .join(MENU_CACHE_FILE)
        .to_string_lossy()
        .into_owned();
    let items = match load_menu(&cache, &o.header, &[], &folders) {
        Ok(i) => i,
        Err(e) => {
            eprintln!("{}", log_failure(&cfg_dir, "menu", "", e.as_ref()));
            return 1;
        }
    };
    let cfg = menu_config(&o, &cfg_dir, &folders);
    let pick = match fzt::terminal::run(items, cfg, fzt::host::ENGINE_VERSION) {
        Ok(p) => p,
        Err(e) => {
            let err = fail("the menu couldn't draw in this terminal", e);
            eprintln!("{}", log_failure(&cfg_dir, "menu", "", err.as_ref()));
            return 1;
        }
    };
    match (pick.kind.as_str(), pick.output.as_str()) {
        ("cancel", _) => return closed_code(&o),
        ("command", "unloaded") => {
            eprintln!("menu cache cleared");
            pause_if_interactive();
            return closed_code(&o);
        }
        ("command", "synced") => {
            eprintln!("synced — reopen to see menu");
            pause_if_interactive();
            return closed_code(&o);
        }
        _ => {}
    }
    let line = pick_line(&pick);
    let is_url = pick
        .item
        .as_ref()
        .and_then(|i| i.action.as_ref())
        .is_some_and(|a| a.kind == "url");
    if o.run_all && is_url {
        return match crate::handoff::open_url(&line) {
            Ok(()) => 0,
            Err(e) => {
                let name = pick.item.as_ref().map(item_name).unwrap_or_default();
                let err = fail(format!("{name} didn't open"), e);
                eprintln!("{}", log_failure(&cfg_dir, &line, "", err.as_ref()));
                1
            }
        };
    }
    if !is_url
        && !line.is_empty()
        && let Some(code) = run_here(&line, o.run_all)
    {
        return code;
    }
    println!("{line}");
    0
}

/// Waits for Enter when standard error is a terminal, so a message stays
/// readable when the shell wrapper closes the window (Go: tui.PauseIfInteractive).
pub fn pause_if_interactive() {
    if !std::io::stderr().is_terminal() {
        return;
    }
    eprint!("\nPress Enter to continue...");
    let mut line = String::new();
    let _ = std::io::stdin().lock().read_line(&mut line);
}

/// Runs a one-shot pick in this terminal when it is a built-in or a program,
/// and an at command not yet moved off PowerShell too when `scripts` is set
/// (--run); otherwise None and it is printed for the at wrapper.
pub fn run_here(line: &str, scripts: bool) -> Option<i32> {
    let s = match resolve(line) {
        Ok(s) => s,
        Err(e) => {
            let err = fail("it can't run", e);
            eprintln!("{}", log_failure("", line, "", err.as_ref()));
            return Some(1);
        }
    };
    if !s.app.is_empty()
        && let Ok(client) = caller_client()
    {
        return Some(open_app_here(line, &client, &s));
    }
    if scripts && let Ok((pane, true)) = caller_pane() {
        return Some(become_pick(line, pane, &s));
    }
    let mut cmd = match s.kind {
        StepKind::Builtin => return Some(run_subcommand(s.b.unwrap(), &s.args)),
        StepKind::Script => {
            if !scripts {
                return None;
            }
            let mut c = script_command(&s.line);
            c.env("AT_PICK", "1");
            c
        }
        StepKind::Program => match program_command(&s.args) {
            Ok(c) => c,
            Err(e) => {
                eprintln!("{}", log_failure("", line, "", e.as_ref()));
                return Some(1);
            }
        },
    };
    let dir = cmd
        .get_current_dir()
        .map(|d| d.to_string_lossy().into_owned())
        .unwrap_or_default();
    let _guard = crate::interrupt::Ignored::new(); // Ctrl+C is the pick's to handle
    match cmd.status() {
        Ok(st) if st.success() => Some(0),
        Ok(st) => {
            // It printed its own failure on this terminal; the log keeps the exit.
            let err = fail(
                format!("{} failed", s.label()),
                crate::said::detail(crate::folders::exit_text(&st)),
            );
            log_failure("", line, &dir, err.as_ref());
            Some(st.code().unwrap_or(1))
        }
        Err(e) => {
            let err = fail(format!("{} didn't start", s.label()), e);
            eprintln!("{}", log_failure("", line, &dir, err.as_ref()));
            Some(1)
        }
    }
}

/// Brings a system app's tab to `client`, the terminal this runs in.
fn open_app_here(line: &str, client: &str, s: &Step) -> i32 {
    let failed = |e: Cause| {
        eprintln!("{}", log_failure("", line, "", e.as_ref()));
        1
    };
    if let Err(e) = open_system_session() {
        return failed(e);
    }
    let req: TabNew = app_request(client, s);
    match ask(|w| w.tab_new(req)) {
        Ok(_) => 0,
        Err(e) => failed(fail(format!("the world couldn't open {}", s.app), e)),
    }
}

/// Has the world restart the --run tab's pane as the pick.
fn become_pick(line: &str, pane: u32, s: &Step) -> i32 {
    let dir = std::env::current_dir()
        .map(|d| d.to_string_lossy().into_owned())
        .unwrap_or_default();
    let failed = |e: Cause| {
        eprintln!("{}", log_failure("", line, &dir, e.as_ref()));
        1
    };
    if s.kind == StepKind::Program
        && let Err(e) = program_command(&s.args)
    {
        return failed(e);
    }
    let answers = match ask(|w| w.batch(respawn_pick_request(pane, &dir, s))) {
        Ok(a) => a,
        Err(e) => {
            return failed(fail(
                format!("the world couldn't start {} in this tab", s.label()),
                e,
            ));
        }
    };
    // A request the world refuses is answered in its place in the batch.
    for a in answers.answers {
        if let Some(at_language::answer::Answer::Error(e)) = a.answer {
            let err = crate::said::detail(format!("{}: {}", e.kind, e.message));
            return failed(fail(
                format!("the world couldn't start {} in this tab", s.label()),
                err,
            ));
        }
    }
    0
}

/// Restarts `pane` as the pick in `dir`, in one run of the sessions role's
/// queue.
pub fn respawn_pick_request(pane: u32, dir: &str, s: &Step) -> Batch {
    let mut reqs = Vec::new();
    let mut program = Program {
        argv: takeover_program(s),
        working_directory: dir.into(),
        ..Default::default()
    };
    if s.kind == StepKind::Script {
        // Its failure keeps the pane, with what it printed (takeover_program).
        program.keep = at_language::Keep::Failed as i32;
        reqs.push(Request {
            request: Some(request::Request::OptionSet(OptionSet {
                scope: OptionScope::Pane as i32,
                target: Some(pane_target(pane)),
                name: "@session-set-shell".into(),
                value: Some(text_value("1")),
                ..Default::default()
            })),
        });
        program.environment = HashMap::from([("AT_PICK".to_string(), "1".to_string())])
            .into_iter()
            .collect();
    }
    reqs.push(Request {
        request: Some(request::Request::PaneRespawn(PaneRespawn {
            target: Some(pane_target(pane)),
            kill: true,
            program: Some(program),
        })),
    });
    Batch { requests: reqs }
}

/// The line the at wrapper runs for a pick: the picked item's action, else
/// what the picker printed for it.
pub fn pick_line(pick: &Pick) -> String {
    if let Some(item) = &pick.item {
        if pick.kind == "input" && !item.input.is_empty() {
            return classify(item, &pick.text, true).1;
        }
        if pick.kind == "select"
            && let Some(a) = &item.action
        {
            return a.target.clone();
        }
    }
    pick.output.clone()
}

/// The menu cache (none yet is an empty menu), the palette rows grafted in,
/// the command-folder provider pointed at it, and the header in front.
pub fn load_menu(
    cache_file: &str,
    header: &str,
    palette_rows: &[String],
    folders: &CommandFolders,
) -> Result<Vec<Item>, Cause> {
    let mut items = Vec::new();
    if std::fs::metadata(cache_file).is_ok() {
        let text = std::fs::read_to_string(cache_file)
            .map_err(|e| fail("the saved menu can't be read; :sync fetches it again", e))?;
        items = fzt::yaml::load_yaml_from_str(&text)
            .map_err(|e| fail("the saved menu can't be read; :sync fetches it again", e))?;
    }
    let mut items = graft_palette(items, palette_rows);
    folders.reset(&mut items);
    if !header.is_empty() {
        items.insert(
            0,
            Item {
                fields: header.split('\t').map(String::from).collect(),
                depth: -1,
                ..Default::default()
            },
        );
    }
    Ok(items)
}

/// The menu version saved by the last sync.
pub fn read_menu_version(cfg_dir: &str) -> i64 {
    std::fs::read_to_string(Path::new(cfg_dir).join(".menu-version"))
        .ok()
        .and_then(|t| crate::builtin_net::atoi(t.trim()))
        .unwrap_or(0)
}

/// Where --open opens the popup: a folder path, names separated by "/".
pub fn start_folder(open: &str) -> Vec<String> {
    if open.is_empty() {
        return Vec::new();
    }
    open.split('/').map(String::from).collect()
}

/// A folder built-in typed at a prompt: its folder, as the menu shows it,
/// and the row picked run as the menu would.
pub fn run_folder(command: &str) -> i32 {
    let p = Arc::new(CommandFolders::with_commands(HashMap::from([(
        String::new(),
        command.to_string(),
    )])));
    let mut items = fzt::provider::TreeProvider::load_children(p.as_ref(), "");
    for i in &mut items {
        i.parent_idx = -1;
    }
    if items.is_empty() {
        eprintln!("{command}: nothing to list");
        return 1;
    }
    let cfg = Config {
        border: true,
        hide_palette: true,
        title: command.into(),
        provider: Some(fzt::provider::Provider(p)),
        ..Default::default()
    };
    let pick = match fzt::terminal::run(items, cfg, fzt::host::ENGINE_VERSION) {
        Ok(p) => p,
        Err(e) => {
            let err = fail(
                format!("{command}: the picker couldn't draw in this terminal"),
                e,
            );
            eprintln!("{}", log_failure("", command, "", err.as_ref()));
            return 1;
        }
    };
    let Some(a) = pick
        .item
        .as_ref()
        .and_then(|i| i.action.as_ref())
        .filter(|_| pick.kind == "select")
    else {
        return 130;
    };
    run_here(&a.target, true).unwrap_or(0)
}

#[allow(dead_code)]
fn _w(_: &mut dyn Write) {}
