//! The Go package's recorded answers (tests/data/frontend_cases.json, written by the
//! repo's compare_test.go from the Go fzt-frontend), replayed through the
//! Rust crate. Each kind is compared as its reader reads it: the menu cache
//! as fzt's loader loads it, a service answer by what is read from it, the
//! screen's words and the error's text exactly, a save's body as JSON, and
//! a work machine's tree file byte for byte.

use std::error::Error;
use std::time::{Duration, UNIX_EPOCH};

use fzt_automate::frontend::failure::{answered, fail, said, sign_in_failed};
use fzt_automate::frontend::sync::{menu_newer_than_cache, menu_to_yaml, read_answer, save_body};
use fzt_automate::frontend::workmachine::{TreeDoc, work_file};
use serde::Deserialize;
use serde_json::Value;

#[derive(Deserialize)]
#[serde(rename_all = "camelCase")]
struct Cases {
    yaml: Vec<YamlCase>,
    answers: Vec<AnswerCase>,
    statuses: Vec<StatusCase>,
    sign_ins: Vec<SignInCase>,
    serialize: Vec<SerializeCase>,
    newer: Vec<NewerCase>,
}

#[derive(Deserialize)]
struct YamlCase {
    menu: String,
    yaml: String,
}

#[derive(Deserialize)]
#[serde(rename_all = "camelCase")]
struct AnswerCase {
    body: String,
    failed: bool,
    tree: String,
    version: i64,
    updated_at: String,
}

#[derive(Deserialize)]
struct StatusCase {
    status: u16,
    said: String,
    error: String,
}

#[derive(Deserialize)]
struct SignInCase {
    kind: String,
    said: String,
    error: String,
}

#[derive(Deserialize)]
#[serde(rename_all = "camelCase")]
struct SerializeCase {
    yaml: String,
    json: String,
    work_file: String,
}

#[derive(Deserialize)]
#[serde(rename_all = "camelCase")]
struct NewerCase {
    updated_at: String,
    cache_unix: i64,
    cache_nano: i64,
    newer: bool,
    failed: bool,
    said: String,
}

fn cases() -> Cases {
    let path = concat!(
        env!("CARGO_MANIFEST_DIR"),
        "/tests/data/frontend_cases.json"
    );
    serde_json::from_str(&std::fs::read_to_string(path).unwrap()).unwrap()
}

/// What fzt's loader makes of a menu's YAML.
fn loaded(yaml: &str) -> String {
    match fzt::yaml::load_yaml_from_str(yaml) {
        Ok(items) => format!("{items:?}"),
        Err(e) => format!("error: {e}"),
    }
}

#[test]
fn the_menu_cache_loads_as_the_go_one() {
    let c = cases();
    let mut differ = Vec::new();
    for (i, case) in c.yaml.iter().enumerate() {
        let menu: Value = serde_json::from_str(&case.menu).unwrap();
        let items = menu.as_array().cloned().unwrap_or_default();
        let ours = menu_to_yaml(&items);
        if loaded(&ours) != loaded(&case.yaml) {
            differ.push(format!(
                "case {i}: {}\n--- go\n{}\n--- rust\n{ours}",
                case.menu, case.yaml
            ));
        }
    }
    assert!(
        differ.is_empty(),
        "{} of {} differ:\n{}",
        differ.len(),
        c.yaml.len(),
        differ.join("\n")
    );
    eprintln!("{} menus load the same", c.yaml.len());
}

#[test]
fn answers_read_as_the_go_ones() {
    for case in cases().answers {
        match read_answer(case.body.as_bytes()) {
            Err(_) => assert!(case.failed, "{}: the Go read it", case.body),
            Ok(got) => {
                assert!(!case.failed, "{}: the Go refused it", case.body);
                let want: Value = serde_json::from_str(&case.tree).unwrap();
                let want = want.as_array().cloned().unwrap_or_default();
                assert_eq!(got.tree, want, "{}", case.body);
                assert_eq!(got.version, case.version, "{}", case.body);
                assert_eq!(got.updated_at, case.updated_at, "{}", case.body);
            }
        }
    }
}

#[test]
fn a_status_is_said_as_the_go_says_it() {
    for case in cases().statuses {
        let err = fail("the menu didn't sync", answered(case.status));
        let e: &(dyn Error + 'static) = err.as_ref();
        assert_eq!(said(e, "menu sync failed"), case.said, "{}", case.status);
        assert_eq!(err.to_string(), case.error, "{}", case.status);
    }
}

#[test]
fn a_sign_in_is_said_as_the_go_says_it() {
    for case in cases().sign_ins {
        let cause: fzt_automate::frontend::failure::Cause = if case.kind.is_empty() {
            "not an auth error".into()
        } else {
            Box::new(authclient::AuthError {
                kind: case.kind.clone(),
                reason: "reason".into(),
                detail: "the detail".into(),
            })
        };
        let err = fail("the menu didn't sync", sign_in_failed(cause));
        let e: &(dyn Error + 'static) = err.as_ref();
        assert_eq!(said(e, "x"), case.said, "{}", case.kind);
        assert_eq!(err.to_string(), case.error, "{}", case.kind);
    }
}

#[test]
fn a_save_sends_and_writes_what_the_go_does() {
    for case in cases().serialize {
        let items = fzt::yaml::load_yaml_from_str(&case.yaml).unwrap();
        let cfg = fzt::state::Config {
            tiered: true,
            ..Default::default()
        };
        let (s, _) = fzt::state::new_state(items, &cfg);
        let tree: Vec<Value> = fzt::edit::serialize_tree(s.top())
            .iter()
            .map(|e| serde_json::to_value(e).unwrap())
            .collect();
        let body: Value = serde_json::from_slice(&save_body(&tree, 3).unwrap()).unwrap();
        let want: Value = serde_json::from_str(&case.json).unwrap();
        assert_eq!(body, want, "{}", case.yaml);
        let doc = TreeDoc {
            version: 4,
            updated_at: "2026-12-05T10:00:00.000Z".into(),
            tree,
        };
        let file = String::from_utf8(work_file(&doc).unwrap()).unwrap();
        assert_eq!(file, case.work_file, "{}", case.yaml);
    }
}

#[test]
fn a_newer_menu_is_found_as_the_go_finds_it() {
    let dir = std::env::temp_dir().join(format!("fzt-frontend-newer-{}", std::process::id()));
    std::fs::create_dir_all(&dir).unwrap();
    let cache = dir.join("menu-cache.yaml");
    for case in cases().newer {
        let _ = std::fs::remove_file(&cache);
        if case.cache_unix != 0 {
            std::fs::write(&cache, "- name: x\n").unwrap();
            let at = UNIX_EPOCH
                + Duration::from_secs(case.cache_unix as u64)
                + Duration::from_nanos(case.cache_nano as u64);
            std::fs::File::options()
                .write(true)
                .open(&cache)
                .unwrap()
                .set_modified(at)
                .unwrap();
        }
        let got = menu_newer_than_cache(&dir.to_string_lossy(), &case.updated_at);
        match got {
            Ok(newer) => {
                assert!(!case.failed, "{}: the Go failed", case.updated_at);
                assert_eq!(
                    newer, case.newer,
                    "{} cache {}",
                    case.updated_at, case.cache_unix
                );
            }
            Err(e) => {
                assert!(
                    case.failed,
                    "{}: the Go answered {}",
                    case.updated_at, case.newer
                );
                assert_eq!(said(e.as_ref(), ""), case.said, "{}", case.updated_at);
            }
        }
    }
    let _ = std::fs::remove_dir_all(&dir);
}
