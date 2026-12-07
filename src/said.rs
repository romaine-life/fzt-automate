//! What the at menu says when something fails (Go: said.go and
//! failure_log.go; FZTA-30). The reader is the person at the screen, so a
//! failure is said in this program's words, about what they were doing:
//! "lights: can't reach home-hub". What failed underneath (another
//! program's output, an HTTP answer, a process ID) is for the log, where it
//! goes in full with the failure; it never reaches the screen.

use std::error::Error;
use std::fmt;
use std::path::Path;

/// Any error.
pub type Cause = Box<dyn Error + Send + Sync>;

/// An error as the person at the screen reads it: `said`, in this program's
/// words, and `cause`, what failed under it, which only the log gets.
#[derive(Debug)]
pub struct Failure {
    pub said: String,
    pub cause: Option<Cause>,
    /// `said` is a program's own message to the person (a quick pick's
    /// output, a folder program's complaint), and the cause only its exit:
    /// the screen shows it as the whole message, without pointing at the log.
    pub own: bool,
}

impl fmt::Display for Failure {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        match &self.cause {
            None => f.write_str(&self.said),
            Some(c) => write!(f, "{}: {c}", self.said),
        }
    }
}

impl Error for Failure {
    fn source(&self) -> Option<&(dyn Error + 'static)> {
        self.cause.as_deref().map(|c| c as &(dyn Error + 'static))
    }
}

/// A failure said in this program's words, with what failed under it.
pub fn fail(said: impl Into<String>, cause: impl Into<Cause>) -> Cause {
    Box::new(Failure {
        said: said.into(),
        cause: Some(cause.into()),
        own: false,
    })
}

/// A failure said in this program's words, with nothing under it.
pub fn failf(said: impl Into<String>) -> Cause {
    Box::new(Failure {
        said: said.into(),
        cause: None,
        own: false,
    })
}

/// A failure a program said itself: `text` is its own message to the
/// person, `cause` its exit.
pub fn told(text: impl Into<String>, cause: impl Into<Cause>) -> Cause {
    Box::new(Failure {
        said: text.into(),
        cause: Some(cause.into()),
        own: true,
    })
}

/// What failed under a failure, for the log only.
pub fn detail(text: impl Into<String>) -> Cause {
    text.into().into()
}

/// The cause when a program run underneath failed: its name, its error, and
/// what it printed, for the log.
pub fn ran_failed(program: &str, err: &dyn fmt::Display, output: &[u8]) -> Cause {
    let text = String::from_utf8_lossy(output);
    let text = text.trim();
    if text.is_empty() {
        detail(format!("{program}: {err}"))
    } else {
        detail(format!("{program}: {err}: {text}"))
    }
}

/// Go's http.StatusText for the answers our services give.
pub fn status_text(status: u16) -> &'static str {
    match status {
        200 => "OK",
        201 => "Created",
        204 => "No Content",
        301 => "Moved Permanently",
        302 => "Found",
        304 => "Not Modified",
        400 => "Bad Request",
        401 => "Unauthorized",
        403 => "Forbidden",
        404 => "Not Found",
        405 => "Method Not Allowed",
        408 => "Request Timeout",
        409 => "Conflict",
        422 => "Unprocessable Entity",
        429 => "Too Many Requests",
        500 => "Internal Server Error",
        502 => "Bad Gateway",
        503 => "Service Unavailable",
        504 => "Gateway Timeout",
        _ => "",
    }
}

/// The failure when a service answers an HTTP request with an error, said as
/// what the answer means for the person; its status and body go to the log.
pub fn answered(service: &str, status: u16, body: &[u8]) -> Cause {
    let said = match status {
        401 | 403 => format!("{service} refused this PC's sign-in"),
        404 => format!("{service} doesn't have it"),
        429 => format!("{service} is busy; try again in a minute"),
        s if s >= 500 => format!("{service} is down or restarting; try again in a minute"),
        _ => format!("{service} turned the request down"),
    };
    let mut cause = format!("HTTP {status} {}", status_text(status));
    let text = String::from_utf8_lossy(body);
    if !text.trim().is_empty() {
        cause = format!("{cause}: {}", text.trim());
    }
    fail(said, detail(cause))
}

/// The failure when this PC can't sign in to `service` with its machine key.
pub fn sign_in_failed(service: &str, err: Cause) -> Cause {
    let mut said = format!("this PC couldn't sign in to {service}");
    if let Some(auth) = err.downcast_ref::<authclient::AuthError>() {
        match auth.kind.as_str() {
            "unreachable" | "timeout" => said += ": the sign-in service didn't answer",
            "refused" => said += ": the sign-in service turned this PC down",
            "key" => said += ": this PC's key is locked or missing",
            "unregistered" => said += ": this PC isn't enrolled",
            _ => {}
        }
    }
    fail(said, err)
}

/// The failure log's file name: the log the world hands fzt-automate's role is named so, and
/// without the launcher (a test, a run outside the world) it is this file in the config
/// directory.
pub const FAILURE_LOG_NAME: &str = "fzt-automate.log";

/// The failure log: the one ordos.exe handed fzt-automate's role (kb world-owns-every-log),
/// else [`FAILURE_LOG_NAME`] in the config directory `dir`.
pub fn failure_log(dir: &str) -> logline::Logger {
    match logline::handed() {
        Some(handed) => logline::Logger::open_file(handed),
        None => logline::Logger::open_file(Path::new(dir).join(FAILURE_LOG_NAME)),
    }
}

/// Ends a screen message whose detail is only in the log.
pub fn log_pointer() -> String {
    format!(" (more in {FAILURE_LOG_NAME})")
}

/// The text the screen shows for `err`: what each failure along its chain
/// says, outermost first, joined as one sentence runs into its reason, and
/// a pointer to the log when something was left out.
pub fn on_screen(err: &(dyn Error + 'static)) -> String {
    let mut parts: Vec<String> = Vec::new();
    let mut dropped = false;
    let mut e: Option<&(dyn Error + 'static)> = Some(err);
    while let Some(cur) = e {
        if let Some(f) = cur.downcast_ref::<Failure>() {
            if !f.said.is_empty() && parts.last() != Some(&f.said) {
                parts.push(f.said.clone());
            }
            if f.own {
                dropped = false;
                break;
            }
            dropped = f
                .cause
                .as_ref()
                .is_some_and(|c| c.downcast_ref::<Failure>().is_none());
        }
        e = cur.source();
    }
    if parts.is_empty() {
        parts = vec!["something failed".into()];
        dropped = true;
    }
    let mut text = parts.join(": ");
    if dropped {
        text += &log_pointer();
    }
    text
}

/// Whether anything on `err`'s chain is a failure.
pub fn has_failure(err: &(dyn Error + 'static)) -> bool {
    let mut e: Option<&(dyn Error + 'static)> = Some(err);
    while let Some(cur) = e {
        if cur.downcast_ref::<Failure>().is_some() {
            return true;
        }
        e = cur.source();
    }
    false
}

/// `err` with `otherwise` said for it when nothing on its chain is.
pub fn said_or(err: Cause, otherwise: &str) -> Cause {
    if has_failure(err.as_ref()) {
        err
    } else {
        fail(otherwise, err)
    }
}

/// Text with its credentials masked, cut past `n` bytes.
pub fn masked(text: &str, n: usize) -> String {
    let text = logline::redact(text);
    if text.len() > n {
        let mut cut = n;
        while !text.is_char_boundary(cut) {
            cut -= 1;
        }
        format!("{} [truncated]", &text[..cut])
    } else {
        text
    }
}

/// Records a failed launch or command in `dir`'s failure log (the config
/// folder when empty) and returns what the screen shows for it. `name` is
/// the entry, `cwd` the folder it ran in (this process's when empty).
pub fn log_failure(dir: &str, name: &str, cwd: &str, err: &(dyn Error + 'static)) -> String {
    let dir = if dir.is_empty() {
        crate::config_dir()
    } else {
        dir.into()
    };
    let cwd = if cwd.is_empty() {
        std::env::current_dir()
            .map(|d| d.to_string_lossy().into_owned())
            .unwrap_or_default()
    } else {
        cwd.to_string()
    };
    let (name, cwd, full) = (
        masked(name, 16 * 1024),
        masked(&cwd, 16 * 1024),
        masked(&err.to_string(), 64 * 1024),
    );
    failure_log(&dir).error(
        "command failed",
        &[("name", &name), ("directory", &cwd), ("error", &full)],
    );
    on_screen(err)
}
