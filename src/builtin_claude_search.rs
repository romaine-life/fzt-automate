//! Search every Claude Code session and open the one picked in VS Code at
//! the part that matched (Go: builtin_claude_search.go,
//! builtin_claude_search_local.go; HOMECFG-84, FZT-71). On the PCs the
//! session-index service answers the search as this machine; a work laptop
//! searches only its own sessions.

use std::io::{BufRead, BufReader, Write};
use std::path::{Path, PathBuf};
use std::time::Duration;

use fzt::state::{Config, Item, ItemAction};
use serde_json::Value;

use crate::builtins::{Builtin, Ctx};
use crate::said::{Cause, answered, fail, failf, sign_in_failed};

pub static CLAUDE_SEARCH: Builtin = Builtin {
    usage: "[words]",
    terminal: true,
    run: Some(run_claude_search),
    ..Builtin::new(
        "claude-search",
        "search every past Claude session and open the one picked in VS Code",
    )
};

const TRANSCRIPT_SHARE: &str = r"\\NelsonNAS\claude-transcripts";
const SESSION_INDEX: &str = "https://session-index.home.romaine.life";
const SEARCH_LIMIT: usize = 300;
const SEARCH_TIMEOUT: Duration = Duration::from_secs(90);
const TOOL_LINES: usize = 40;

#[derive(Clone, Debug, Default)]
pub struct SearchHit {
    pub when: gotime::Time,
    pub pc: String,
    pub session: String,
    pub who: String,
    pub text: String,
    pub file: String,
    pub line: i64,
}

#[derive(Debug, Default)]
pub struct SearchResult {
    pub hits: Vec<SearchHit>,
    pub current: gotime::Time,
}

/// Go's url.QueryEscape.
pub fn query_escape(s: &str) -> String {
    let mut out = String::new();
    for b in s.bytes() {
        match b {
            b'A'..=b'Z' | b'a'..=b'z' | b'0'..=b'9' | b'-' | b'_' | b'.' | b'~' => {
                out.push(b as char)
            }
            b' ' => out.push('+'),
            _ => out.push_str(&format!("%{b:02X}")),
        }
    }
    out
}

fn time_of(v: Option<&Value>) -> gotime::Time {
    v.and_then(Value::as_str)
        .and_then(|s| gotime::parse(gotime::RFC3339, s).ok())
        .unwrap_or_default()
}

fn search_archive(token: &str, words: &str) -> Result<SearchResult, Cause> {
    let url = format!(
        "{SESSION_INDEX}/search?limit={SEARCH_LIMIT}&q={}",
        query_escape(words)
    );
    let client = netclient::Client::new(netclient::Options {
        dial: SEARCH_TIMEOUT,
        headers: SEARCH_TIMEOUT,
        idle: SEARCH_TIMEOUT,
        no_retry: true,
        ..Default::default()
    });
    let resp = client
        .send(netclient::Request::get(&url).header("Authorization", &format!("Bearer {token}")))
        .map_err(|e| fail("can't reach the session index", e))?;
    let status = resp.status();
    let body = resp.text().unwrap_or_default();
    if status != 200 {
        return Err(answered(
            "the session index",
            status,
            &body.as_bytes()[..body.len().min(500)],
        ));
    }
    let v: Value = serde_json::from_str(&body)
        .map_err(|e| fail("the session index's answer was unreadable", e))?;
    let hits = v
        .get("hits")
        .and_then(Value::as_array)
        .map(|a| {
            a.iter()
                .map(|h| {
                    let s = |k: &str| h.get(k).and_then(Value::as_str).unwrap_or("").to_string();
                    SearchHit {
                        when: time_of(h.get("when")),
                        pc: s("pc"),
                        session: s("session"),
                        who: s("who"),
                        text: s("text"),
                        file: s("file"),
                        line: h.get("line").and_then(Value::as_i64).unwrap_or(0),
                    }
                })
                .collect()
        })
        .unwrap_or_default();
    Ok(SearchResult {
        hits,
        current: time_of(v.get("current")),
    })
}

/// Text on one line, cut to `width` characters.
pub fn one_line(text: &str, width: usize) -> String {
    let s = text.split_whitespace().collect::<Vec<_>>().join(" ");
    s.chars().take(width).collect()
}

fn session_index_token() -> Result<String, Cause> {
    authclient::home_token("session-index")
        .map(|c| c.token)
        .map_err(|e| sign_in_failed("the session index", e))
}

fn run_claude_search(_: &Ctx, out: &mut dyn Write, args: &[String]) -> Result<String, Cause> {
    let mut words = args.join(" ");
    if words.is_empty() {
        let _ = write!(out, "Search past Claude sessions for: ");
        let _ = out.flush();
        let mut line = String::new();
        let _ = std::io::stdin().lock().read_line(&mut line);
        words = line.trim().to_string();
        if words.is_empty() {
            return Ok(String::new());
        }
    }
    let result = if cfg!(windows) {
        let token = session_index_token()?;
        search_archive(&token, &words)?
    } else {
        search_local(&words)?
    };
    let current = result.current.local().format("2006-01-02 15:04");
    if result.hits.is_empty() {
        return Err(failf(format!(
            "nothing in the archive matches {} (index current at {current})",
            gostrings::strconv::quote(&words)
        )));
    }
    let mut items = vec![Item {
        fields: vec!["When".into(), "PC".into(), "Who".into(), "Match".into()],
        depth: -1,
        ..Default::default()
    }];
    for (i, h) in result.hits.iter().enumerate() {
        items.push(Item {
            fields: vec![
                h.when.local().format("2006-01-02 15:04"),
                h.pc.clone(),
                h.who.clone(),
                one_line(&h.text, 160),
            ],
            parent_idx: -1,
            property_of: -1,
            action: Some(ItemAction {
                kind: "command".into(),
                target: i.to_string(),
            }),
            ..Default::default()
        });
    }
    let cfg = Config {
        border: true,
        hide_palette: true,
        header_lines: 1,
        title: format!(
            "{} matches for {words}, best first (index current at {current})",
            result.hits.len()
        ),
        ..Default::default()
    };
    let pick = fzt::terminal::run(items, cfg, fzt::host::ENGINE_VERSION).map_err(Cause::from)?;
    let Some(action) = pick
        .item
        .as_ref()
        .and_then(|i| i.action.as_ref())
        .filter(|_| pick.kind == "select")
    else {
        return Ok(String::new());
    };
    let picked: usize = action
        .target
        .parse()
        .ok()
        .filter(|&n: &usize| n < result.hits.len())
        .ok_or_else(|| failf("the picker returned a row it wasn't given"))?;
    let target = write_session(&result.hits[picked])?;
    let code = crate::builtin_workspace::code_program();
    std::process::Command::new(&code)
        .args(["-g", &target])
        .spawn()
        .map_err(|e| fail(format!("VS Code didn't open {target}"), e))?;
    Ok(String::new())
}

/// Writes the session holding a hit as readable text and returns
/// "<file>:<line>" for the part that matched.
fn write_session(h: &SearchHit) -> Result<String, Cause> {
    let rel = &h.file;
    let path: PathBuf = if gopath::is_abs(rel) {
        PathBuf::from(rel)
    } else {
        let mut p = PathBuf::from(TRANSCRIPT_SHARE);
        for part in rel.split('/') {
            p.push(part);
        }
        p
    };
    let src = std::fs::File::open(&path).map_err(Cause::from)?;
    let out_path = std::env::temp_dir()
        .join("claude-search")
        .join(format!("{}-{}.md", h.pc, h.session));
    std::fs::create_dir_all(out_path.parent().unwrap()).map_err(Cause::from)?;
    let mut w = std::io::BufWriter::new(std::fs::File::create(&out_path).map_err(Cause::from)?);
    write!(
        w,
        "# Claude session {} on {}\n\n<!-- {rel} -->\n\n",
        h.session, h.pc
    )
    .map_err(Cause::from)?;
    let (mut written, mut jump) = (5usize, 1usize);
    let mut reader = BufReader::new(src);
    let mut buf = Vec::new();
    let mut n = 0i64;
    loop {
        buf.clear();
        if reader.read_until(b'\n', &mut buf).map_err(Cause::from)? == 0 {
            break;
        }
        n += 1;
        if buf.last() == Some(&b'\n') {
            buf.pop();
        }
        if buf.last() == Some(&b'\r') {
            buf.pop();
        }
        if n == h.line {
            jump = written;
        }
        let Ok(entry) = serde_json::from_slice::<Value>(&buf) else {
            continue;
        };
        let text = render_entry(&entry);
        if !text.is_empty() {
            write!(w, "{text}\n\n").map_err(Cause::from)?;
            written += text.matches('\n').count() + 2;
        }
    }
    w.flush().map_err(Cause::from)?;
    Ok(format!("{}:{jump}", out_path.display()))
}

/// encoding/json's MarshalIndent with a one-space indent: keys sorted, and
/// <, >, & and the line separators escaped.
fn go_indent(v: &Value) -> String {
    let sorted = fzt_frontend_sorted(v);
    let mut out = Vec::new();
    let mut ser = serde_json::Serializer::with_formatter(
        &mut out,
        serde_json::ser::PrettyFormatter::with_indent(b" "),
    );
    let _ = serde::Serialize::serialize(&sorted, &mut ser);
    String::from_utf8_lossy(&out)
        .replace('<', "\\u003c")
        .replace('>', "\\u003e")
        .replace('&', "\\u0026")
        .replace('\u{2028}', "\\u2028")
        .replace('\u{2029}', "\\u2029")
}

fn fzt_frontend_sorted(v: &Value) -> Value {
    match v {
        Value::Object(m) => {
            let mut keys: Vec<&String> = m.keys().collect();
            keys.sort();
            let mut out = serde_json::Map::new();
            for k in keys {
                out.insert(k.clone(), fzt_frontend_sorted(&m[k]));
            }
            Value::Object(out)
        }
        Value::Array(a) => Value::Array(a.iter().map(fzt_frontend_sorted).collect()),
        other => other.clone(),
    }
}

fn s(v: Option<&Value>) -> String {
    v.and_then(Value::as_str).unwrap_or("").to_string()
}

/// Readable text for one transcript line, or empty.
pub fn render_entry(entry: &Value) -> String {
    let kind = s(entry.get("type"));
    if kind != "user" && kind != "assistant" {
        return String::new();
    }
    let content = entry.get("message").and_then(|m| m.get("content"));
    let blocks: Vec<Value> = match content {
        Some(Value::String(c)) => vec![serde_json::json!({"type": "text", "text": c})],
        Some(Value::Array(a)) => a.clone(),
        _ => Vec::new(),
    };
    let who = if kind == "assistant" {
        "Claude"
    } else {
        "Nelson"
    };
    let mut parts = Vec::new();
    for b in &blocks {
        if !b.is_object() {
            continue;
        }
        let st = |k: &str| s(b.get(k)).trim().to_string();
        match b.get("type").and_then(Value::as_str) {
            Some("text") => {
                let t = st("text");
                if !t.is_empty() {
                    parts.push(format!("## {who}\n\n{t}"));
                }
            }
            Some("thinking") => {
                let t = st("thinking");
                if !t.is_empty() {
                    parts.push(format!("### thinking\n\n{t}"));
                }
            }
            Some("tool_use") => {
                let input = go_indent(b.get("input").unwrap_or(&Value::Null));
                parts.push(format!("### tool: {}\n\n{input}", st("name")));
            }
            Some("tool_result") => {
                let body = match b.get("content") {
                    Some(Value::String(c)) => c.clone(),
                    Some(Value::Array(a)) => a
                        .iter()
                        .filter(|x| x.is_object())
                        .map(|x| s(x.get("text")))
                        .collect::<Vec<_>>()
                        .join("\n"),
                    _ => String::new(),
                };
                let trimmed = body.trim_end_matches('\n');
                let lines: Vec<&str> = trimmed.split('\n').collect();
                let mut more = String::new();
                let shown = if lines.len() > TOOL_LINES {
                    more = format!("\n... ({} more lines)", lines.len() - TOOL_LINES);
                    &lines[..TOOL_LINES]
                } else {
                    &lines[..]
                };
                parts.push(format!("### result\n\n{}{more}", shown.join("\n")));
            }
            _ => {}
        }
    }
    if parts.is_empty() {
        return String::new();
    }
    format!(
        "<!-- {} -->\n{}",
        s(entry.get("timestamp")),
        parts.join("\n\n")
    )
}

/// This machine's sessions, newest match first: transcript lines whose text
/// holds every word, ignoring case.
fn search_local(words: &str) -> Result<SearchResult, Cause> {
    let mut result = SearchResult {
        hits: Vec::new(),
        current: gotime::Time::now(),
    };
    let want: Vec<String> = words
        .to_lowercase()
        .split_whitespace()
        .map(String::from)
        .collect();
    let host = crate::builtin_misc::hostname().unwrap_or_default();
    let root = Path::new(&std::env::var("HOME").unwrap_or_default())
        .join(".claude")
        .join("projects");
    let mut files = Vec::new();
    if let Ok(dirs) = std::fs::read_dir(&root) {
        for d in dirs.flatten() {
            if let Ok(entries) = std::fs::read_dir(d.path()) {
                for e in entries.flatten() {
                    if e.file_name().to_string_lossy().ends_with(".jsonl") {
                        files.push(e.path());
                    }
                }
            }
        }
    }
    files.sort();
    for file in files {
        if let Ok(hits) = search_transcript(&file, &host, &want) {
            result.hits.extend(hits);
        }
    }
    result
        .hits
        .sort_by_key(|a| std::cmp::Reverse(a.when.unix_nanos()));
    result.hits.truncate(SEARCH_LIMIT);
    Ok(result)
}

fn search_transcript(file: &Path, host: &str, want: &[String]) -> std::io::Result<Vec<SearchHit>> {
    let f = std::fs::File::open(file)?;
    let session = file
        .file_name()
        .map(|n| n.to_string_lossy().trim_end_matches(".jsonl").to_string())
        .unwrap_or_default();
    let mut hits = Vec::new();
    let mut reader = BufReader::new(f);
    let mut buf = Vec::new();
    let mut n = 0i64;
    loop {
        buf.clear();
        if reader.read_until(b'\n', &mut buf)? == 0 {
            break;
        }
        n += 1;
        if buf.last() == Some(&b'\n') {
            buf.pop();
        }
        if buf.last() == Some(&b'\r') {
            buf.pop();
        }
        let lower = String::from_utf8_lossy(&buf).to_lowercase();
        if !want.iter().all(|w| lower.contains(w.as_str())) {
            continue;
        }
        let Ok(entry) = serde_json::from_slice::<Value>(&buf) else {
            continue;
        };
        let text = entry_text(&entry);
        let matched = text.to_lowercase();
        if text.is_empty() || !want.iter().all(|w| matched.contains(w.as_str())) {
            continue;
        }
        let when =
            gotime::parse(gotime::RFC3339_NANO, &s(entry.get("timestamp"))).unwrap_or_default();
        let who = if s(entry.get("type")) == "assistant" {
            "Claude"
        } else {
            "Nelson"
        };
        hits.push(SearchHit {
            when,
            pc: host.into(),
            session: session.clone(),
            who: who.into(),
            text,
            file: file.to_string_lossy().into_owned(),
            line: n,
        });
    }
    Ok(hits)
}

/// The words a person or Claude wrote in one transcript line: its text
/// blocks, not tool calls or results.
fn entry_text(entry: &Value) -> String {
    let kind = s(entry.get("type"));
    if kind != "user" && kind != "assistant" {
        return String::new();
    }
    match entry.get("message").and_then(|m| m.get("content")) {
        Some(Value::String(c)) => c.clone(),
        Some(Value::Array(a)) => a
            .iter()
            .filter(|b| b.get("type").and_then(Value::as_str) == Some("text"))
            .map(|b| s(b.get("text")))
            .collect::<Vec<_>>()
            .join("\n"),
        _ => String::new(),
    }
}
