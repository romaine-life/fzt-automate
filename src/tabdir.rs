//! The folder of the tab the menu was opened over, and the tab itself (Go:
//! tabdir.go). A pick runs in that folder when the tab has said which it is
//! in: a shell reports it with OSC 7 (the world's pane_path), Claude Code and
//! Codex through their hooks (@claude-cwd, @codex-cwd).

use std::sync::{Arc, OnceLock};

use at_language::Query;

use crate::world::{ask, known, lookup, parse_tab, text, user};

/// The tab the popup is over: its active pane ("%7", empty when the world
/// didn't say) and the popup's client.
#[derive(Clone, Debug, Default)]
pub struct PopupTab {
    pub pane: String,
    pub client: String,
}

impl PopupTab {
    /// What a folder's program or a quick pick gets added to its
    /// environment: the pane as ORDOS_PANE, so a command it runs with no
    /// target acts on the tab the popup is over.
    pub fn env(&self) -> Vec<(String, String)> {
        if self.pane.is_empty() {
            return Vec::new();
        }
        vec![("ORDOS_PANE".into(), self.pane.clone())]
    }
}

/// The tab the popup is over, asked of the world once, when a folder or a
/// pick first needs it.
pub type TabOf = Arc<dyn Fn() -> PopupTab + Send + Sync>;

pub fn tab_of(tab: &str, client: &str) -> TabOf {
    let (tab, client) = (tab.to_string(), client.to_string());
    let once: Arc<OnceLock<PopupTab>> = Arc::default();
    Arc::new(move || {
        once.get_or_init(|| {
            let mut t = PopupTab {
                pane: String::new(),
                client: client.clone(),
            };
            if let Ok(target) = parse_tab(&tab) {
                let id = known(at_language::Field::PaneId);
                if let Ok(r) = ask(|w| {
                    w.query(Query {
                        target: Some(target),
                        fields: vec![id.clone()],
                    })
                }) && let Some(at_language::value::Value::Pane(p)) = lookup(&r, &id)
                {
                    t.pane = format!("%{}", p.id);
                }
            }
            t
        })
        .clone()
    })
}

/// The name a program was started by, without a folder or .exe.
pub fn command_name(arg0: &str) -> String {
    let name = arg0.replace('\\', "/");
    let name = name.rsplit('/').next().unwrap_or("").to_lowercase();
    name.strip_suffix(".exe").unwrap_or(&name).to_string()
}

/// The world's own file's name.
pub const WORLD_NAME: &str = "ordos";

/// The role a command line runs, by ordos's dispatch: the world's file runs
/// the role its first argument names, and a link named for a role runs that
/// role. The second value is the index of the role's first argument.
pub fn argv_role(args: &[String]) -> (String, usize) {
    if args.is_empty() {
        return (String::new(), 0);
    }
    let name = command_name(&args[0]);
    if name == WORLD_NAME {
        if args.len() < 2 {
            return (String::new(), 1);
        }
        return (args[1].clone(), 2);
    }
    (name, 1)
}

/// Names the tab to a program that is told it rather than reading it from
/// the environment: `strip palette [path...]` gets --pane and --client
/// before its path. Any other program's args come back unchanged.
pub fn with_tab(args: &[String], t: &PopupTab) -> Vec<String> {
    let (role, at) = argv_role(args);
    if role != "strip" || args.len() <= at || args[at] != "palette" {
        return args.to_vec();
    }
    let mut out = args[..=at].to_vec();
    if !t.pane.is_empty() {
        out.extend(["--pane".into(), t.pane.clone()]);
    }
    if !t.client.is_empty() {
        out.extend(["--client".into(), t.client.clone()]);
    }
    out.extend_from_slice(&args[at + 1..]);
    out
}

/// The folder of the active pane in `tab`.
pub fn tab_folder(tab: &str) -> String {
    let Ok(target) = parse_tab(tab) else {
        return String::new();
    };
    let fields = vec![
        user("codex-cwd"),
        user("claude-cwd"),
        known(at_language::Field::PanePath),
    ];
    let Ok(r) = ask(|w| {
        w.query(Query {
            target: Some(target),
            fields: fields.clone(),
        })
    }) else {
        return String::new();
    };
    let reports: Vec<String> = fields.iter().map(|f| text(&r, f)).collect();
    clean_tab_folder(&reports)
}

/// The first folder the tab reported, in the order asked: a file:// URL in
/// OSC 7's form, with doubled slashes collapsed.
pub fn clean_tab_folder(reports: &[String]) -> String {
    for p in reports {
        let mut p = p.trim().to_string();
        if p.is_empty() {
            continue;
        }
        if let Some(rest) = p.strip_prefix("file://") {
            let mut rest = rest.to_string();
            if let Some(i) = rest.find('/') {
                rest = rest[i..].to_string(); // drop the host
            }
            let b = rest.as_bytes();
            if b.len() > 2 && b[0] == b'/' && b[2] == b':' {
                rest = rest[1..].to_string(); // /D:/repos
            }
            p = rest;
        }
        while p.contains("//") {
            p = p.replace("//", "/");
        }
        let p = if cfg!(windows) {
            p.replace('/', "\\")
        } else {
            p
        };
        return gopath::clean(&p);
    }
    String::new()
}
