//! The menu's frontend (ATT-139): what the menu does beyond the engine. The
//! `:` palette itself is the Rust fzt's (`fzt::palette`, from the Go
//! fzt-frontend's command.go and tagmode.go); this module is the rest of
//! that Go package, the crate fzt-frontend's rust/ held until fzt-automate,
//! its one user, took it in (ORD-80; kb own-repo-only-for-a-stable-contract):
//! the menu's sync and save against the menu service
//! ([`sync`]), this machine's sign-in ([`credential`]), a work machine's
//! menu in git ([`workmachine`]) and the words a failure is shown in
//! ([`failure`]). [`frontend`] hands the palette's sync, save, validate and
//! unload, and the background check for a newer menu, to the Rust fzt's loop
//! (`fzt::state::Config::frontend`), as the Go fzt-terminal's loop called
//! this package.

pub mod credential;
pub mod failure;
pub mod sync;
pub mod workmachine;

use std::path::Path;

use fzt::state::{Frontend, FrontendHooks, Item, State};

pub use failure::{Failure, report, said, set_on_failure};
pub use sync::{
    API_BASE, check_menu_stale, fetch_tree, menu_to_yaml, menu_tree_id, save_menu, save_tree,
    strip_metadata, sync_menu,
};

/// The fzt engine version this build was compiled against: the Rust fzt's
/// release (Go: EngineVersion, the module version in the build info).
pub const ENGINE_VERSION: &str = fzt::host::ENGINE_VERSION;

/// The canonical `edit` submenu for frontends that edit the menu in place
/// (Go: EditCommands).
pub fn edit_commands() -> fzt::state::CommandItem {
    let c = |name: &str, desc: &str, action: &str| fzt::state::CommandItem {
        name: name.into(),
        description: desc.into(),
        action: action.into(),
        children: Vec::new(),
    };
    fzt::state::CommandItem {
        name: "edit".into(),
        description: "Edit tree in place".into(),
        action: String::new(),
        children: vec![
            c("add-after", "Add item after cursor", "add-after"),
            c("add-folder", "Create folder at cursor", "add-folder"),
            c("edit-item", "Edit item properties", "rename"),
            c("delete", "Delete highlighted item", "delete"),
            c("save", "Save changes to cloud", "save"),
        ],
    }
}

/// The menu service as an fzt app's frontend: the palette's commands that
/// reach it, and the check for a newer menu (Go: the part of
/// HandleCommandAction this package ran itself, and CheckMenuStale).
pub struct MenuFrontend;

impl FrontendHooks for MenuFrontend {
    fn command_action(&self, s: &mut State, action: &str, _item: &Item) -> Option<String> {
        match action {
            "validate" => {
                credential::handle_validate(s);
                Some(String::new())
            }
            "unload" => {
                if !s.config_dir.is_empty() {
                    let _ = std::fs::remove_file(Path::new(&s.config_dir).join("menu-cache.yaml"));
                }
                Some("unloaded".into())
            }
            "sync" => {
                if s.config_dir.is_empty() {
                    s.set_title("no config directory set", 2);
                    return Some(String::new());
                }
                match sync_menu(&s.config_dir.clone()) {
                    Err(e) => {
                        s.set_title(&report("menu sync", e.as_ref()), 2);
                        Some(String::new())
                    }
                    Ok((count, version)) => {
                        s.menu_version = version;
                        s.set_title(&format!("menu synced: {count} entries"), 1);
                        Some("synced".into())
                    }
                }
            }
            "save" => {
                if s.config_dir.is_empty() {
                    s.set_title("no config directory set", 2);
                    return Some(String::new());
                }
                if !s.dirty {
                    s.set_title("no unsaved changes", 0);
                    return Some(String::new());
                }
                let menu: Vec<serde_json::Value> = fzt::edit::serialize_tree(s.top())
                    .iter()
                    .map(|e| serde_json::to_value(e).unwrap_or_default())
                    .collect();
                match save_menu(&s.config_dir.clone(), &menu, s.menu_version) {
                    Err(e) => s.set_title(&report("menu save", e.as_ref()), 2),
                    Ok(version) => {
                        s.dirty = false;
                        s.menu_version = version;
                        s.set_title("menu saved", 1);
                    }
                }
                Some(String::new())
            }
            _ => None,
        }
    }

    fn check_menu_stale(&self, config_dir: &str) -> Result<bool, String> {
        sync::check_menu_stale(config_dir).map_err(|e| e.to_string())
    }
}

/// [`MenuFrontend`] for `fzt::state::Config::frontend`.
pub fn frontend() -> Frontend {
    Frontend::new(MenuFrontend)
}
