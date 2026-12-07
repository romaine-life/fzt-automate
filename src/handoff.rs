//! A pick that starts a program runs it one of two ways (Go: handoff.go,
//! open.go, menusync.go; FZTA-24): where this fzt-automate is the tab's own
//! program the world restarts the tab as the program; typed in a shell, the
//! program runs here as the shell's. And what is handed past the fence to
//! the PC, and the menu's sync.

use std::path::Path;
use std::process::Command;
use std::sync::atomic::{AtomicBool, Ordering};

use at_language::{OutsideOpen, Program};

use crate::said::{Cause, FAILURE_LOG_NAME, fail, masked};
use crate::world::ask;

/// Runs `argv` in `dir` as this process's child on this terminal, with this
/// process's environment, and returns once it exits. Ctrl+C is the
/// program's to handle; this one waits for it.
pub fn run_in_shell(dir: &str, name: &str, argv: &[String]) -> Result<(), Cause> {
    let mut cmd = Command::new(&argv[0]);
    cmd.args(&argv[1..]);
    if !dir.is_empty() {
        cmd.current_dir(dir);
    }
    let _guard = crate::interrupt::Ignored::new();
    match cmd.status() {
        Ok(_) => Ok(()), // a program that failed reported its own failure
        Err(e) => Err(fail(format!("couldn't start {name}"), e)),
    }
}

/// Hands a link, file, folder or program (with its arguments, started in
/// `dir`) past the fence to the PC: the world opens it outside every job it
/// holds, so it outlives the menu and is no longer the world's.
pub fn open_outside(target: &str, args: &[String], dir: &str) -> Result<(), Cause> {
    let mut argv = vec![target.to_string()];
    argv.extend_from_slice(args);
    ask(|w| {
        w.outside_open(OutsideOpen {
            program: Some(Program {
                argv,
                working_directory: dir.into(),
                ..Default::default()
            }),
        })
    })
    .map_err(Cause::from)
}

/// Hands a URL (or any registered protocol, such as spotify:) to the PC.
pub fn open_url(target: &str) -> Result<(), Cause> {
    open_outside(&crate::palette::with_scheme(target), &[], "")
}

/// Brings the menu cache up to the tree fzt-frontend serves without a
/// reader ever seeing half a file: the sync writes into a folder of its own
/// beside the cache, and each file then replaces the cache's in one rename.
pub fn sync_menu(cfg_dir: &str) -> Result<(usize, i64), Cause> {
    let stage = make_stage(cfg_dir).map_err(Cause::from)?;
    let result = (|| {
        let (n, version) = crate::frontend::sync_menu(&stage.to_string_lossy())?;
        for name in ["menu-cache.yaml", ".menu-version"] {
            std::fs::rename(stage.join(name), Path::new(cfg_dir).join(name))
                .map_err(|e| fail("the synced menu couldn't replace the old one", e))?;
        }
        Ok((n, version))
    })();
    let _ = std::fs::remove_dir_all(&stage);
    result
}

fn make_stage(cfg_dir: &str) -> std::io::Result<std::path::PathBuf> {
    for i in 0..10000u32 {
        let p = Path::new(cfg_dir).join(format!(".sync-{}-{i}", std::process::id()));
        match std::fs::create_dir(&p) {
            Ok(()) => return Ok(p),
            Err(e) if e.kind() == std::io::ErrorKind::AlreadyExists => continue,
            Err(e) => return Err(e),
        }
    }
    Err(std::io::Error::other("no free name for the sync folder"))
}

static SYNCING: AtomicBool = AtomicBool::new(false);

/// The sync each menu open starts, so an edit shows by the next open; opens
/// that come while one runs start no second.
pub fn sync_on_open(cfg_dir: &str) {
    if SYNCING
        .compare_exchange(false, true, Ordering::SeqCst, Ordering::SeqCst)
        .is_err()
    {
        return;
    }
    let dir = cfg_dir.to_string();
    std::thread::spawn(move || {
        if let Err(e) = sync_menu(&dir) {
            let full = masked(&e.to_string(), 64 * 1024);
            logline::Logger::open_file(Path::new(&dir).join(FAILURE_LOG_NAME))
                .warn("menu sync on open failed", &[("error", &full)]);
        }
        SYNCING.store(false, Ordering::SeqCst);
    });
}
