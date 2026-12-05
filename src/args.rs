//! A menu entry's action read as an argument list, with no shell (Go:
//! args.go), and the words in it that name something: `${NAME}`, `tool:`,
//! `tool-config:`.

use crate::said::{Cause, failf};

/// Reads an action as an argument list: words split on spaces, and a quoted
/// stretch ('…' or "…") is one word with the quotes removed. Inside quotes,
/// the quote character twice is one of it, as in PowerShell. Nothing else is
/// special: a backslash is a path separator.
pub fn split_args(line: &str) -> Result<Vec<String>, Cause> {
    let mut args = Vec::new();
    let mut word = String::new();
    let mut in_word = false;
    let mut quote: Option<char> = None;
    let chars: Vec<char> = line.chars().collect();
    let mut i = 0;
    while i < chars.len() {
        let r = chars[i];
        match quote {
            Some(q) => {
                if r == q {
                    if i + 1 < chars.len() && chars[i + 1] == q {
                        word.push(r);
                        i += 2;
                        continue;
                    }
                    quote = None;
                } else {
                    word.push(r);
                }
            }
            None => match r {
                '\'' | '"' => {
                    quote = Some(r);
                    in_word = true;
                }
                ' ' | '\t' => {
                    if in_word {
                        args.push(std::mem::take(&mut word));
                        in_word = false;
                    }
                }
                _ => {
                    word.push(r);
                    in_word = true;
                }
            },
        }
        i += 1;
    }
    if let Some(q) = quote {
        return Err(failf(format!("a {q} quote is never closed")));
    }
    if in_word {
        args.push(word);
    }
    Ok(args)
}

/// Makes text one word for [`split_args`].
pub fn quote_arg(text: &str) -> String {
    if !text.is_empty() && !text.contains([' ', '\t', '\'', '"']) {
        return text.to_string();
    }
    format!("'{}'", text.replace('\'', "''"))
}

/// The action line that [`split_args`] reads back as `args`.
pub fn join_args<S: AsRef<str>>(args: &[S]) -> String {
    args.iter()
        .map(|a| quote_arg(a.as_ref()))
        .collect::<Vec<_>>()
        .join(" ")
}

/// Replaces each `${NAME}`; a lone `$` stays as it is.
pub fn expand_braces(mut s: &str, lookup: &mut dyn FnMut(&str) -> String) -> String {
    let mut b = String::new();
    loop {
        let Some(start) = s.find("${") else {
            b.push_str(s);
            return b;
        };
        let Some(end) = s[start..].find('}') else {
            b.push_str(s);
            return b;
        };
        b.push_str(&s[..start]);
        b.push_str(&lookup(&s[start + 2..start + end]));
        s = &s[start + end + 1..];
    }
}

/// What a word names: `${NAME}` is an environment variable, `tool:<name>` a
/// published tool's program and `tool:<name>/<file>` a file in its current
/// release, `tool-config:<name>` the tool's shared settings folder.
pub fn expand_arg(arg: &str) -> Result<String, Cause> {
    let mut missing = Vec::new();
    let arg = expand_braces(arg, &mut |name| match std::env::var_os(name) {
        Some(v) => v.to_string_lossy().into_owned(),
        None => {
            missing.push(name.to_string());
            String::new()
        }
    });
    if !missing.is_empty() {
        return Err(failf(format!("{} is not set", missing.join(", "))));
    }
    if let Some(name) = arg.strip_prefix("tool-config:") {
        return crate::tools::tool_config_dir(name);
    }
    if let Some(rest) = arg.strip_prefix("tool:") {
        let (name, file) = rest.split_once('/').unwrap_or((rest, ""));
        return crate::tools::tool_path(name, file);
    }
    Ok(arg)
}

/// Expands every word ([`expand_arg`]). A `tool:` reference to a role of
/// this build becomes two words, this build's ordos.exe and the role.
pub fn expand_args(args: &[String]) -> Result<Vec<String>, Cause> {
    let mut out = Vec::with_capacity(args.len());
    let mut roles: Option<std::collections::HashSet<String>> = None;
    for a in args {
        if a.starts_with("tool:") && roles.is_none() {
            roles = Some(crate::roles::build_roles());
        }
        let empty = std::collections::HashSet::new();
        if let Some(words) = crate::roles::role_words(a, roles.as_ref().unwrap_or(&empty))? {
            out.extend(words);
            continue;
        }
        out.push(expand_arg(a)?);
    }
    Ok(out)
}
