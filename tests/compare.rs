//! The last Go fzt-automate's answers (v0.1.255), recorded by
//! testdata/compare into tests/data/go.json, replayed through the Rust
//! crate: argument lines, the palette graft, menu options, failure wording,
//! window and program rows, the repo picker's order, transcripts as text,
//! the resident's open frames, the built-in list, and a workspace file
//! written back. Recorded on Windows.
#![cfg(windows)]

use std::collections::{HashMap, HashSet};
use std::error::Error;
use std::time::{Duration, SystemTime, UNIX_EPOCH};

use fzt::state::{Item, ItemAction};
use fzt_automate::said::{
    Cause, answered, detail, fail, failf, on_screen, said_or, sign_in_failed, told,
};
use serde_json::{Value, json};

fn cases() -> HashMap<String, Vec<Value>> {
    let p = concat!(env!("CARGO_MANIFEST_DIR"), "/tests/data/go.json");
    serde_json::from_str(&std::fs::read_to_string(p).unwrap()).unwrap()
}

fn strs(v: &Value) -> Vec<String> {
    v.as_array()
        .map(|a| {
            a.iter()
                .map(|x| x.as_str().unwrap_or("").to_string())
                .collect()
        })
        .unwrap_or_default()
}

fn st(v: &Value) -> String {
    v.as_str().unwrap_or("").to_string()
}

/// Equal, with Go's null slices the same as empty ones.
fn same(a: &Value, b: &Value) -> bool {
    match (a, b) {
        (Value::Null, Value::Array(x)) | (Value::Array(x), Value::Null) => x.is_empty(),
        (Value::Array(x), Value::Array(y)) => {
            x.len() == y.len() && x.iter().zip(y).all(|(p, q)| same(p, q))
        }
        (Value::Object(x), Value::Object(y)) => x.keys().chain(y.keys()).all(|k| {
            same(
                x.get(k).unwrap_or(&Value::Null),
                y.get(k).unwrap_or(&Value::Null),
            )
        }),
        _ => a == b,
    }
}

fn item_json(it: &Item) -> Value {
    let mut v = json!({
        "fields": it.fields, "depth": it.depth, "parent": it.parent_idx, "children": it.children,
        "hasChildren": it.has_children, "path": it.path, "input": it.input, "injected": it.injected,
        "tagDefault": it.tag_default, "tags": it.tags, "styled": !it.styled_fields.is_empty(),
    });
    if let Some(a) = &it.action {
        v["action"] = json!(format!("{}:{}", a.kind, a.target));
    }
    v
}

fn item_of(v: &Value) -> Item {
    let mut it = Item {
        fields: strs(&v["fields"]),
        has_children: v["hasChildren"].as_bool().unwrap_or(false),
        ..Default::default()
    };
    if let Some(a) = v["action"].as_str() {
        let (k, t) = a.split_once(':').unwrap();
        it.action = Some(ItemAction {
            kind: k.into(),
            target: t.into(),
        });
    }
    it
}

#[test]
fn every_recorded_answer_is_the_go_ones() {
    let c = cases();
    let mut failed: Vec<String> = Vec::new();
    let mut count = 0;
    let mut check = |kind: &str, input: &Value, got: Value, want: Value| {
        count += 1;
        if !same(&got, &want) {
            failed.push(format!("{kind} {input}\n  go   {want}\n  rust {got}"));
        }
    };

    for r in &c["splitArgs"] {
        let line = st(&r["line"]);
        let got = match fzt_automate::args::split_args(&line) {
            Ok(a) => json!({"args": a, "failed": false}),
            Err(e) => json!({"args": null, "failed": true, "said": on_screen(e.as_ref())}),
        };
        let mut want = json!({"args": r["args"], "failed": r["failed"]});
        if r["failed"].as_bool() == Some(true) {
            want["said"] = r["said"].clone();
        }
        check("splitArgs", &r["line"], got, want);
    }
    for r in &c["quoteArg"] {
        let t = st(&r["text"]);
        let got = json!({"quoted": fzt_automate::args::quote_arg(&t), "joined": fzt_automate::args::join_args(&[t.as_str(), "x y", "z"])});
        check(
            "quoteArg",
            &r["text"],
            got,
            json!({"quoted": r["quoted"], "joined": r["joined"]}),
        );
    }
    for r in &c["expandBraces"] {
        let got = fzt_automate::args::expand_braces(&st(&r["text"]), &mut |n| format!("<{n}>"));
        check("expandBraces", &r["text"], json!(got), r["out"].clone());
    }
    for r in &c["withScheme"] {
        check(
            "withScheme",
            &r["target"],
            json!(fzt_automate::palette::with_scheme(&st(&r["target"]))),
            r["out"].clone(),
        );
    }
    for r in &c["webURL"] {
        check(
            "webURL",
            &r["remote"],
            json!(fzt_automate::builtin_misc::web_url(&st(&r["remote"]))),
            r["out"].clone(),
        );
    }
    for r in &c["cleanTabFolder"] {
        check(
            "cleanTabFolder",
            &r["reports"],
            json!(fzt_automate::tabdir::clean_tab_folder(&strs(&r["reports"]))),
            r["out"].clone(),
        );
    }
    for r in &c["withTab"] {
        let tab = fzt_automate::tabdir::PopupTab {
            pane: st(&r["pane"]),
            client: st(&r["client"]),
        };
        check(
            "withTab",
            r,
            json!(fzt_automate::tabdir::with_tab(&strs(&r["args"]), &tab)),
            r["out"].clone(),
        );
    }
    for r in &c["firstArgument"] {
        check(
            "firstArgument",
            &r["line"],
            json!(fzt_automate::roles::first_argument(&st(&r["line"]))),
            r["out"].clone(),
        );
    }
    let roles: HashSet<String> = ["tuner", "feed", "bw-grant"]
        .iter()
        .map(|s| s.to_string())
        .collect();
    for r in &c["toolRole"] {
        let (role, ok) = fzt_automate::roles::tool_role(&st(&r["ref"]), &roles);
        check(
            "toolRole",
            &r["ref"],
            json!({"role": role, "ok": ok}),
            json!({"role": r["role"], "ok": r["ok"]}),
        );
    }
    for r in &c["classify"] {
        let it = item_of(&r["item"]);
        let (k, line) =
            fzt_automate::popup::classify(&it, &st(&r["text"]), r["input"].as_bool().unwrap());
        let kind = match k {
            fzt_automate::popup::PickKind::None => 0,
            fzt_automate::popup::PickKind::Url => 1,
            fzt_automate::popup::PickKind::Command => 2,
        };
        check(
            "classify",
            r,
            json!({"kind": kind, "line": line}),
            json!({"kind": r["kind"], "line": r["line"]}),
        );
    }
    for r in &c["graftPalette"] {
        let items = fzt::yaml::load_yaml_from_str(&st(&r["menu"])).unwrap_or_default();
        let got: Vec<Value> = fzt_automate::palette::graft_palette(items, &strs(&r["rows"]))
            .iter()
            .map(item_json)
            .collect();
        check(
            "graftPalette",
            &json!([r["menu"], r["rows"]]),
            json!(got),
            r["items"].clone(),
        );
    }
    for r in &c["parseMenuArgs"] {
        let o = fzt_automate::menu::parse_menu_args(&strs(&r["args"]));
        let got = json!({"title": o.title, "header": o.header, "sync": o.sync_only, "popup": o.popup, "run": o.run_all,
            "version": o.version, "tab": o.tab, "client": o.client, "open": o.open, "closed": fzt_automate::menu::closed_code(&o)});
        let mut want = r.clone();
        want.as_object_mut().unwrap().remove("args");
        check("parseMenuArgs", &r["args"], got, want);
    }
    for r in &c["shortProgramName"] {
        check(
            "shortProgramName",
            &r["path"],
            json!(fzt_automate::builtin_desktop::short_program_name(&st(
                &r["path"]
            ))),
            r["out"].clone(),
        );
    }
    for r in &c["isProgram"] {
        let a = fzt_automate::desktop::StartApp {
            name: st(&r["name"]),
            app_id: st(&r["id"]),
        };
        check(
            "isProgram",
            r,
            json!(fzt_automate::builtin_desktop::is_program(&a)),
            r["out"].clone(),
        );
    }
    for r in &c["windowRowsOf"] {
        let w =
            |h: usize, title: &str, pid: u32, path: &str| fzt_automate::desktop::DesktopWindow {
                handle: h,
                title: title.into(),
                pid,
                process_path: path.into(),
                app_id: String::new(),
            };
        let ws = vec![
            w(10, "Inbox - Chrome", 1, r"C:\x\chrome.exe"),
            w(11, "Other", 2, r"C:\x\chrome.exe"),
            w(12, "Admin\tthing", 3, ""),
            w(13, "obs", 4, r"C:\x\obs64.exe"),
            w(14, "Other", 5, ""),
        ];
        let got: Vec<Value> = fzt_automate::builtin_desktop::window_rows_of(&ws)
            .iter()
            .map(|r| json!({"name": r.name, "description": r.description, "action": r.action}))
            .collect();
        check("windowRowsOf", &json!(""), json!(got), r["rows"].clone());
    }
    for r in &c["parseWindowID"] {
        let got = match fzt_automate::builtin_desktop::parse_window_id(&st(&r["text"])) {
            Ok(h) => json!({"handle": h as u64, "failed": false}),
            Err(e) => json!({"handle": 0, "failed": true, "said": on_screen(e.as_ref())}),
        };
        let mut want = json!({"handle": r["handle"], "failed": r["failed"]});
        if r["failed"].as_bool() == Some(true) {
            want["said"] = r["said"].clone();
        }
        check("parseWindowID", &r["text"], got, want);
    }
    for r in &c["remoteName"] {
        check(
            "remoteName",
            &r["url"],
            json!(fzt_automate::repo_picker::remote_name(&st(&r["url"]))),
            r["out"].clone(),
        );
    }
    for r in &c["claudeProjectKey"] {
        check(
            "claudeProjectKey",
            &r["dir"],
            json!(fzt_automate::repo_picker::claude_project_key(&st(
                &r["dir"]
            ))),
            r["out"].clone(),
        );
    }
    for r in &c["inCheckout"] {
        check(
            "inCheckout",
            r,
            json!(fzt_automate::repo_picker::in_checkout(
                &st(&r["folder"]),
                &st(&r["dir"])
            )),
            r["out"].clone(),
        );
    }
    for r in &c["folderLabel"] {
        check(
            "folderLabel",
            &r["folder"],
            json!(fzt_automate::builtin_claude_resume::folder_label(&st(
                &r["folder"]
            ))),
            r["out"].clone(),
        );
    }
    for r in &c["typedPrompt"] {
        let m: Value = serde_json::from_str(&st(&r["message"])).unwrap();
        check(
            "typedPrompt",
            &r["message"],
            json!(fzt_automate::builtin_claude_resume::typed_prompt(Some(&m))),
            r["out"].clone(),
        );
    }
    for r in &c["renderEntry"] {
        let e: Value = serde_json::from_str(&st(&r["entry"])).unwrap();
        check(
            "renderEntry",
            &r["entry"],
            json!(fzt_automate::builtin_claude_search::render_entry(&e)),
            r["out"].clone(),
        );
    }
    for r in &c["oneLine"] {
        check(
            "oneLine",
            &r["text"],
            json!(fzt_automate::builtin_claude_search::one_line(
                &st(&r["text"]),
                40
            )),
            r["out"].clone(),
        );
    }
    let now = UNIX_EPOCH + Duration::from_secs(1_796_472_000); // 2026-12-05 12:00 UTC
    for r in &c["ago"] {
        let t = now - Duration::from_secs(r["seconds"].as_u64().unwrap());
        check(
            "ago",
            &r["seconds"],
            json!(fzt_automate::builtin_claude_resume::ago(t, now)),
            r["out"].clone(),
        );
    }
    let nanos = |t: SystemTime| t.duration_since(UNIX_EPOCH).unwrap().as_nanos() as i64;
    let repo = |full: &str, name: &str, about: &str, updated: SystemTime| {
        fzt_automate::repo_picker::ForgejoRepo {
            full_name: full.into(),
            name: name.into(),
            about: about.into(),
            mirror: false,
            archived: false,
            updated: nanos(updated),
        }
    };
    let hour = Duration::from_secs(3600);
    let repos = vec![
        repo("ordos/fzt", "fzt", "engine", now - hour),
        repo("romaine-life/b", "B", "", now),
        repo("ordos/c", "c", "", now - 2 * hour),
        repo("x/d", "d", "", now - 2 * hour),
    ];
    let checkouts: HashMap<String, String> = [
        ("fzt", r"D:\repos\fzt"),
        ("c", r"D:\repos\c"),
        ("only", r"D:\repos\only"),
    ]
    .iter()
    .map(|(a, b)| (a.to_string(), b.to_string()))
    .collect();
    let recent: HashMap<String, SystemTime> = [
        ("c".to_string(), now - 5 * hour),
        ("only".to_string(), now - hour),
    ]
    .into_iter()
    .collect();
    let starred: HashMap<String, bool> = [("b".to_string(), true)].into_iter().collect();
    for r in &c["repoChoices"] {
        let listed = r["listed"].as_bool().unwrap();
        let got: Vec<Value> =
            fzt_automate::repo_picker::repo_choices(&repos, &starred, listed, &checkouts, &recent)
                .iter()
                .map(|c| json!({"name": c.name, "describe": c.describe(now)}))
                .collect();
        check("repoChoices", &r["listed"], json!(got), r["rows"].clone());
    }
    struct W(Cause);
    impl std::fmt::Debug for W {
        fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
            write!(f, "w: {}", self.0)
        }
    }
    impl std::fmt::Display for W {
        fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
            write!(f, "w: {}", self.0)
        }
    }
    impl Error for W {
        fn source(&self) -> Option<&(dyn Error + 'static)> {
            Some(self.0.as_ref())
        }
    }
    let auth = |kind: &str| -> Cause {
        Box::new(authclient::AuthError {
            kind: kind.into(),
            reason: String::new(),
            detail: String::new(),
        })
    };
    let errs: HashMap<&str, Cause> = HashMap::from([
        ("failf", failf("plain words")),
        ("fail cause", fail("outer", detail("raw cause"))),
        ("nested", fail("outer", fail("inner", detail("raw")))),
        (
            "told",
            fail("outer", told("program said", detail("exit status 1"))),
        ),
        ("raw", detail("raw only")),
        ("saidOr raw", said_or(detail("raw"), "otherwise")),
        ("saidOr kept", said_or(failf("own"), "otherwise")),
        ("answered", answered("home-hub", 503, b" busy ")),
        ("answered401", answered("x", 401, b"")),
        ("answered404", answered("x", 404, b"")),
        ("answered429", answered("x", 429, b"")),
        ("answered400", answered("x", 400, b"no")),
        ("signIn", sign_in_failed("home-hub", auth("timeout"))),
        ("signInRaw", sign_in_failed("x", detail("y"))),
        ("dup", fail("same", fail("same", detail("z")))),
        ("wrapped", Box::new(W(failf("inner")))),
    ]);
    for r in &c["onScreen"] {
        let e = &errs[st(&r["name"]).as_str()];
        check(
            "onScreen",
            &r["name"],
            json!({"out": on_screen(e.as_ref()), "full": e.to_string()}),
            json!({"out": r["out"], "full": r["full"]}),
        );
    }
    for r in &c["parseOpen"] {
        let payload: Vec<u8> = r["payload"]
            .as_str()
            .map(|_| Vec::new())
            .unwrap_or_default();
        let payload = if payload.is_empty() {
            // encoding/json writes a []byte as base64.
            base64_decode(&st(&r["payload"]))
        } else {
            payload
        };
        let got = match fzt_automate::serve::parse_open(&payload) {
            Ok(q) => {
                json!({"failed": false, "cols": q.cols, "rows": q.rows, "args": q.args, "stdin": String::from_utf8_lossy(&q.stdin), "dir": q.dir})
            }
            Err(_) => json!({"failed": true}),
        };
        let want = if r["failed"].as_bool() == Some(true) {
            json!({"failed": true})
        } else {
            json!({"failed": false, "cols": r["cols"], "rows": r["rows"], "args": r["args"], "stdin": r["stdin"], "dir": r["dir"]})
        };
        check("parseOpen", &r["payload"], got, want);
    }
    for r in &c["rebootRows"] {
        let rows =
            (fzt_automate::builtin_misc::REBOOT.rows.unwrap())(&Default::default(), &[]).unwrap();
        check(
            "rebootRows",
            &json!(""),
            json!({"name": rows[0].name, "action": rows[0].action}),
            json!({"name": r["name"], "action": r["action"]}),
        );
    }
    for r in &c["lightsArgs"] {
        let got = fzt_automate::builtin_net::lights_request(&strs(&r["args"])).is_err();
        check("lightsArgs", &r["args"], json!(got), r["usage"].clone());
    }
    for r in &c["builtinList"] {
        check(
            "builtinList",
            &json!(""),
            json!({"out": fzt_automate::builtins::builtin_list(), "commands": fzt_automate::builtins::commands()}),
            r.clone(),
        );
    }
    for r in &c["workspace"] {
        let dir = std::env::temp_dir().join(format!("fzta-ws-{}", std::process::id()));
        std::fs::create_dir_all(&dir).unwrap();
        let file = dir.join("w.code-workspace");
        std::fs::write(&file, "{\n  \"folders\": [{\"path\": \"D:/anchor\", \"name\": \"a\"}, {\"path\": \"D:\\\\repos\\\\x\"},],\n  \"settings\": {\"z\": 1, \"a\": [1,2,],},\n}\n").unwrap();
        let name = file.to_string_lossy().into_owned();
        let mut w = fzt_automate::builtin_workspace::read_workspace(&name).unwrap();
        w.add_path("D:/repos/y");
        w.add_path("D:\\repos\\x");
        w.write(&name).unwrap();
        let text = std::fs::read_to_string(&file).unwrap();
        let _ = std::fs::remove_dir_all(&dir);
        check(
            "workspace",
            &json!(""),
            json!({"paths": w.paths(), "file": text}),
            r.clone(),
        );
    }
    assert!(
        failed.is_empty(),
        "{} of {count} differ:\n{}",
        failed.len(),
        failed.join("\n")
    );
    eprintln!("{count} recorded answers identical");
}

fn base64_decode(s: &str) -> Vec<u8> {
    let table = b"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    let mut out = Vec::new();
    let (mut buf, mut bits) = (0u32, 0);
    for c in s.bytes().filter(|&c| c != b'=') {
        let v = table.iter().position(|&t| t == c).unwrap() as u32;
        buf = (buf << 6) | v;
        bits += 6;
        if bits >= 8 {
            bits -= 8;
            out.push((buf >> bits) as u8);
        }
    }
    out
}
