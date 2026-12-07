//! The menu as fzt-automate opens it (Go: menu.go): from its arguments, in
//! the terminal it was started in, or on a screen the sessions role draws.

use std::io::{Read, Write};
use std::path::Path;
use std::sync::{Arc, Mutex};

use fzt::state::{CommandItem, Config, Item};
use fzt::terminal::{Live, Served};

use crate::folders::CommandFolders;
use crate::popup::{DoneMark, PopupMenu, run_popup};
use crate::said::{fail, log_failure};

pub const MENU_CACHE_FILE: &str = "menu-cache.yaml";

/// What is given the menu once it is open.
pub type Opened = Box<dyn FnOnce(&Live) + Send>;

/// How the menu was asked for.
#[derive(Clone, Debug, Default)]
pub struct MenuOptions {
    pub title: String,
    pub header: String,
    pub sync_only: bool,
    pub popup: bool,
    /// --run: the one-shot menu runs every pick itself.
    pub run_all: bool,
    pub version: bool,
    pub tab: String,
    pub client: String,
    pub open: String,
}

pub fn parse_menu_args(args: &[String]) -> MenuOptions {
    let mut o = MenuOptions {
        title: "What would you like to do?".into(),
        header: "Name\tDescription".into(),
        ..Default::default()
    };
    let mut i = 0;
    while i < args.len() {
        match args[i].as_str() {
            "--title" | "--header" | "--tab" | "--window" | "--client" | "--open" => {
                if i + 1 < args.len() {
                    let v = args[i + 1].clone();
                    match args[i].as_str() {
                        "--title" => o.title = v,
                        "--header" => o.header = v,
                        "--tab" | "--window" => o.tab = v,
                        "--client" => o.client = v,
                        _ => o.open = v,
                    }
                    i += 1;
                }
            }
            "--sync" => o.sync_only = true,
            "--popup" => o.popup = true,
            "--run" => o.run_all = true,
            "--version" => o.version = true,
            _ => {}
        }
        i += 1;
    }
    o
}

/// The exit status of a menu closed without a pick: 130 for the shell
/// wrapper, 0 for the --run tab (FT-20).
pub fn closed_code(o: &MenuOptions) -> i32 {
    if o.run_all { 0 } else { 130 }
}

/// Puts AT_SCRIPTS first on PATH.
pub fn add_scripts_to_path() {
    if let Ok(dir) = std::env::var("AT_SCRIPTS")
        && !dir.is_empty()
    {
        let sep = if cfg!(windows) { ";" } else { ":" };
        let path = std::env::var("PATH").unwrap_or_default();
        // SAFETY: set at the start of the menu, before any thread reads it.
        unsafe { std::env::set_var("PATH", format!("{dir}{sep}{path}")) };
    }
}

/// The menu's fzt configuration.
pub fn menu_config(o: &MenuOptions, cfg_dir: &str, folders: &Arc<CommandFolders>) -> Config {
    let c = |name: &str, description: &str, action: &str| CommandItem {
        name: name.into(),
        description: description.into(),
        action: action.into(),
        children: Vec::new(),
    };
    Config {
        border: true,
        tiered: true,
        depth_penalty: 5,
        header_lines: 1,
        nth: vec![1],
        accept_nth: vec![1],
        title: o.title.clone(),
        env_tags: vec!["terminal".into()],
        frontend_name: "automate".into(),
        frontend_version: crate::version(),
        provider: Some(fzt::provider::Provider(folders.clone())),
        config_dir: cfg_dir.into(),
        initial_menu_version: crate::read_menu_version(cfg_dir),
        frontend: Some(crate::frontend::frontend()),
        // No edit or save commands: the menu changes only through
        // fzt-frontend's API (HOMECFG-213).
        frontend_commands: vec![
            c("unload", "Clear local menu cache", "unload"),
            c("sync", "Sync menu from cloud", "sync"),
            c(
                "states",
                "Toggle state inspector banner (suppresses action execution)",
                "toggle-states",
            ),
        ],
        ..Default::default()
    }
}

/// Where a popup reads the palette's rows, writes a palette row's pick and
/// its errors, and draws.
pub struct MenuIo {
    pub stdin: Box<dyn Read + Send>,
    pub stdout: Box<dyn Write + Send>,
    pub stderr: Box<dyn Write + Send>,
    /// None is the terminal fzt-automate runs in.
    pub screen: Option<Served>,
    /// Given the menu once it is open.
    pub live: Option<Opened>,
    /// A menu in the resident, which keeps running after it.
    pub resident: bool,
}

/// The popup at over a tab (--popup), with the palette's rows on stdin.
pub fn popup_main(o: &MenuOptions, cfg_dir: &str, mut mio: MenuIo) -> i32 {
    let palette_rows = match crate::palette::read_palette_rows(&mut mio.stdin) {
        Ok(r) => r,
        Err(e) => {
            let err = fail("the menu couldn't read the palette's rows", e);
            let _ = writeln!(
                mio.stderr,
                "{}",
                log_failure(cfg_dir, "menu", "", err.as_ref())
            );
            return 1;
        }
    };
    let tab = crate::tabdir::tab_of(&o.tab, &o.client);
    let folders = Arc::new(CommandFolders::with_tab(tab.clone()));
    let cache_file = Path::new(cfg_dir)
        .join(MENU_CACHE_FILE)
        .to_string_lossy()
        .into_owned();
    let items = match crate::load_menu(&cache_file, &o.header, &palette_rows, &folders) {
        Ok(i) => i,
        Err(e) => {
            let _ = writeln!(
                mio.stderr,
                "{}",
                log_failure(cfg_dir, "menu", "", e.as_ref())
            );
            return 1;
        }
    };
    let mut cfg = menu_config(o, cfg_dir, &folders);
    cfg.start_folder = folders.open(&crate::start_folder(&o.open));
    let (cf, header, rows, dir) = (
        cache_file.clone(),
        o.header.clone(),
        palette_rows.clone(),
        cfg_dir.to_string(),
    );
    let load_folders = folders.clone();
    let done = (!o.client.is_empty()).then(|| DoneMark::new(&o.client));
    let out = std::mem::replace(&mut mio.stdout, Box::new(std::io::sink()));
    let m = Arc::new(PopupMenu {
        cfg_dir: cfg_dir.into(),
        load: Box::new(move || {
            let items = crate::load_menu(&cf, &header, &rows, &load_folders)?;
            Ok((items, crate::read_menu_version(&dir)))
        }),
        overruns: Mutex::default(),
        tab: o.tab.clone(),
        client: o.client.clone(),
        out: Mutex::new(out),
        tab_env: Some(tab),
        done: done.clone(),
    });
    let r = run_popup(m, items, cfg, mio.screen.take(), mio.live.take());
    if let Some(mark) = done {
        let sent = mark.close();
        if !mio.resident {
            let _ = sent.recv(); // this process ends with the menu
        }
    }
    if let Err(e) = r {
        let err = fail("the menu couldn't draw", e);
        let _ = writeln!(
            mio.stderr,
            "{}",
            log_failure(cfg_dir, "menu", "", err.as_ref())
        );
        return 1;
    }
    0
}

#[allow(dead_code)]
fn _items(_: Vec<Item>) {}
