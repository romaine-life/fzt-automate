//! A built-in is an at command fzt-automate runs itself, with no process
//! (Go: builtins.go; FZT-71). A menu entry names one as the first word of
//! its action ("lights off 30", "folder:windows"); the same name is a
//! subcommand (`fzt-automate lights off 30`).

use std::collections::BTreeMap;
use std::io::{IsTerminal, Write};
use std::sync::OnceLock;

use crate::said::{Cause, failf, log_failure, said_or};

/// What a built-in runs with: the folder of the tab it acts on (Go: the
/// context's withDir), empty when unknown.
#[derive(Clone, Debug, Default)]
pub struct Ctx {
    pub dir: String,
}

/// One child of a command folder.
#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct FolderRow {
    pub name: String,
    pub description: String,
    pub action: String,
}

impl FolderRow {
    pub fn new(
        name: impl Into<String>,
        description: impl Into<String>,
        action: impl Into<String>,
    ) -> FolderRow {
        FolderRow {
            name: name.into(),
            description: description.into(),
            action: action.into(),
        }
    }
}

/// Does the command and returns the sentence it ends with; `out` is where a
/// terminal built-in writes as it goes.
pub type RunFn = fn(&Ctx, &mut dyn Write, &[String]) -> Result<String, Cause>;
/// Fills a command folder.
pub type RowsFn = fn(&Ctx, &[String]) -> Result<Vec<FolderRow>, Cause>;

pub struct Builtin {
    pub name: &'static str,
    /// Its arguments, for the usage line.
    pub usage: &'static str,
    pub about: &'static str,
    /// It talks to the person (a picker, a prompt, a sign-in), so a pick
    /// opens it as a takeover running `fzt-automate <name> ...`.
    pub terminal: bool,
    pub run: Option<RunFn>,
    pub rows: Option<RowsFn>,
    /// Its bare name is another role's, so it is reached only as
    /// `fzt-automate <name>`.
    pub prefixed: bool,
    /// Its folder's rows are found by a search from the top before the
    /// folder is opened (FT-19).
    pub searched: bool,
}

impl Builtin {
    pub const fn new(name: &'static str, about: &'static str) -> Builtin {
        Builtin {
            name,
            usage: "",
            about,
            terminal: false,
            run: None,
            rows: None,
            prefixed: false,
            searched: false,
        }
    }
}

/// Every built-in, by name.
pub fn builtins() -> &'static BTreeMap<&'static str, &'static Builtin> {
    static ALL: OnceLock<BTreeMap<&'static str, &'static Builtin>> = OnceLock::new();
    ALL.get_or_init(|| {
        let mut m = BTreeMap::new();
        for b in crate::builtin_list() {
            if m.insert(b.name, b).is_some() {
                panic!("two built-ins are named {}", b.name);
            }
        }
        m
    })
}

/// The built-in a name typed alone reaches: none for a prefixed one.
pub fn bare(name: &str) -> Option<&'static Builtin> {
    builtins().get(name).copied().filter(|b| !b.prefixed)
}

/// A built-in given the wrong arguments.
pub fn usage_error(name: &str) -> Cause {
    let b = builtins()[name];
    failf(format!("usage: {} {}", b.name, b.usage))
}

/// Runs a built-in from the command line: what it writes and its result go
/// to stdout, a failure to stderr with exit 1. A built-in that fills a
/// folder opens it as a picker on a terminal, and prints its rows (name,
/// description, action, tab-separated) to a pipe.
pub fn run_subcommand(b: &Builtin, args: &[String]) -> i32 {
    let dir = std::env::current_dir()
        .map(|d| d.to_string_lossy().into_owned())
        .unwrap_or_default();
    let ctx = Ctx { dir: dir.clone() };
    if let Some(rows) = b.rows {
        if std::io::stdout().is_terminal() {
            let mut command = b.name.to_string();
            if !args.is_empty() {
                command = format!("{} {}", b.name, args.join(" "));
            }
            return crate::entry::run_folder(command.trim());
        }
        return match rows(&ctx, args) {
            Err(e) => {
                let err = crate::said::fail(b.name, said_or(e, "it couldn't list anything"));
                eprintln!("{}", log_failure("", b.name, &dir, err.as_ref()));
                1
            }
            Ok(rows) => {
                for r in rows {
                    println!("{}\t{}\t{}", r.name, r.description, r.action);
                }
                0
            }
        };
    }
    let Some(run) = b.run else { return 1 };
    let mut out = std::io::stdout();
    match run(&ctx, &mut out, args) {
        Err(e) => {
            let err = crate::said::fail(b.name, said_or(e, "it failed"));
            eprintln!("{}", log_failure("", b.name, &dir, err.as_ref()));
            1
        }
        Ok(result) => {
            if !result.is_empty() {
                println!("{result}");
            }
            0
        }
    }
}

/// Every built-in's usage line, for --help.
pub fn builtin_list() -> String {
    let mut s = String::new();
    for (name, b) in builtins() {
        let head = format!("{name} {}", b.usage);
        s.push_str(&format!("  {:<40} {}\n", head.trim(), b.about));
    }
    s
}

/// The name of every built-in reached by its name alone, each a name ordos
/// answers to (Go: Commands).
pub fn commands() -> Vec<&'static str> {
    builtins()
        .values()
        .filter(|b| !b.prefixed)
        .map(|b| b.name)
        .collect()
}
