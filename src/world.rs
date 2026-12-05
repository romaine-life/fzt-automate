//! fzt-automate asks the world (ordos) for what it needs in the world's own
//! language (Go: world.go): typed requests to the sessions role over its
//! connection, answered with typed values (ATT-55). It starts no program to
//! ask and reads no TMUX variable: the sessions role finds the pane a
//! request comes from by the caller's process.

use std::sync::{Arc, Mutex};

use at_language::{
    Caller, ErrorKind, FieldRef, PaneId, Query, Record, TabId, Target, World, WorldError,
    field_ref, target, value,
};

use crate::said::{Cause, fail, failf};

static CONNECTION: Mutex<Option<Arc<World>>> = Mutex::new(None);

/// The connection to the world this process runs in, made at its first
/// request and kept for the world's life: the sessions role carries every
/// idle connection across its own move, so nothing connects again.
pub fn world() -> Result<Arc<World>, WorldError> {
    let mut c = CONNECTION.lock().unwrap();
    if let Some(w) = c.as_ref() {
        return Ok(w.clone());
    }
    let mine = World::connect_caller()?;
    let w = Arc::new(mine.world);
    *c = Some(w.clone());
    Ok(w)
}

/// Runs one request on the world's connection.
pub fn ask<T>(send: impl FnOnce(&World) -> Result<T, WorldError>) -> Result<T, WorldError> {
    let w = world()?;
    send(&w)
}

/// Whether the world said a target doesn't exist (Go: at.NotFound).
pub fn not_found(e: &WorldError) -> bool {
    matches!(e, WorldError::World { kind, .. } if *kind == ErrorKind::ErrorNotFound)
}

pub fn caller_target() -> Target {
    Target {
        target: Some(target::Target::Caller(Caller {})),
    }
}

pub fn pane_target(id: u32) -> Target {
    Target {
        target: Some(target::Target::Pane(PaneId { id })),
    }
}

pub fn tab_target(id: u32) -> Target {
    Target {
        target: Some(target::Target::Tab(TabId { id })),
    }
}

/// A field the world knows.
pub fn known(f: at_language::Field) -> FieldRef {
    FieldRef {
        field: Some(field_ref::Field::Known(f as i32)),
    }
}

/// A user option (without the @).
pub fn user(name: &str) -> FieldRef {
    FieldRef {
        field: Some(field_ref::Field::UserOption(name.into())),
    }
}

/// A field's value in a record.
pub fn lookup<'a>(r: &'a Record, f: &FieldRef) -> Option<&'a value::Value> {
    r.values
        .iter()
        .find(|v| v.field.as_ref() == Some(f))
        .and_then(|v| v.value.as_ref())
        .and_then(|v| v.value.as_ref())
}

pub fn text(r: &Record, f: &FieldRef) -> String {
    match lookup(r, f) {
        Some(value::Value::Text(t)) => t.clone(),
        _ => String::new(),
    }
}

pub fn number(r: &Record, f: &FieldRef) -> i64 {
    match lookup(r, f) {
        Some(value::Value::Number(n)) => *n,
        _ => 0,
    }
}

pub fn pane_of(r: &Record, f: &FieldRef) -> Option<u32> {
    match lookup(r, f) {
        Some(value::Value::Pane(p)) => Some(p.id),
        _ => None,
    }
}

pub fn text_value(t: &str) -> at_language::Value {
    at_language::Value {
        value: Some(value::Value::Text(t.into())),
    }
}

/// A tab as the sessions role names one to a program it starts (`@3`).
pub fn parse_tab(s: &str) -> Result<Target, String> {
    let id = s
        .strip_prefix('@')
        .and_then(|n| n.parse::<u32>().ok())
        .ok_or_else(|| format!("not a tab: {s:?}"))?;
    Ok(tab_target(id))
}

/// A launcher's answer outside a pane of the world.
pub fn not_in_pane() -> Cause {
    failf("not in a pane of the world: run it from the at menu")
}

/// Whether an error is [`not_in_pane`]'s.
pub fn is_not_in_pane(e: &Cause) -> bool {
    e.to_string() == "not in a pane of the world: run it from the at menu"
}

/// The pane this process runs in, and whether this process is that pane's
/// own program rather than something run from the pane's shell.
pub fn caller_pane() -> Result<(u32, bool), Cause> {
    let (id, pid) = (
        known(at_language::Field::PaneId),
        known(at_language::Field::PanePid),
    );
    let r = ask(|w| {
        w.query(Query {
            target: Some(caller_target()),
            fields: vec![id.clone(), pid.clone()],
        })
    });
    let r = match r {
        Ok(r) => r,
        Err(e) if not_found(&e) => return Err(not_in_pane()),
        Err(e) => return Err(fail("the world didn't say which pane this is", e)),
    };
    let Some(pane) = pane_of(&r, &id) else {
        return Err(not_in_pane());
    };
    Ok((pane, number(&r, &pid) == i64::from(std::process::id())))
}

/// The client showing the pane this process runs in.
pub fn caller_client() -> Result<String, Cause> {
    let name = known(at_language::Field::ClientName);
    let r = ask(|w| {
        w.query(Query {
            target: Some(caller_target()),
            fields: vec![name.clone()],
        })
    })
    .map_err(Cause::from)?;
    let c = text(&r, &name);
    if c.is_empty() {
        return Err(failf("the world didn't say which terminal this is"));
    }
    Ok(c)
}
