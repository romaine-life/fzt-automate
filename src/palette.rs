//! The sessions role's palette rows grafted into the menu (Go: palette.go).

use std::io::{BufRead, BufReader, Read};

use fzt::ansi::{parse_ansi, strip_ansi};
use fzt::state::{Item, ItemAction};

/// A bookmark saved without a scheme ("photos.google.com") gets https.
pub fn with_scheme(target: &str) -> String {
    let b = target.as_bytes();
    let scheme = !b.is_empty()
        && b[0].is_ascii_alphabetic()
        && b.iter().skip(1).position(|&c| c == b':').is_some_and(|i| {
            b[1..=i]
                .iter()
                .all(|&c| c.is_ascii_alphanumeric() || matches!(c, b'+' | b'.' | b'-'))
        });
    if scheme {
        target.to_string()
    } else {
        format!("https://{target}")
    }
}

/// The folder the sessions role's palette rows are grafted into, and the
/// name of a saved top-level menu entry that is that folder (the strip).
pub const PALETTE_FOLDER: &str = "tmux";
pub const SAVED_PALETTE_FOLDER: &str = "tmux";
/// The action type of a row the sessions role supplied: its target is the
/// row's id, which the sessions role runs on the tab the menu was opened over.
pub const PALETTE_ACTION: &str = "palette";

/// `palette open`'s rows: depth, name, description, the hint of a row that
/// asks for text, id and tags, separated by tabs.
pub fn read_palette_rows(r: &mut dyn Read) -> Result<Vec<String>, String> {
    let mut rows = Vec::new();
    let mut reader = BufReader::new(r);
    let mut buf = Vec::new();
    loop {
        buf.clear();
        let n = reader
            .read_until(b'\n', &mut buf)
            .map_err(|e| e.to_string())?;
        if n == 0 {
            break;
        }
        if buf.last() == Some(&b'\n') {
            buf.pop();
        }
        if buf.len() > 1024 * 1024 {
            return Err("bufio.Scanner: token too long".into());
        }
        let line = String::from_utf8_lossy(&buf);
        let line = line.trim_end_matches('\r');
        if !line.is_empty() {
            rows.push(line.to_string());
        }
    }
    Ok(rows)
}

/// Appends the palette rows to the menu as its palette folder; a top-level
/// entry named [`SAVED_PALETTE_FOLDER`] is that folder, its own entries
/// first. Inside it, search goes by tag.
pub fn graft_palette(mut items: Vec<Item>, rows: &[String]) -> Vec<Item> {
    if rows.is_empty() {
        return items;
    }
    let folder = match items.iter().position(|it| {
        it.parent_idx == -1 && it.name() == SAVED_PALETTE_FOLDER && !it.fields.is_empty()
    }) {
        Some(i) => i,
        None => {
            items.push(Item {
                fields: vec![
                    PALETTE_FOLDER.into(),
                    "Tabs, windows and everything tmux offers".into(),
                ],
                parent_idx: -1,
                path: PALETTE_FOLDER.into(),
                property_of: -1,
                injected: true,
                ..Default::default()
            });
            items.len() - 1
        }
    };
    items[folder].has_children = true;
    items[folder].tag_default = true;
    let mut stack = vec![folder];
    for line in rows {
        let f: Vec<&str> = line.split('\t').collect();
        if f.len() < 5 {
            continue;
        }
        let Ok(depth) = f[0].parse::<usize>() else {
            continue;
        };
        if depth >= stack.len() {
            continue;
        }
        stack.truncate(depth + 1);
        let parent = stack[depth];
        let (fields, styled) = palette_fields(f[1], f[2]);
        let idx = items.len();
        let path = format!("{} › {}", items[parent].path, fields[0]);
        let mut item = Item {
            fields,
            styled_fields: styled,
            depth: depth as isize + 1,
            parent_idx: parent as isize,
            path,
            input: f[3].into(),
            action: Some(ItemAction {
                kind: PALETTE_ACTION.into(),
                target: f[4].into(),
            }),
            property_of: -1,
            injected: true,
            ..Default::default()
        };
        if f.len() > 5 {
            let tags: Vec<String> = f[5]
                .split(|c: char| c == ',' || c.is_whitespace())
                .filter(|t| !t.is_empty())
                .map(String::from)
                .collect();
            item.tags = (!tags.is_empty()).then_some(tags);
        }
        items.push(item);
        items[parent].children.push(idx);
        if parent != folder {
            // A row with rows under it is a sub-menu: entering it is the pick.
            items[parent].has_children = true;
            items[parent].action = None;
            items[parent].input.clear();
        }
        stack.push(idx);
    }
    items
}

/// A row's name and description, the description only if it has one: the
/// plain text for search, and the colours for drawing when it has any.
pub fn palette_fields(name: &str, desc: &str) -> (Vec<String>, Vec<Vec<fzt::ansi::StyledRune>>) {
    let mut raw = vec![name];
    if !desc.is_empty() {
        raw.push(desc);
    }
    let fields: Vec<String> = raw.iter().map(|r| strip_ansi(r)).collect();
    if fields.iter().zip(&raw).all(|(f, r)| f == r) {
        return (fields, Vec::new());
    }
    (fields, raw.iter().map(|r| parse_ansi(r)).collect())
}

/// What `palette open` reads back for a palette row: its id, and the typed
/// text for a row that asks for it.
pub fn palette_pick(item: &Item, text: &str, has_input: bool) -> String {
    let target = item.action.as_ref().map_or("", |a| a.target.as_str());
    if has_input {
        format!("{target}\t{text}")
    } else {
        target.to_string()
    }
}
