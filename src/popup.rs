//! The popup at (--popup): the menu as a popup over the tab you're on,
//! opened by the sessions role's palette open (Go: popup.go; SHELL-247). It
//! stays open until you close it. A quick pick runs in the background with
//! its result in the panel above the search box; a takeover opens as a new
//! tab right after yours, and the popup closes once the sessions role has
//! switched to it; a row from the palette folder goes back to the sessions
//! role, which runs it on your tab once the popup has closed.

use std::collections::{BTreeMap, HashMap};
use std::io::{Read, Write};
use std::path::Path;
use std::process::{Child, Stdio};
use std::sync::mpsc;
use std::sync::{Arc, Mutex};

use at_language::{
    ClientId, Keep, OptionScope, OptionSet, Program, SessionSystem, TabNew, Target, target,
};
use fzt::state::{Config, Item, PANEL_FAILED, PANEL_OK, PANEL_RUNNING, State};
use fzt::terminal::{Live, Pick, Served};

use crate::builtins::Ctx;
use crate::folders::exit_text;
use crate::palette::{PALETTE_ACTION, palette_pick};
use crate::run::{Step, StepKind, powershell, program_command, resolve, script_command};
use crate::said::{Cause, detail, fail, failf, log_failure, on_screen, said_or, told};
use crate::world::{ask, parse_tab};

/// What a pick is before its action is resolved.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum PickKind {
    None,
    Url,
    Command,
}

/// The URL or the action line a pick runs; `text` is what was typed for an
/// entry that declares an input, added as one argument.
pub fn classify(item: &Item, text: &str, has_input: bool) -> (PickKind, String) {
    if let Some(a) = &item.action
        && a.kind == "url"
    {
        return (PickKind::Url, a.target.clone());
    }
    let mut line = String::new();
    if let Some(a) = item.action.as_ref().filter(|a| !a.target.is_empty()) {
        line = a.target.clone();
    } else if item.action.is_none() && !item.has_children && !item.fields.is_empty() {
        // A leaf with no action or url runs by its name.
        line = item.fields[0].clone();
    }
    if line.is_empty() || line.starts_with(crate::folders::FOLDER_PREFIX) {
        return (PickKind::None, String::new());
    }
    if has_input {
        line = format!("{line} '{}'", text.replace('\'', "''"));
    }
    (PickKind::Command, line)
}

/// Whether a resolved pick opens as its own tab.
pub fn is_takeover(s: &Step, item: &Item) -> bool {
    if !s.app.is_empty() {
        return true;
    }
    if s.kind == StepKind::Builtin {
        return s.b.is_some_and(|b| b.terminal);
    }
    !item.quick
}

pub fn item_name(item: &Item) -> String {
    item.fields
        .first()
        .cloned()
        .unwrap_or_else(|| "command".into())
}

pub const OVERRUNS_FILE: &str = "overruns.json";
pub const LAST_OUTPUT_FILE: &str = "last-output.txt";

/// How the popup reads its menu: the items and their version.
pub type Load = Box<dyn Fn() -> Result<(Vec<Item>, i64), Cause> + Send + Sync>;

/// The state the popup keeps between picks.
pub struct PopupMenu {
    pub cfg_dir: String,
    pub load: Load,
    pub overruns: Mutex<HashMap<String, bool>>,
    pub tab: String,
    pub client: String,
    /// Where a palette row's pick goes back to palette open.
    pub out: Mutex<Box<dyn Write + Send>>,
    pub tab_env: Option<crate::tabdir::TabOf>,
    pub done: Option<Arc<DoneMark>>,
}

/// Runs the popup on `screen`, or the terminal when None; `opened` is given
/// the menu once it is open.
pub fn run_popup(
    m: Arc<PopupMenu>,
    items: Vec<Item>,
    mut cfg: Config,
    screen: Option<Served>,
    opened: Option<crate::menu::Opened>,
) -> std::io::Result<()> {
    if let Ok(data) = std::fs::read(Path::new(&m.cfg_dir).join(OVERRUNS_FILE))
        && let Ok(o) = serde_json::from_slice::<HashMap<String, bool>>(&data)
    {
        *m.overruns.lock().unwrap() = o;
    }
    cfg.show_panel = true;
    let setup_m = m.clone();
    let setup = move |live: &Live| {
        let mm = setup_m.clone();
        live.on_input(Some(Box::new(move || mm.mark_done(false))));
        let overruns = setup_m.overruns.lock().unwrap().clone();
        live.update(move |s: &mut State| s.overruns = overruns);
        if let Some(f) = opened {
            f(live);
        }
    };
    let pick_m = m.clone();
    let on_pick = move |p: Pick, live: &Live| pick_m.clone().on_pick(p, live);
    match screen {
        Some(s) => {
            fzt::terminal::run_loop_on(s, items, cfg, fzt::host::ENGINE_VERSION, setup, on_pick)
        }
        None => fzt::terminal::run_loop(items, cfg, fzt::host::ENGINE_VERSION, setup, on_pick),
    }
}

/// A quick pick or a takeover's request while it runs.
struct Job {
    wait: Box<dyn FnOnce() -> Result<(), Cause> + Send>,
    stop: Box<dyn Fn() + Send + Sync>,
}

type ResultFn = Box<dyn FnOnce(Option<Cause>, bool) -> (String, i32, Option<Cause>) + Send>;

impl PopupMenu {
    fn on_pick(self: Arc<Self>, p: Pick, live: &Live) {
        match p.kind.as_str() {
            "cancel" => {
                live.close();
                return;
            }
            "command" => {
                self.on_command(&p.output, live);
                return;
            }
            "select" | "input" => {}
            _ => return,
        }
        let Some(item) = p.item.clone() else { return };
        if item
            .action
            .as_ref()
            .is_some_and(|a| a.kind == PALETTE_ACTION)
        {
            let _ = writeln!(
                self.out.lock().unwrap(),
                "{}",
                palette_pick(&item, &p.text, p.kind == "input")
            );
            live.close();
            return;
        }
        let (kind, line) = classify(&item, &p.text, p.kind == "input");
        let name = item_name(&item);
        match kind {
            PickKind::None => {}
            PickKind::Url => match crate::handoff::open_url(&line) {
                Err(e) => {
                    let text = log_failure(
                        &self.cfg_dir,
                        &name,
                        "",
                        fail(format!("{name} didn't open"), e).as_ref(),
                    );
                    self.show_panel(live, &text, PANEL_FAILED);
                }
                Ok(()) => self.show_panel(live, &format!("opened {name}"), PANEL_OK),
            },
            PickKind::Command => {
                let mut s = match resolve(&line) {
                    Ok(s) => s,
                    Err(e) => {
                        let text = log_failure(
                            &self.cfg_dir,
                            &name,
                            "",
                            fail(format!("{name} can't run"), e).as_ref(),
                        );
                        self.show_panel(live, &text, PANEL_FAILED);
                        return;
                    }
                };
                s.dir = crate::tabdir::tab_folder(&self.tab);
                if is_takeover(&s, &item) {
                    self.run_takeover(&name, s, live);
                } else {
                    self.run_quick(&item, &name, &line, s, live);
                }
            }
        }
    }

    /// The `:` palette results that end a one-shot menu.
    fn on_command(&self, action: &str, live: &Live) {
        if action != "synced" && action != "unloaded" {
            return;
        }
        match (self.load)() {
            Err(e) => {
                let text = log_failure(
                    &self.cfg_dir,
                    "menu reload",
                    "",
                    fail("the menu didn't reload", e).as_ref(),
                );
                self.show_panel(live, &text, PANEL_FAILED);
            }
            Ok((items, version)) => {
                live.reload(items);
                live.update(move |s: &mut State| s.menu_version = version);
                let msg = if action == "unloaded" {
                    "menu cache cleared"
                } else {
                    "menu synced"
                };
                self.show_panel(live, msg, PANEL_OK);
            }
        }
    }

    /// Runs a quick pick in the background, the menu frozen until it ends.
    /// Escape stops a program; a built-in runs here and returns its sentence.
    fn run_quick(self: &Arc<Self>, item: &Item, name: &str, line: &str, s: Step, live: &Live) {
        let out: Arc<Mutex<Vec<u8>>> = Arc::default();
        let result_text: Arc<Mutex<String>> = Arc::default();
        let start: Box<dyn FnOnce() -> Result<Job, Cause> + Send> = if s.kind == StepKind::Builtin {
            let (b, args, dir) = (s.b.unwrap(), s.args.clone(), s.dir.clone());
            let (out, result_text) = (out.clone(), result_text.clone());
            Box::new(move || {
                let (tx, rx) = mpsc::channel();
                std::thread::spawn(move || {
                    let mut buf = SharedBuf(out);
                    let r = (b.run.unwrap())(&Ctx { dir }, &mut buf, &args);
                    let r = match r {
                        Ok(text) => {
                            *result_text.lock().unwrap() = text;
                            Ok(())
                        }
                        Err(e) => Err(e),
                    };
                    let _ = tx.send(r);
                });
                Ok(Job {
                    wait: Box::new(move || rx.recv().unwrap_or(Ok(()))),
                    stop: Box::new(|| {}),
                })
            })
        } else {
            let (s2, env, out) = (s.clone(), self.tab_env.clone(), out.clone());
            Box::new(move || {
                let mut cmd = if s2.kind == StepKind::Script {
                    let mut c = script_command(&s2.line);
                    c.env("AT_PICK", "1");
                    c
                } else {
                    program_command(&s2.args)?
                };
                if let Some(t) = env {
                    for (k, v) in t().env() {
                        cmd.env(k, v);
                    }
                }
                if !s2.dir.is_empty() {
                    cmd.current_dir(&s2.dir);
                }
                cmd.stdin(Stdio::null())
                    .stdout(Stdio::piped())
                    .stderr(Stdio::piped());
                let child = cmd.spawn().map_err(Cause::from)?;
                Ok(start_child(child, out))
            })
        };
        let (line, name_owned, kind) = (line.to_string(), name.to_string(), s.kind);
        let me = self.clone();
        let result: ResultFn = Box::new(move |err, stopped| {
            let written = String::from_utf8_lossy(&out.lock().unwrap())
                .trim()
                .to_string();
            let full = format!("{written}\n{}", result_text.lock().unwrap())
                .trim()
                .to_string();
            if stopped {
                me.save_last_output(&line, &full);
                return (format!("stopped {name_owned}"), PANEL_FAILED, None);
            }
            match err {
                Some(e) if kind == StepKind::Builtin => {
                    let failed = said_or(e, &format!("{name_owned} failed"));
                    me.save_last_output(&line, format!("{written}\n{failed}").trim());
                    if !written.is_empty() {
                        let shown = format!("{written}\n{}", on_screen(failed.as_ref()));
                        return (String::new(), PANEL_FAILED, Some(told(shown, failed)));
                    }
                    (String::new(), PANEL_FAILED, Some(failed))
                }
                Some(e) if e.downcast_ref::<Exited>().is_some() => {
                    me.save_last_output(&line, &full);
                    if full.is_empty() {
                        return (
                            String::new(),
                            PANEL_FAILED,
                            Some(fail(format!("{name_owned} failed without saying why"), e)),
                        );
                    }
                    (String::new(), PANEL_FAILED, Some(told(full, e)))
                }
                Some(e) => {
                    me.save_last_output(&line, &full);
                    (
                        String::new(),
                        PANEL_FAILED,
                        Some(fail(format!("{name_owned} failed"), e)),
                    )
                }
                None => {
                    me.save_last_output(&line, &full);
                    if full.is_empty() {
                        return (format!("{name_owned} done"), PANEL_OK, None);
                    }
                    (full, PANEL_OK, None)
                }
            }
        });
        self.run_frozen(
            start,
            &format!("running {name}…"),
            name,
            live,
            result,
            &item.path,
            &s.dir,
            None,
        );
    }

    /// Opens the pick as a new tab right after the one the popup is over;
    /// the popup closes once the world has switched to it.
    fn run_takeover(self: &Arc<Self>, name: &str, s: Step, live: &Live) {
        let req = match takeover_request(&self.tab, &self.client, &s) {
            Ok(r) => r,
            Err(e) => {
                let text = log_failure(
                    &self.cfg_dir,
                    name,
                    &s.dir,
                    fail(format!("{name} can't open"), e).as_ref(),
                );
                self.show_panel(live, &text, PANEL_FAILED);
                return;
            }
        };
        let where_ = if s.app.is_empty() {
            "after yours".to_string()
        } else {
            format!("in {SYSTEM_SESSION}")
        };
        let app = !s.app.is_empty();
        let start: Box<dyn FnOnce() -> Result<Job, Cause> + Send> = Box::new(move || {
            if app {
                open_system_session()?;
            }
            Ok(start_tab_new(req))
        });
        let name_owned = name.to_string();
        let result: ResultFn = Box::new(move |err, stopped| {
            if stopped {
                return (
                    format!("stopped waiting for {name_owned}; its tab is {where_}"),
                    PANEL_FAILED,
                    None,
                );
            }
            if let Some(e) = err {
                return (
                    String::new(),
                    PANEL_FAILED,
                    Some(fail(format!("the world couldn't open {name_owned}"), e)),
                );
            }
            (format!("opened {name_owned}"), PANEL_OK, None)
        });
        let close = live.clone();
        let done: Box<dyn FnOnce(bool, bool) + Send> = Box::new(move |failed, stopped| {
            if !failed && !stopped {
                close.close();
            }
        });
        self.run_frozen(
            start,
            &format!("starting {name}…"),
            name,
            live,
            result,
            "",
            &s.dir,
            Some(done),
        );
    }

    /// Runs a job with the menu frozen and the panel showing it running;
    /// Escape stops it. When it ends, `result` gives the panel's text and
    /// style, or the failure, which is logged and shows as it says.
    #[allow(clippy::too_many_arguments)]
    fn run_frozen(
        self: &Arc<Self>,
        start: Box<dyn FnOnce() -> Result<Job, Cause> + Send>,
        running: &str,
        name: &str,
        live: &Live,
        result: ResultFn,
        path: &str,
        dir: &str,
        done: Option<Box<dyn FnOnce(bool, bool) + Send>>,
    ) {
        let running = running.to_string();
        live.update(move |s: &mut State| {
            s.frozen = true;
            s.set_panel(&running, PANEL_RUNNING);
        });
        self.mark_done(false);
        let job = match start() {
            Ok(j) => j,
            Err(e) => {
                let text = log_failure(
                    &self.cfg_dir,
                    name,
                    dir,
                    fail(format!("{name} didn't start"), e).as_ref(),
                );
                live.update(move |s: &mut State| {
                    s.set_panel(&text, PANEL_FAILED);
                    s.frozen = false;
                });
                self.mark_done(false);
                return;
            }
        };
        let stopped = Arc::new(std::sync::atomic::AtomicBool::new(false));
        let stop = Arc::new(job.stop);
        {
            let (stopped, stop) = (stopped.clone(), stop.clone());
            live.on_abort(Some(Box::new(move || {
                stopped.store(true, std::sync::atomic::Ordering::SeqCst);
                stop();
            })));
        }
        let (me, live, name, dir, path) = (
            self.clone(),
            live.clone(),
            name.to_string(),
            dir.to_string(),
            path.to_string(),
        );
        let wait = job.wait;
        std::thread::spawn(move || {
            let err = wait().err();
            live.on_abort(None);
            let was_stopped = stopped.load(std::sync::atomic::Ordering::SeqCst);
            let failed_before = err.is_some();
            let (mut text, style, failed) = result(err, was_stopped);
            if let Some(f) = failed {
                text = log_failure(&me.cfg_dir, &name, &dir, f.as_ref());
            }
            let mm = me.clone();
            live.update(move |s: &mut State| {
                s.set_panel(&text, style);
                if !path.is_empty() {
                    mm.mark_overrun(&path, s.panel.clipped);
                }
                s.overruns = mm.overruns.lock().unwrap().clone();
                s.frozen = false;
            });
            me.mark_done(style == PANEL_OK);
            if let Some(d) = done {
                d(failed_before, was_stopped);
            }
        });
    }

    fn save_last_output(&self, line: &str, output: &str) {
        let body = format!(
            "{line}\n{}\n\n{output}",
            gotime::Time::now().local().format(gotime::RFC3339)
        );
        let _ = std::fs::write(Path::new(&self.cfg_dir).join(LAST_OUTPUT_FILE), body);
    }

    /// Records whether an entry's last run printed past the panel.
    fn mark_overrun(&self, path: &str, clipped: bool) {
        let mut o = self.overruns.lock().unwrap();
        if o.get(path).copied().unwrap_or(false) == clipped {
            return;
        }
        if clipped {
            o.insert(path.to_string(), true);
        } else {
            o.remove(path);
        }
        let sorted: BTreeMap<&String, &bool> = o.iter().collect();
        if let Ok(data) = serde_json::to_vec(&sorted) {
            let _ = std::fs::write(Path::new(&self.cfg_dir).join(OVERRUNS_FILE), data);
        }
    }

    fn show_panel(&self, live: &Live, text: &str, style: i32) {
        let text = text.to_string();
        live.update(move |s: &mut State| s.set_panel(&text, style));
        self.mark_done(style == PANEL_OK);
    }

    fn mark_done(&self, ok: bool) {
        if let Some(d) = &self.done {
            d.mark(ok);
        }
    }
}

/// A program that ran and exited unsuccessfully (Go: *exec.ExitError).
#[derive(Debug)]
pub struct Exited(pub String);

impl std::fmt::Display for Exited {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        f.write_str(&self.0)
    }
}

impl std::error::Error for Exited {}

/// Writes into a shared buffer.
struct SharedBuf(Arc<Mutex<Vec<u8>>>);

impl Write for SharedBuf {
    fn write(&mut self, buf: &[u8]) -> std::io::Result<usize> {
        self.0.lock().unwrap().extend_from_slice(buf);
        Ok(buf.len())
    }
    fn flush(&mut self) -> std::io::Result<()> {
        Ok(())
    }
}

/// A started program's job: its output and errors gathered into `out`.
fn start_child(mut child: Child, out: Arc<Mutex<Vec<u8>>>) -> Job {
    let mut readers = Vec::new();
    for pipe in [
        child
            .stdout
            .take()
            .map(|p| Box::new(p) as Box<dyn Read + Send>),
        child
            .stderr
            .take()
            .map(|p| Box::new(p) as Box<dyn Read + Send>),
    ]
    .into_iter()
    .flatten()
    {
        let out = out.clone();
        readers.push(std::thread::spawn(move || {
            let mut pipe = pipe;
            let mut buf = [0u8; 4096];
            while let Ok(n) = pipe.read(&mut buf) {
                if n == 0 {
                    break;
                }
                out.lock().unwrap().extend_from_slice(&buf[..n]);
            }
        }));
    }
    let child = Arc::new(Mutex::new(child));
    let killer = child.clone();
    Job {
        wait: Box::new(move || {
            for r in readers {
                let _ = r.join();
            }
            let status = child.lock().unwrap().wait().map_err(Cause::from)?;
            if status.success() {
                Ok(())
            } else {
                Err(Box::new(Exited(exit_text(&status))))
            }
        }),
        stop: Box::new(move || {
            if let Ok(mut c) = killer.try_lock() {
                let _ = c.kill();
            }
        }),
    }
}

/// Sends a tab request; the world answers once the tab has drawn and the
/// client has switched to it. Stopping only stops waiting.
fn start_tab_new(req: TabNew) -> Job {
    let (tx, rx) = mpsc::channel();
    std::thread::spawn(move || {
        let _ = tx.send(ask(|w| w.tab_new(req)).map(|_| ()).map_err(Cause::from));
    });
    let (stop_tx, stop_rx) = mpsc::channel::<()>();
    let stop_tx = Mutex::new(stop_tx);
    Job {
        wait: Box::new(move || {
            loop {
                if let Ok(r) = rx.recv_timeout(std::time::Duration::from_millis(50)) {
                    return r;
                }
                if stop_rx.try_recv().is_ok() {
                    return Ok(());
                }
            }
        }),
        stop: Box::new(move || {
            let _ = stop_tx.lock().unwrap().send(());
        }),
    }
}

/// What a takeover tab runs: a built-in as this fzt-automate's subcommand,
/// a program as itself, an at command not yet moved off PowerShell as a
/// PowerShell program that ends with it. It leaves no PowerShell for a person
/// to type at: a tab that runs no program runs the world's shell (ORD-109),
/// and one whose command fails keeps its output, dead (`keep` failed).
pub fn takeover_program(s: &Step) -> Vec<String> {
    match s.kind {
        StepKind::Builtin => {
            let mut v = crate::self_argv();
            v.push(s.b.map_or_else(String::new, |b| b.name.to_string()));
            v.extend(s.args.iter().cloned());
            v
        }
        StepKind::Script => vec![
            powershell().into(),
            "-NoLogo".into(),
            "-NoProfile".into(),
            "-Command".into(),
            s.line.clone(),
        ],
        StepKind::Program => s.args.clone(),
    }
}

fn client_target(client: &str) -> Target {
    Target {
        target: Some(target::Target::Client(ClientId {
            name: client.into(),
        })),
    }
}

/// The request that opens a takeover after `tab`, for the client showing it.
pub fn takeover_request(tab: &str, client: &str, s: &Step) -> Result<TabNew, Cause> {
    if tab.is_empty() || client.is_empty() {
        return Err(failf("the world didn't say which tab the menu is over"));
    }
    if !s.app.is_empty() {
        return Ok(app_request(client, s));
    }
    let target = parse_tab(tab).map_err(Cause::from)?;
    let mut program = Program {
        argv: takeover_program(s),
        working_directory: s.dir.clone(),
        keep: Keep::Failed as i32,
        ..Default::default()
    };
    let mut options = HashMap::new();
    match s.kind {
        StepKind::Script => {
            program.environment.insert("AT_PICK".into(), "1".into());
            options.insert("@session-set-shell".to_string(), "1".to_string());
        }
        StepKind::Builtin => {
            options.insert(
                crate::builtin_workonapp::ORIGIN_TAB_OPTION.to_string(),
                tab.to_string(),
            );
        }
        StepKind::Program => {}
    }
    Ok(TabNew {
        detached: true,
        after: true,
        target: Some(target),
        background_for: Some(client_target(client)),
        program: Some(program),
        options: options.into_iter().collect(),
        ..Default::default()
    })
}

/// The session system apps live in.
pub const SYSTEM_SESSION: &str = "system";

/// The request that brings a system app's one tab to `client`.
pub fn app_request(client: &str, s: &Step) -> TabNew {
    TabNew {
        detached: true,
        app: Some(s.app.clone()),
        target: Some(Target {
            target: Some(target::Target::SessionNamed(SYSTEM_SESSION.into())),
        }),
        background_for: Some(client_target(client)),
        program: Some(Program {
            argv: s.args.clone(),
            keep: Keep::Relaunch as i32,
            ..Default::default()
        }),
        ..Default::default()
    }
}

/// Makes the system session whole.
pub fn open_system_session() -> Result<(), Cause> {
    ask(|w| w.session_system(SessionSystem::default())).map_err(|e| {
        fail(
            format!("there's no {SYSTEM_SESSION} session, and the world couldn't make one"),
            e,
        )
    })
}

/// The at server's record of the terminal whose at menu rests on a success.
pub const DONE_OPTION: &str = "@at-menu-done";

/// Keeps DONE_OPTION in step with the popup's panel; its requests go out in
/// order on one thread, and only a change reaches them.
pub struct DoneMark {
    client: String,
    last: Mutex<bool>,
}

/// A job for the marks thread.
type MarkJob = Box<dyn FnOnce() + Send>;

static MARK_REQUESTS: Mutex<Option<mpsc::Sender<MarkJob>>> = Mutex::new(None);

/// Runs `f` on the one thread that sends every menu's marks, in order.
fn queue(f: Box<dyn FnOnce() + Send>) {
    let mut q = MARK_REQUESTS.lock().unwrap();
    if q.is_none() {
        let (tx, rx) = mpsc::channel::<Box<dyn FnOnce() + Send>>();
        std::thread::spawn(move || {
            for f in rx {
                f();
            }
        });
        *q = Some(tx);
    }
    let _ = q.as_ref().unwrap().send(f);
}

impl DoneMark {
    pub fn new(client: &str) -> Arc<DoneMark> {
        let d = Arc::new(DoneMark {
            client: client.into(),
            last: Mutex::new(false),
        });
        d.ask(false);
        d
    }

    fn ask(&self, ok: bool) {
        let mut req = OptionSet {
            scope: OptionScope::Server as i32,
            name: DONE_OPTION.into(),
            value: Some(at_language::Value {
                value: Some(at_language::value::Value::Unset(at_language::Unset {})),
            }),
            ..Default::default()
        };
        if ok {
            req.value = Some(crate::world::text_value(&self.client));
        }
        queue(Box::new(move || {
            let _ = ask(|w| w.option_set(req));
        }));
    }

    pub fn mark(&self, ok: bool) {
        let mut last = self.last.lock().unwrap();
        let same = *last == ok;
        *last = ok;
        drop(last);
        if !same {
            self.ask(ok);
        }
    }

    /// Clears the mark as the popup exits; the receiver hears once the world
    /// has had every request asked before.
    pub fn close(&self) -> mpsc::Receiver<()> {
        self.ask(false);
        let (tx, rx) = mpsc::channel();
        queue(Box::new(move || {
            let _ = tx.send(());
        }));
        rx
    }
}

#[allow(dead_code)]
fn _detail_used() -> Cause {
    detail("")
}
