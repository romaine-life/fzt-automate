# fzt-automate

The at menu, its built-in commands, and program launches. The menu and command
store are described in <https://forgejo.romaine.life/romaine-life/at>.

Every built-in is also a command typed in any shell under its own name
(`resume-claude`, `windows`): nothing is reachable only through the menu
(FZTA-24). `at-app.json` lists each built-in under `commands`, at-update installs
each name as a link to `fzt-automate.exe` in its `current` folder (on PATH), and
the program runs the built-in its name says. `TestEveryBuiltinIsACommand` fails
when a built-in is missing from that list. A built-in that fills a folder opens
the folder as a picker when typed at a prompt, and prints its rows to a pipe.
Typed in a shell, a built-in that starts a program (Claude, Codex) runs it as
the shell's, with the shell's environment. In a tab fzt-automate owns, the
sessions role restarts the tab as the program instead (`handoff.go`).

fzt-automate is Rust since ATT-139: the crate `fzt-automate` at the repo root, on the
Rust fzt (ordos/fzt `rust/`) and fzt-terminal's crate (the picker the resident runs for a
script's `pick`). The menu's sync, save and sign-in against fzt-frontend's API are the
`frontend` module (`src/frontend/`), which fzt-frontend's own crate held until ORD-80
brought it here, its one user. In the world it is
ordos's fzt-automate role (`ordos.toml`): `fzt_automate::run`, and `fzt_automate::run_as`
for a built-in reached by its own name. The file names below are the Go's; each is a
module of the same name under `src/` (`handoff.go` is `src/handoff.rs`, `serve.go`
`src/serve.rs`). `tests/compare.rs` replays the last Go release's answers (v0.1.255,
recorded by `testdata/compare/record.sh` into `tests/data/go.json`), and
`tests/frontend_compare.rs` the Go fzt-frontend package's (`tests/data/frontend_cases.json`);
`tests/serve.rs` drives the resident's frames end to end.

CI runs on [Forgejo](https://forgejo.romaine.life/ordos/fzt-automate/actions), from
pipeline-templates' `rust` and `release` suites (PIPT-12): pull requests run rustfmt and
the tests on Windows, and each merge cuts the next `v0.1.N` as a module tag, which ordos
links. The release is buildinfo's stamp; a local build reports `dev`.

After the Forgejo release has all three assets, CI starts home-sync on every
PC. It verifies the signed Windows binary and switches the managed installation
at `C:\Program Files\at-home\fzt-automate\current`. Existing terminals use that
stable path immediately. The manual `publish.ps1` was retired by HOMECFG-110.

In ordos (ATT-55) a `tool:<name>` that names a role of the build fzt-automate runs from
(its `roles.json`), or `tool:<app>/<role>.exe`, runs that role from the build's own
`ordos.exe` with the role first, never an installed copy (`roles.go`). Anything else is
an app past the world's fence (fzt-picker, mGBA), found as below. work-on-app knows a
role in a tab by its process, from the world's list of running roles.

On Windows a `tool:<name>` action runs an app at-update installs:
`C:\Program Files\at-home\<name>\current\<entry>`, where `<entry>` is the
program `at-update list` names for it (AU-11; at-update's record is its own
store, which nothing else reads); `tool:<name>/<file>` is another file in that
folder. So a new app needs only its release to launch from the menu, and this
repo keeps no list of tools: a test launches one its code
has never heard of (HOMECFG-213). A tool missing from the list or from its
folder reports an error; it never launches an old NAS or Drive copy.

The menu has no edit or save commands. It changes only through
fzt-frontend's API, where a Claude session edits it. Each PC brings its copy
(`~\.fzt-automate\menu-cache.yaml`) up to fzt-frontend's tree itself: the
`fzt-automate-menu-sync` task (`--sync`, at logon and resume, from `at-app.json`)
and a sync each time the menu opens, run inside the resident menu program (`--serve`),
which keeps running after the menu closes, so an edit shows by the next open. A sync
replaces the cache in one rename, never half written (AHT-231).

The popup menu runs in a fzt-automate that stays running (`--serve`, `serve.go`,
FZTA-25): the sessions role starts it once, with no console, sends it each menu over its
standard input and output, and draws what it sends in the popup, so a menu opens
without a program starting for it (60 to 200 ms each time before). Each menu
there runs as `--popup` would, on a screen of its own; `serve.go` describes the
frames. A script's picker goes the same way: the sessions role's `picker open` asks for
`pick` with fzt's flags, which runs fzt-terminal's picker with the script's rows,
its folder for relative paths, and its pick and exit code back, as fzt.exe did. When a release replaces the installed program, the running one tells
the sessions role once no menu is open, and it starts the new one. Its output is the
sessions role's pipe, so anything else it would print is dropped; a menu that panics is
recorded in the failure log.

A desktop program, one with its own window, opens with `launch <name> <program>
[arguments...]`: it switches to the program's window if one is open, else starts
it and returns at once, so it holds no tab and the menu isn't left waiting. The
program is a `tool:` word, a path or a link (`steam://...`); a window matches by
its program's path (through a tool's `current` folder link too), else by its
title or its program's own description being `<name>`. Power Lines is
`launch 'Power Lines' tool:mgba --script tool:power-lines/strings.lua -C
savegamePath=power-lines tool:power-lines/power-lines.gba`. Windows' installed-apps
list plays no part, except in the `programs` folder, which lists that list; its
rows open through `installed-app`.

An entry whose action is `folder:<command>` is a folder its command fills each
time it is opened: a built-in's rows, or a line per row from a program, its
name, then a tab and a description, then a tab and the action a pick runs. A
row whose action is itself `folder:<command>` is a folder the same way, so a
program can list a tree a level at a time (the strip: `strip`, its follow-ups,
one follow-up, its commands). In the popup the program gets the tab the popup
is over as `ORDOS_PANE`, its active pane, and so does a quick pick's
program, so a command it runs with no target acts on that tab. A command folder's rows exist only once it is opened, except the
open windows': the `windows` built-in is `searched`, so the menu lists that
folder afresh each time a search starts at the top (fzt's
`SearchedProvider`), and typing a program's name finds its window. The alt-tab
folder sits above `open` in the menu, so the window wins the tie with the
program's own entry and Enter switches to it rather than starting another
(FT-19). Listing the windows takes about 15 ms in the background; the menu
opens as fast as before. The sessions role's palette rows are grafted in as a folder
named `tmux` (its name now is Nelson's to say, ORD-23); a top-level menu entry
named `tmux` is that folder, the one Ctrl+B opens: its entries come first, and
the palette's rows join them.

`folder:reboot` is restarting the PC behind a confirmation (FZTA-23). The menu's
search reaches every row of the static tree, so a restart entry there would be one
stray Enter away; the folder's one row, "restart now", exists only once the folder is
opened. It runs `shutdown /r /t 0`, the same restart as Start's: any delay would imply
`/f`, closing apps with unsaved work without asking. The session set comes back
at the next sign-in.

Failed menu launches and commands are logged to `~/.fzt-automate/fzt-automate.log`
on Windows, or `fzt-automate.log` in the platform's config directory elsewhere
(`FZT_CONFIG_DIR` overrides it), in the estate's standard line
([logline](https://forgejo.romaine.life/ordos/logline), OpenProject AHT-204): an
`error` line `command failed` with the entry's `name`, the `directory` it ran in
and the `error` text as fields, e.g.
`2026-12-04T09:12:03.512-08:00 pid=4120 error command failed name=lights directory=D:\repos error="lights: nothing was changed: can't reach home-hub: Put \"https://home-hub.home.romaine.life/living-room\": dial tcp: i/o timeout"`.
Every menu appends to the one file, a line per write so simultaneous menus keep
their lines whole; past 1 MiB it moves to `fzt-automate.log.old`. Every field can
hold text from outside the program (an action line with arguments typed at run time,
a failed command's output), so each is masked with logline's `Redact` before it is
written: credentials (URL parameters, auth headers, `PASSWORD=`-style and JSON fields,
`BW_SESSION`, secret flags, passwords in URLs, JWTs, GitHub and OpenBao tokens) become
`***`. Records limit the name and directory to 16 KiB and the error text to 64 KiB.

What the screen says about a failure is for the person at it, so it is said in this
program's words, never passed through (FZTA-30, `said.go`): the log line above shows
on screen as `lights: nothing was changed: can't reach home-hub (more in
fzt-automate.log)`. An error the program makes is a failure, built by `fail` or `failf`
with what failed under it as its cause, and the screen shows only what the failures
along an error's chain say: a Go error, another program's output (tmux's, git's,
Windows'), an HTTP answer, a process or window ID stays in the log, which the message
points to when something was left out. A service's HTTP refusal is said as what it
means (`home-hub refused this PC's sign-in`, `... is down or restarting`), and a
failed machine sign-in by its kind. Two kinds of output are the program's own message
and show as printed: a quick pick's output, and what a command folder's program writes
to standard error when it fails, since both are written for the menu. A test reads
the source so `errors.New`, `fmt.Errorf`, `err.Error()` and printing an error value
appear nowhere else.

The output box stays open when a program cannot start. A program that starts in
a new tab and then fails keeps its pane through `remain-on-exit=failed`;
the sessions role also records its exit in its own error history. The latest quick pick's
full output remains in `last-output.txt` beside the menu cache.

An action starting `system:<name>` is a system app: one tab in the `system`
session, not a new tab per pick (TMUX-167). The pick goes to the tab marked
`@<name>-window` wherever it is, moving it into `system` and starting its program
again if it has stopped; with none, it makes the tab (`tab new -M`).
The tab stays when the program ends, saying so, and Enter starts it again
(`remain-on-exit relaunch`). A missing `system` session is made first by the home
config's `system-session`. A system app runs a program, not a built-in or an at
command still on PowerShell.

`launch-opencode` picks a repo (below) and replaces its pane with
OpenCode, using the Anthropic API login in `~/.local/share/opencode/auth.json`
(`XDG_DATA_HOME` overrides the data directory). Home-sync provisions the current
`@opencode/cli` npm package, login and Claude model. On Windows the built-in starts
the package's executable directly, bypassing npm's command shim. Missing installs
or API logins report an error before the picker; a failed launch keeps its tab.
`launch-claude` and its subscription billing remain the default.

The Claude launchers start the app the sessions role's `@claude-app` names: `at-claude`, the
terminal harness, or `claude-code`, Claude Code itself (ATC-6, ATC-7); the home
profile's `tmux/windows.conf` sets it. It is read at each launch, so a change there
takes effect at the next one; an unset or unknown value stops the launch and says so. `launch-claude`
replaces its pane with that app in a repo picked from the list below. at-claude
shows that list itself (ATC-194): `launch-claude` starts `at-claude -pick-repo` in
`D:\repos` at once, so the session's avatars are dealt while the list loads; for
Claude Code, and for `launch-claude <folder>`, the picker is this program's. `resume-claude` picks a past session
by its name and resumes it in its folder; `resume-claude <session id> [--chrome]`
resumes that one in this pane's folder, with Claude in Chrome connected when asked,
for the sessions role's session restore, `tab reopen` and `claude-relaunch-with-chrome`.

`work-on-app claude|codex` opens a new tab running that agent in the repo of the app
in the tab you came from, so you don't need to remember which repo holds it. It
reads what the pane runs (below its own process first, so an app the at menu
started isn't taken for fzt-automate), then `machine/state.json`: `tools` for what home-sync
installs, `appRepos` for the rest. A repo this PC hasn't cloned is cloned to
`D:\repos`; a tab with no recognized app gets a folder picker that says so.

`launch-codex` picks a repo (below) and starts the native Codex executable
in the tab, using the user's existing Codex login. `resume-codex` opens Codex's
session picker across all folders. Both retain failed launches for inspection.
Both use `--no-daemon` so Codex's lifecycle hooks inherit the launching
pane's environment and can register the session and generate its tab name.
Already-running sessions retain their existing runtime; inspect and repair any
missing pane registration separately when changing the launcher.
The popup menu uses Codex's reported folder for actions launched over its tab.

The launchers pick a repo from Forgejo, so every PC offers the same ones
(FZTA-17). The list is the repos starred on Forgejo (star one on its page to pin
it), then the eight this PC's Claude and interactive Codex sessions ran in last
(30 days, worktrees included), then the rest by latest change; mirrors and
archived repos are left out. A pick opens this PC's checkout, found by its origin
remote in `D:\repos` or the shell-config and profile checkouts home-sync keeps,
else clones into `D:\repos`. Two fixed rows start in `D:\repos` itself or open
the folder browser; a launcher given a folder (`launch-claude <folder>`) opens
the browser there, as before. Forgejo is read with the token git holds for it,
never prompting; when it can't be read, the title says why, the full error goes
to the failure log, and the list is this PC's checkouts.
