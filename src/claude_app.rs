//! Every Claude launcher (launch-claude, work-on-app claude, resume-claude)
//! starts the app the world's @claude-app names: at-claude, or Claude Code
//! itself (Go: claude_app.go; ATC-6, ATC-7). It is read at each launch.

use at_language::{OptionShow, PaneRespawn, Program};

use crate::handoff::run_in_shell;
use crate::said::{Cause, fail, failf};
use crate::world::{ask, caller_pane, pane_target};

pub const APP_AT_CLAUDE: &str = "at-claude";
pub const APP_CLAUDE_CODE: &str = "claude-code";

/// The world's @claude-app (a global session option), empty when unset.
pub fn claude_app_setting() -> Result<String, Cause> {
    let name = "@claude-app".to_string();
    let opts = ask(|w| {
        w.option_show(OptionShow {
            global: true,
            name: Some(name.clone()),
            quiet: true,
            ..Default::default()
        })
    })
    .map_err(|e| fail("can't ask the world which Claude app to start", e))?;
    for o in opts.options {
        if o.name == name {
            return Ok(match o.value.and_then(|v| v.value) {
                Some(at_language::value::Value::Text(t)) => t,
                _ => String::new(),
            });
        }
    }
    Ok(String::new())
}

/// The world's @claude-app, which must say which app.
pub fn read_claude_app() -> Result<String, Cause> {
    let app = claude_app_setting()?;
    if app.is_empty() {
        return Err(failf(format!(
            "the world's @claude-app doesn't say which Claude app to start: it is {APP_AT_CLAUDE} or {APP_CLAUDE_CODE}"
        )));
    }
    Ok(app)
}

/// The program and arguments that start `app`, continuing `session_id`
/// when set, with Claude in Chrome when `chrome` is.
pub fn claude_argv(app: &str, session_id: &str, chrome: bool) -> Result<Vec<String>, Cause> {
    match app {
        APP_CLAUDE_CODE => {
            let mut argv = vec!["claude".to_string()];
            if !session_id.is_empty() {
                argv.extend(["--resume".into(), session_id.into()]);
            }
            if chrome {
                argv.push("--chrome".into());
            }
            Ok(argv)
        }
        APP_AT_CLAUDE => {
            // at-claude is a role of the world: this build's ordos.exe runs it.
            let mut argv = crate::roles::role_argv("at-claude").map_err(Cause::from)?;
            if !session_id.is_empty() {
                argv.extend(["-resume".into(), session_id.into()]);
            }
            if chrome {
                argv.push("-claude-arg=--chrome".into());
            }
            Ok(argv)
        }
        _ => Err(failf(format!(
            "the world's @claude-app is {app:?}: it can be {APP_AT_CLAUDE} or {APP_CLAUDE_CODE}"
        ))),
    }
}

/// Has the world restart this pane in `dir` as the Claude app @claude-app
/// names, continuing `session_id` when set.
pub fn start_claude(dir: &str, session_id: &str, chrome: bool) -> Result<(), Cause> {
    let app = read_claude_app()?;
    let argv = claude_argv(&app, session_id, chrome)?;
    respawn_as(dir, &app, argv)
}

/// Starts `argv` in `dir` in this tab: the sessions role restarts the pane
/// as it, or, typed in a shell, it runs as the shell's.
pub fn respawn_as(dir: &str, name: &str, argv: Vec<String>) -> Result<(), Cause> {
    respawn_here(
        dir,
        name,
        Program {
            argv,
            working_directory: dir.into(),
            ..Default::default()
        },
    )
}

/// Restarts this pane as `program` when this process is the pane's own
/// program, and otherwise runs its argv as the shell's.
pub fn respawn_here(dir: &str, name: &str, program: Program) -> Result<(), Cause> {
    let (pane, mine) = caller_pane()?;
    if !mine {
        return run_in_shell(dir, name, &program.argv);
    }
    ask(|w| {
        w.pane_respawn(PaneRespawn {
            target: Some(pane_target(pane)),
            kill: true,
            program: Some(program),
        })
    })
    .map_err(|e| fail(format!("the world couldn't start {name} in this tab"), e))
}
