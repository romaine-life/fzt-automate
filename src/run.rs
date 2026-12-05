//! An action line resolved to what runs (Go: run.go): a built-in, a
//! program started directly, or an at command not yet moved off PowerShell.

use std::path::Path;
use std::process::Command;

use crate::args::{expand_args, split_args};
use crate::builtins::{Builtin, builtins};
use crate::said::{Cause, failf};
use crate::tools::which;

/// What an entry's action line names.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum StepKind {
    /// Run inside fzt-automate.
    Builtin,
    /// A program and its arguments, started directly.
    Program,
    /// An at command not yet moved off PowerShell (FZT-71).
    Script,
}

/// An action line resolved to what runs.
#[derive(Clone)]
pub struct Step {
    pub kind: StepKind,
    pub b: Option<&'static Builtin>,
    /// The built-in's arguments, or the program and its arguments.
    pub args: Vec<String>,
    /// The line itself, for a script.
    pub line: String,
    /// The folder it runs in, when known.
    pub dir: String,
    /// A system app's name (system:<name>), else empty.
    pub app: String,
}

/// Starts a system app's line: system:<name> and its program.
pub const SYSTEM_PREFIX: &str = "system:";

/// Reads an action line: its first word is a built-in, else an at command
/// still in the at release, else a program (tool:, tool-config: and ${NAME}
/// words resolved). A line starting system:<name> is a system app.
pub fn resolve(line: &str) -> Result<Step, Cause> {
    let mut args = split_args(line)?;
    let mut app = String::new();
    let mut is_app = false;
    if let Some(first) = args.first()
        && let Some(name) = first.strip_prefix(SYSTEM_PREFIX)
    {
        app = name.to_string();
        is_app = true;
        args.remove(0);
    }
    if args.is_empty() {
        return Err(failf("the entry has no action"));
    }
    if let Some(b) = builtins().get(args[0].as_str()) {
        if is_app {
            return Err(failf(format!(
                "the {app} app runs {}, a built-in; a system app runs a program",
                args[0]
            )));
        }
        let rest = expand_args(&args[1..])?;
        return Ok(Step {
            kind: StepKind::Builtin,
            b: Some(*b),
            args: rest,
            line: String::new(),
            dir: String::new(),
            app: String::new(),
        });
    }
    if is_script(&args[0]) {
        if is_app {
            return Err(failf(format!(
                "the {app} app runs {}, an at command not yet moved off PowerShell; a system app runs a program",
                args[0]
            )));
        }
        return Ok(Step {
            kind: StepKind::Script,
            b: None,
            args: Vec::new(),
            line: line.to_string(),
            dir: String::new(),
            app: String::new(),
        });
    }
    let args = expand_args(&args)?;
    Ok(Step {
        kind: StepKind::Program,
        b: None,
        args,
        line: String::new(),
        dir: String::new(),
        app,
    })
}

/// Whether `name` is a command in the at release on AT_SCRIPTS.
pub fn is_script(name: &str) -> bool {
    let dir = std::env::var("AT_SCRIPTS").unwrap_or_default();
    if dir.is_empty() || gopath::base(name) != name {
        return false;
    }
    std::fs::metadata(Path::new(&dir).join(format!("{name}.ps1"))).is_ok()
}

/// A program started with no shell, its name looked up on PATH when it
/// isn't a path.
pub fn program_command(args: &[String]) -> Result<Command, Cause> {
    let path = which(&args[0])
        .ok_or_else(|| failf(format!("{} isn't installed here (not on PATH)", args[0])))?;
    let mut c = Command::new(path);
    c.args(&args[1..]);
    Ok(c)
}

/// Runs an at command not yet moved off PowerShell, as before.
pub fn script_command(line: &str) -> Command {
    if !cfg!(windows) {
        let mut c = Command::new("sh");
        c.args(["-c", line]);
        return c;
    }
    let mut c = Command::new(powershell());
    c.args(["-NoProfile", "-NonInteractive", "-Command", line]);
    c
}

/// pwsh where installed, else Windows PowerShell.
pub fn powershell() -> &'static str {
    if which("pwsh").is_some() {
        "pwsh"
    } else {
        "powershell"
    }
}

impl Step {
    /// How a message names what runs: a system app by its name, a built-in
    /// by its, a program by its file's name, an at command by its first word.
    pub fn label(&self) -> String {
        if !self.app.is_empty() {
            return self.app.clone();
        }
        if self.kind == StepKind::Builtin {
            return self.b.map_or_else(String::new, |b| b.name.to_string());
        }
        if self.kind == StepKind::Program && !self.args.is_empty() {
            let base = gopath::base(&self.args[0]);
            return base.strip_suffix(".exe").unwrap_or(&base).to_string();
        }
        self.line
            .split_whitespace()
            .next()
            .unwrap_or("it")
            .to_string()
    }
}

/// This fzt-automate, which a takeover of a terminal built-in runs.
pub fn self_program() -> String {
    std::env::current_exe()
        .map(|p| p.to_string_lossy().into_owned())
        .unwrap_or_else(|_| "fzt-automate".into())
}
