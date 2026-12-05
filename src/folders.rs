//! Command folders (Go: folders.go): a menu item whose children come from a
//! command, run each time the folder is entered: action
//! "folder:openwindows" runs openwindows. Each line the command prints is
//! one child: name, then optionally a tab and a description, then a tab and
//! the action run when it is picked. A child whose action is itself
//! "folder:<command>" is a folder of that command's lines.

use std::collections::{HashMap, HashSet};
use std::process::Stdio;
use std::sync::Mutex;

use fzt::provider::TreeProvider;
use fzt::state::{Item, ItemAction};

use crate::builtins::{Ctx, FolderRow, builtins};
use crate::run::{StepKind, program_command, resolve, script_command};
use crate::said::{Cause, fail, failf, log_failure, said_or, told};
use crate::tabdir::{PopupTab, TabOf, with_tab};

pub const FOLDER_PREFIX: &str = "folder:";

#[derive(Default)]
struct Maps {
    /// Folder path (as fzt joins one) to its command.
    commands: HashMap<String, String>,
    /// Every menu item's path, lowercased.
    paths: HashSet<String>,
}

/// The tree provider for command folders.
#[derive(Default)]
pub struct CommandFolders {
    maps: Mutex<Maps>,
    /// The tab the popup is over, which a folder's program is told.
    pub tab: Option<TabOf>,
}

/// A menu item's path as fzt's item_full_path joins menu names.
pub fn item_path(items: &[Item], mut i: isize) -> String {
    let mut parts: Vec<String> = Vec::new();
    while i >= 0 {
        parts.insert(0, items[i as usize].name().to_string());
        i = items[i as usize].parent_idx;
    }
    let refs: Vec<&str> = parts.iter().map(String::as_str).collect();
    gopath::join(&refs)
}

impl CommandFolders {
    /// A provider that tells a folder's program the tab `tab` names.
    pub fn with_tab(tab: TabOf) -> CommandFolders {
        CommandFolders {
            maps: Mutex::default(),
            tab: Some(tab),
        }
    }

    pub fn with_commands(commands: HashMap<String, String>) -> CommandFolders {
        CommandFolders {
            maps: Mutex::new(Maps {
                commands,
                paths: HashSet::new(),
            }),
            tab: None,
        }
    }

    /// Points the provider at a new menu: every "folder:" item becomes a
    /// folder with no children yet, keeping its action.
    pub fn reset(&self, items: &mut [Item]) {
        let mut m = self.maps.lock().unwrap();
        m.commands.clear();
        m.paths.clear();
        for i in 0..items.len() {
            let path = item_path(items, i as isize);
            m.paths.insert(path.to_lowercase());
            let Some(a) = &items[i].action else { continue };
            if a.kind != "command" {
                continue;
            }
            let Some(command) = a.target.strip_prefix(FOLDER_PREFIX) else {
                continue;
            };
            let command = command.to_string();
            items[i].has_children = true;
            m.commands.insert(path, command);
        }
    }

    /// Where --open opens the menu: each name is a folder's name, or, when
    /// no folder at that level has it, the command behind a command folder
    /// there. A name found neither way stays.
    pub fn open(&self, path: &[String]) -> Vec<String> {
        let m = self.maps.lock().unwrap();
        let mut out: Vec<String> = Vec::new();
        for name in path {
            let refs: Vec<&str> = out.iter().map(String::as_str).collect();
            let parent = gopath::join(&refs);
            let mut name = name.clone();
            if !m
                .paths
                .contains(&gopath::join(&[&parent, &name]).to_lowercase())
                && let Some(label) = label_of(&m.commands, &parent, &name)
            {
                name = label;
            }
            out.push(name);
        }
        out
    }
}

/// The name of the command folder directly under `parent` whose command is
/// `command`, the first by name when several share it.
fn label_of(commands: &HashMap<String, String>, parent: &str, command: &str) -> Option<String> {
    let mut found: Vec<String> = commands
        .iter()
        .filter(|(path, c)| {
            let dir = gopath::dir(path);
            *c == command && (dir == parent || (parent.is_empty() && dir == "."))
        })
        .map(|(path, _)| gopath::base(path))
        .collect();
    found.sort();
    found.into_iter().next()
}

impl TreeProvider for CommandFolders {
    fn load_children(&self, parent_path: &str) -> Vec<Item> {
        let command = self.maps.lock().unwrap().commands.get(parent_path).cloned();
        let Some(command) = command else {
            return Vec::new();
        };
        let tab = self.tab.as_ref().map(|t| t()).unwrap_or_default();
        let rows = match folder_rows(&command, &tab) {
            Ok(r) => r,
            Err(e) => {
                let text = log_failure(
                    "",
                    &format!("folder {command}"),
                    "",
                    said_or(e, "it failed").as_ref(),
                );
                return vec![Item {
                    fields: vec!["this folder didn't load".into(), text],
                    property_of: -1,
                    ..Default::default()
                }];
            }
        };
        let mut children = Vec::new();
        for r in rows {
            // A folder's rows pick something: quick, never a takeover.
            let mut item = Item {
                fields: vec![r.name.clone()],
                property_of: -1,
                quick: true,
                ..Default::default()
            };
            if !r.description.is_empty() {
                item.fields.push(r.description.clone());
            }
            if !r.action.is_empty() {
                item.action = Some(ItemAction {
                    kind: "command".into(),
                    target: r.action.clone(),
                });
                if let Some(sub) = r.action.strip_prefix(FOLDER_PREFIX) {
                    item.has_children = true;
                    self.maps
                        .lock()
                        .unwrap()
                        .commands
                        .insert(gopath::join(&[parent_path, &r.name]), sub.to_string());
                }
            }
            children.push(item);
        }
        children
    }

    /// A command folder lists live state, so it is read again every time.
    fn volatile(&self, parent_path: &str) -> bool {
        self.maps.lock().unwrap().commands.contains_key(parent_path)
    }

    /// The command folders whose built-in is searched (the open windows).
    fn searched_folders(&self) -> Vec<String> {
        let m = self.maps.lock().unwrap();
        let mut out: Vec<String> = m
            .commands
            .iter()
            .filter(|(_, command)| {
                command
                    .split_whitespace()
                    .next()
                    .and_then(|w| builtins().get(w))
                    .is_some_and(|b| b.searched)
            })
            .map(|(p, _)| p.clone())
            .collect();
        out.sort();
        out
    }
}

/// A command folder's children: a built-in's rows, or the lines a program or
/// not-yet-moved at command prints.
pub fn folder_rows(command: &str, tab: &PopupTab) -> Result<Vec<FolderRow>, Cause> {
    let s = resolve(command)?;
    let mut cmd = match s.kind {
        StepKind::Builtin => {
            let b = s.b.unwrap();
            let Some(rows) = b.rows else {
                return Err(failf(format!(
                    "{} doesn't list anything, so it can't fill a folder",
                    b.name
                )));
            };
            return rows(&Ctx::default(), &s.args);
        }
        StepKind::Script => script_command(&s.line),
        StepKind::Program => program_command(&with_tab(&s.args, tab))?,
    };
    for (k, v) in tab.env() {
        cmd.env(k, v);
    }
    let out = cmd
        .stdin(Stdio::null())
        .output()
        .map_err(|e| fail(format!("{} failed without saying why", s.label()), e))?;
    if !out.status.success() {
        let msg = String::from_utf8_lossy(&out.stderr).trim().to_string();
        let exit = crate::said::detail(exit_text(&out.status));
        if !msg.is_empty() {
            return Err(told(msg, exit));
        }
        return Err(fail(
            format!("{} failed without saying why", s.label()),
            exit,
        ));
    }
    let text = String::from_utf8_lossy(&out.stdout);
    Ok(text
        .split('\n')
        .map(|l| l.trim_end_matches('\r'))
        .filter(|l| !l.is_empty())
        .map(|line| {
            let mut f: Vec<&str> = line.split('\t').collect();
            f.extend(["", ""]);
            FolderRow {
                name: f[0].into(),
                description: f[1].into(),
                action: f[2].into(),
            }
        })
        .collect())
}

/// A process's exit as Go's exec.ExitError says it.
pub fn exit_text(status: &std::process::ExitStatus) -> String {
    match status.code() {
        Some(c) => format!("exit status {c}"),
        None => "signal: killed".into(),
    }
}
