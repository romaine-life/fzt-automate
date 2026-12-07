//! What the menu says when a sync, a save or a sign-in fails (Go: failure.go;
//! FZTF-5, FZTA-30). The reader is the person at the screen, so the status
//! line says what failed in words of what they were doing ("the menu didn't
//! sync: can't reach the menu service"). What failed underneath is the
//! cause, which goes whole to the log of the app hosting the menu through
//! [`set_on_failure`], never to the screen.

use std::error::Error;
use std::fmt;
use std::sync::Mutex;

/// Any error, as a [`Failure`]'s cause.
pub type Cause = Box<dyn Error + Send + Sync>;

/// An error as the person at the screen reads it: `said`, in this crate's
/// words, and `cause`, what failed under it. Its text is the whole of it,
/// for a log.
#[derive(Debug)]
pub struct Failure {
    pub said: String,
    pub cause: Option<Cause>,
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

/// A failure that says `said` over `cause`.
pub fn fail(said: &str, cause: impl Into<Cause>) -> Cause {
    Box::new(Failure {
        said: said.into(),
        cause: Some(cause.into()),
    })
}

/// A plain error with its text, as Go's errors.New and fmt.Errorf give one.
pub fn plain(text: impl Into<String>) -> Cause {
    text.into().into()
}

/// What a screen shows for `err`: what each [`Failure`] along its chain
/// says, outermost first, joined as a sentence runs into its reason. With no
/// Failure on it at all, it is `otherwise`.
pub fn said(err: &(dyn Error + 'static), otherwise: &str) -> String {
    let mut parts: Vec<String> = Vec::new();
    let mut e: Option<&(dyn Error + 'static)> = Some(err);
    while let Some(cur) = e {
        if let Some(f) = cur.downcast_ref::<Failure>()
            && !f.said.is_empty()
            && parts.last() != Some(&f.said)
        {
            parts.push(f.said.clone());
        }
        e = cur.source();
    }
    if parts.is_empty() {
        otherwise.to_string()
    } else {
        parts.join(": ")
    }
}

type OnFailure = Box<dyn Fn(&str, &(dyn Error + 'static)) + Send + Sync>;

static ON_FAILURE: Mutex<Option<OnFailure>> = Mutex::new(None);

/// Records each failure in full, cause and all, in the log of the app
/// hosting the menu (fzt-automate's failure log); `what` is the action that
/// failed. None records nothing (Go: OnFailure).
pub fn set_on_failure(f: Option<OnFailure>) {
    *ON_FAILURE.lock().unwrap() = f;
}

/// Records `err` through [`set_on_failure`]'s function and gives what the
/// screen shows for it.
pub fn report(what: &str, err: &(dyn Error + 'static)) -> String {
    if let Some(f) = ON_FAILURE.lock().unwrap().as_ref() {
        f(what, err);
    }
    said(err, &format!("{what} failed"))
}

/// Go's http.StatusText for the answers a menu service gives.
fn status_text(status: u16) -> &'static str {
    match status {
        200 => "OK",
        201 => "Created",
        204 => "No Content",
        301 => "Moved Permanently",
        302 => "Found",
        304 => "Not Modified",
        307 => "Temporary Redirect",
        308 => "Permanent Redirect",
        400 => "Bad Request",
        401 => "Unauthorized",
        403 => "Forbidden",
        404 => "Not Found",
        405 => "Method Not Allowed",
        408 => "Request Timeout",
        409 => "Conflict",
        410 => "Gone",
        413 => "Request Entity Too Large",
        415 => "Unsupported Media Type",
        422 => "Unprocessable Entity",
        429 => "Too Many Requests",
        500 => "Internal Server Error",
        501 => "Not Implemented",
        502 => "Bad Gateway",
        503 => "Service Unavailable",
        504 => "Gateway Timeout",
        _ => "",
    }
}

/// The failure when the menu service answers with an error, said as what
/// the answer means for the person; the status goes to the log.
#[doc(hidden)]
pub fn answered(status: u16) -> Cause {
    let said = match status {
        401 | 403 => "the menu service refused this PC's sign-in",
        409 => "the menu changed elsewhere; sync first",
        s if s >= 500 => "the menu service is down or restarting; try again in a minute",
        _ => "the menu service turned the request down",
    };
    fail(
        said,
        plain(format!("HTTP {status} {}", status_text(status))),
    )
}

/// The failure when this PC can't sign in with its machine key, said by what
/// kind of failure it was; auth-client's account goes to the log.
#[doc(hidden)]
pub fn sign_in_failed(err: Cause) -> Cause {
    let mut said = String::from("this PC couldn't sign in to the menu service");
    if let Some(auth) = err.downcast_ref::<authclient::AuthError>() {
        match auth.kind.as_str() {
            "unreachable" | "timeout" => said += ": the sign-in service didn't answer",
            "refused" => said += ": the sign-in service turned this PC down",
            "key" => said += ": this PC's key is locked or missing",
            "unregistered" => said += ": this PC isn't enrolled",
            _ => {}
        }
    }
    fail(&said, err)
}
