# fzt-automate

The at menu, its built-in commands, and program launches. The menu and command
store are described in <https://forgejo.romaine.life/romaine-life/at>.

fzt-automate is C, a component of the ix world (ORD-129, ORD-412). It replaced the Rust crate,
which is in this repository's history up to `065ee31`. The program is `src/*.c` and
`src/fzta.h`, built as one unit, so a `static` name is unique across the files. What the world
calls is `include/fzt_automate.h`: `fzta_run` for `ix fzt-automate ...`, and `fzta_run_as` for a
built-in reached by its own name (`ix lights off`). Its prefix is `fzta_` (the `prefix` file the
house checker reads). Strings are base's `str` and `struct buf`, and failures are `STATUS enum
status` with a `struct fzta_cause`, the chain of what failed (below).

It builds with ix/builder from the components in `uses`: ix/base, ix/platform, ix/language (the
records it shares with the core, resident.proto), ix/sessions (the core it calls: `src/core.c` runs each thing it
needs of the core on the core's thread, through the line its run was given, and waits for it; nothing is asked in a
request, kb ix-is-functions-commands-only-in-the-shell), ix/fzt and ix/fzt-terminal (the menu and the
picker), ix/tui, ix/house (the menu's records), ix/auth-client and ix/netclient (home-hub), ix/claude-call
(claude-search, from its transcripts' records), ix/logline (the failure log), ix/buildinfo (`--version`), and yyjson, by its name on the world's
outside list. CI is pipeline-templates' C suite (the repo's one topic, `ci-c`): clang-tidy,
c-checker, and the tests in `test/` on Windows and Linux, with AddressSanitizer builds of each.

The source files are named for the Rust modules they replace: `handoff.c` is the old
`handoff.rs`, `serve.c` the old `serve.rs`. A few gathered several: `agents.c` holds the Claude
app, the launchers, resume-claude and work-on-app; `repos.c` the repo picker; `workspace.c` the
workspace built-ins; `search.c` claude-search; `misc.c`, `net.c` and `desktop.c` the small
built-ins.

## Commands

Every built-in is also a command typed in any shell under its own name
(`resume-claude`, `windows`): nothing is reachable only through the menu
(FZTA-24). `at-app.json` lists each built-in under `commands`, and `ordos.toml` lists the
same names as the role's own. The program runs the built-in its name says.
`test/core_test.c` checks the built-ins are listed in name order. A built-in that fills a folder
opens the folder as a picker when typed at a prompt, and prints its rows to a pipe.

A built-in that starts a program in this tab restarts the pane as that program when
fzt-automate is the pane's own program (`--run`, the menu's tab, or the native pane ix.exe's entry
started it in, which `fzta_run_in` names). Typed in a shell, it opens the
program as a world tab right after this one. A role or built-in starts natively (-N), in the
world's process (ORD-1050); only an outsider's program gets a terminal. Outside a pane of the world it fails clearly
(ORD-166): no program runs attached to a terminal (`handoff.c`).

The command line: `--sync`, `--main`, `--run`, `--title`, `--header`, `--tab`,
`--window`, `--client`, `--open`, `--version` and `--help`; each built-in by its name and as a
subcommand. Exit codes are 0, 1, 2 (usage) and 130 (cancelled).

## The menu

The menu is fzt-automate's records, `fzt-automate.tree` (`gen/fzta_records/records.proto`, `src/trees.c`): fzt-frontend's
trees, field for field, each keyed by fzt-frontend's id for it. A birth's wad brings them: genesis reads fzt-frontend
outside ix, read only, at wad time, and ix never asks it (kb `absorbed-systems-during-genesis`). The menu is the one tree
whose id ends in `-menu`; an entry that is a `ref` and its labels alone (name, description, tags) is read in as the tree
it names, as fzt-frontend's GET read it: its labels kept, the tree's empty folders left out, a ref to a tree ix hasn't,
back to one it is inside or past ten deep its labels alone.

The menu has no edit or save commands. menu-save changes ix's copy of a tree through `include/fzta_trees.h`
(`fzta_trees_get`, `fzta_trees_put`, as fzt-frontend's JSON), on its version only. A tree changed there is kept, and said,
when a birth or a release brings fzt-frontend's again; one nobody changed in ix is replaced with
fzt-frontend's while fzt-frontend leads. Each PC writes the menu from the records into its cache
(`~\.fzt-automate\menu-cache.yaml`), which the picker reads: `fzt-automate-menu-sync` as ix starts (`--sync`), a sync
each time the main menu opens, on a thread of its own (`popup.c`), and the palette's `sync`; the menu typed in a shell checks
on fzt's timer whether the records make another menu than the cache holds. The main menu shows its cache at once: when the sync
brings another menu it takes the old one's place on screen, unless a key was pressed or it was opened inside a folder; when ix
has no menu of its own yet, or home can't be asked, the title says that this is a copy, from when, and why. An ix with no
menu is no failure: the sync as ix starts says so once, until a menu came (`no_menu_said` in the save). A cache that can't be
read doesn't keep the menu shut. The `windows` folder, which Alt+Tab opens at, is there whatever the menu holds. A sync replaces the cache in one rename, never half
written (AHT-231). `frontend.c` is the cache's side: the sync, the check, and the palette's `sync` and `unload`.

## The menu app

The main menu, in a tab of its own, runs in fzt-automate's menu app (`fzta_menu_app`, `serve.c`), which runs with the
world in its one process: entry's app table starts it with its World. It opens a menu channel on
that World (`lang_channel_menu`), which serves the program the app's World is named for, and
speaks ix/language's resident.proto on it as records, never encoded:
- **In:** ToResident, which carries a menu's start (typed rows, args, size), a typed key, mouse
  or paste, a resize, or a close.
- **Out:** FromResident, which carries a menu's drawing as cell runs, or its exit (code, pick,
  output).

Its run thread waits only in `lang_channel_recv`, the stopping spot at which a move holds it
(ORD-817). Each menu runs on a thread of its own, which takes its input only from the run thread,
draws on a served screen of ix/fzt, and calls the core through the app's line, given it by the run thread. A script's
picker goes the same way: `pick` with fzt's flags runs fzt-terminal's picker on the menu's rows
and answers its pick as a PickerAnswer (the row's id and text). When the channel ends, every menu
ends as cancelled and is waited for; past ten seconds the wait is logged. `test/serve_test.c`
plays the core on a door of its own and drives a menu end to end.

## Actions

A `tool:<name>` that names a role of the world runs that role through the world, in a pane, and only
as an action's program: as any other word, `launch`'s program included, it is refused, so no
program is ever handed the world's own file. Anything else
is a package installed on this PC, a program Nelson uses by hand: `<name>.exe` in
`%ProgramFiles%\packages\<name>\current`, the folder the old at-update laid each package out in and
package-tool still does (`C:\Program Files` when `ProgramFiles` isn't set), and `tool:<name>/<file>`
is another file in that folder. The folder is the whole answer: nothing asks package-tool or reads
its records. A name with no such program fails in one line, `tool:<name> isn't installed here: there
is no <path>`; it never launches an old NAS or Drive copy (`tools.c`, `roles.c`).

There is no shell. A line runs as a program with its arguments (`args.c` splits and quotes them
with no shell). `${NAME}` expands only names on ix/platform's fixed list of variables, and any
other is "not set". An at command not yet moved off PowerShell is a program not on PATH and says
so. Programs the menu starts go through ix/platform's outsider door at the sites c-checker lists:
- `fzta_quick_start`: a quick pick, its output read into the panel.
- `fzta_folder_program`: a command folder's program, its rows read.
- `fzta_git`: git, for gitprune, gitrepo, work-on-app's clone and the
  credential the repo picker reads.
- `fzta_ollama_rows`: `ollama ps`.
- `fzta_tool_start`: an installed tool's program `launch` starts (below), what it prints read and
  let go until it exits.

A program's standard output and error arrive as one stream. A role's output is never read, so a
quick pick or a command folder of `tool:<role>` fails clearly (ORD-166); a takeover of a role
(a tab running it) works, because the world starts it. A Windows app (VS Code, a link, a folder)
is handed to Windows through `fzta_open_outside`.

A desktop program, one with its own window, opens with `launch <name> <program>
[arguments...]`: when the program already has a window it switches to its newest one, and
otherwise it starts the program and returns at once, so it holds no tab and the menu isn't left
waiting. The program is a `tool:` word, a path or a link (`steam://...`). An installed tool's
program starts through the outsider door, its words typed with no shell, and the menu says
`! started <name>`: the `!` every outsider start is shown with (kb claude-acts-through-ix), a
program from outside the world, to be replaced in time. A path or a link is handed to Windows
through `fzta_open_outside`. Power Lines
is `launch 'Power Lines' tool:mgba --script tool:power-lines/strings.lua -C
savegamePath=power-lines tool:power-lines/power-lines.gba`.

The desktop's folders read Windows through ix/platform's outside doors (kb
c-world-outside-doors, ORD-590), each from one function in `desktop.c` that c-checker lists:
`windows` lists every window the taskbar shows but ix's own, on every virtual desktop, the most recent first,
named by its program; `focus` switches to one past Windows' foreground lock; `programs` lists the
Start menu's apps, and `installed-app` switches to an app's window or opens it. Alt+Tab opens the
menu at `windows` (ix/entry's `at-menu-windows`). Elsewhere than Windows they say "this works on
Windows only", as the Rust did.

An entry whose action is `folder:<command>` is a folder its command fills each
time it is opened: a built-in's rows, or a line per row from a program, its
name, then a tab and a description, then a tab and the action a pick runs. A
row whose action is itself `folder:<command>` is a folder the same way, so a
program can list a tree a level at a time (`folders.c`). The sessions role's palette rows are
grafted in as a folder named `tmux` (`palette.c`); a top-level menu entry named `tmux` is that
folder, the one Ctrl+B opens: its entries come first, and the palette's rows join them. Those rows
are the world's own functions (send this tab to a session, reorder it, go to a tab, reload an app and
the like) and the keys that call one; a pick of one is called by the sessions role for the tab the
menu was opened from. The commands aren't there: they are for typing in the shell (kb
ix-is-functions-commands-only-in-the-shell).

`folder:reboot` is restarting the PC behind a confirmation (FZTA-23). The menu's
search reaches every row of the static tree, so a restart entry there would be one
stray Enter away; the folder's one row, "restart now", exists only once the folder is
opened. It runs `shutdown /r /t 0`, the same restart as Start's: any delay would imply
`/f`, closing apps with unsaved work without asking.

An action starting `system:<name>` is a system app: one tab in the `system`
session, not a new tab per pick (TMUX-167). The pick goes to the tab marked
`@<name>-window` wherever it is, moving it into `system` and starting its program
again if it has stopped; with none, it makes the tab. The tab stays when the program ends,
saying so, and Enter starts it again.

## Failures

A failed menu launch or command is logged twice, in the estate's standard line
([logline](https://forgejo.romaine.life/ix/logline), OpenProject AHT-204).

The app's log is where the world has every app's (kb world-owns-every-log),
`%LOCALAPPDATA%\fzt-automate\fzt-automate.log`: an `error` line `command failed` with the entry's
`name` (of a line that was run, or a row picked in a folder of windows, chats, sessions or files, its command alone:
a row's name can be a title of yours), the `directory` it ran in and, when a program
ran, its `exit`. ix keeps these lines for good and `happened` shows them as `fzt-automate`, so what a
program printed never goes there: it can hold a password.

The whole failure is only on this PC, in `~/.fzt-automate/fzt-automate.log` (`fzt-automate.log`
in the platform's config directory elsewhere): the same line with the `error` text, a program's output
in it, and the line as it was run, e.g.
`2026-12-04T09:12:03.512-08:00 pid=4120 error command failed name=lights directory=D:\repos error="lights: nothing was changed: can't reach home-hub: ..."`.
Every menu appends to the same two files, a line per write so simultaneous menus keep
their lines whole; past 1 MiB each moves to `fzt-automate.log.old` beside it. Every field can
hold text from outside the program, so each is masked with logline's `logline_redact` before it
is written. Records limit the name and directory to 16 KiB and the error text to 64 KiB.

What the screen says about a failure is for the person at it, so it is said in this
program's words, never passed through (FZTA-30, `said.c`): the log line above shows
on screen as `lights: nothing was changed: can't reach home-hub (more in
fzt-automate.log)`. A failure is built by `fzta_fail` or `fzta_failf` with what failed under it
as its cause (`fzta_detail` for text that stays in the log), and the screen shows only what the
failures along the chain say: another program's output, an HTTP answer, a process or window ID
stays in the log, which the message points to when something was left out. A service's HTTP
refusal is said as what it means (`home-hub refused this PC's sign-in`, `... is down or
restarting`). Two kinds of output are the program's own message and show as printed: a quick
pick's output, and what a command folder's program writes when it fails, since both are written
for the menu.

The output box stays open when a program cannot start. A program that starts in
a new tab and then fails keeps its pane (`keep failed`). The latest quick pick's
full output remains in `last-output.txt` beside the menu cache.

## Agents

The Claude launchers start the app the sessions role's `@claude-app` names: `claude-harness`, the
terminal harness, a role of the world, started directly and never as a typed shell line (kb
c-world-menu-starts-at-claude). It is read at each launch; an unset or unknown value stops the launch
and says so. Claude Code's own interface isn't run in ix (kb ix-owns-its-claude-outside-is-vanilla). The
past sessions are those of ix's own Claude. `launch-claude` replaces its pane with that app in a repo picked from
the list below; claude-harness shows that list itself (its window with `pick_repo`, ATC-194). Each
starts claude-harness's window as a typed run (`ClaudeHarnessWindow`, SES-1020), never by its name
and words: the pane is respawned holding it, or a tab opens beside this one.
`resume-claude` picks a past session by its name and resumes it in its folder;
`resume-claude <session id>` resumes that one in its folder too, as the picker reads it
(the cwd on its transcript's first user line; ORD-1103). The session set and `tab reopen` resume a session in
claude-harness's window themselves, typed, and run no command. A session whose folder is gone fails as in
the picker; an id this PC has no transcript of starts in this pane's folder, where Claude says it has no such session.

`work-on-app claude|codex [<tab>]` opens a new tab running that agent in the repo of the app
in the tab you came from. That tab is the word the menu adds when it opens the built-in's tab (the tab it is over,
`@N`), else the `@at-origin-tab` option the Ctrl+T chord sets. The menu names its rows for that tab's app: "claude
for this app" reads "claude for <app>" (the tab's name), and "codex for this app" likewise. It reads
what the pane runs from the world's list of running roles and their processes (below its own process first, so an app the at menu started isn't taken for
fzt-automate). A program is known by its repo only where the world records one; with none, the
folder picker opens. A repo this PC hasn't cloned is cloned to `D:\repos`, from ix's own copy of it
(`<ix's home>\git\<owner>\<repo>.git`, which a birth brought: nothing is fetched from Forgejo, kb
`absorbed-systems-during-genesis`); one ix has no copy of says so.

The launchers pick one of the repos ix has a copy of (ix/git's `ixgit_copies`, which a birth brought: nothing is asked of Forgejo), so every PC offers the same ones
(FZTA-17), with this PC's checkouts of any other beside them. The list is
the eight this PC's Claude and Codex sessions ran in last first
(30 days, worktrees included), then the rest by latest change. A pick opens this PC's checkout, found by its origin
remote in `D:\repos`,
else clones into `D:\repos` from ix's copy, as above. A fixed row starts in `D:\repos` itself. When ix's repos can't be
read, the title says why, the full
error goes to the failure log, and the list is this PC's checkouts.

`menu-delete` (`:delete` in the menu) deletes one entry of the menu for good, with those in it: it lists every entry of
every tree, says what goes and what stays, and asks once more, on "No, keep it". The tree is saved without it and no
copy keeps the tree as it was, so its older versions go too (`Forget` in `gen/fzta_records/calls.proto`). A Claude that
runs it is refused.

An ask of ix's home, a delete's too, shows what it waits for, and Escape leaves it. A delete left goes on, but may
not come through (home away, ix ending): its screen says to look again, and a failure is in the logs.

`claude-search` finds past Claude sessions by their words, in claude-call's records of them (their word index,
best first, as ix/search does: the same on every PC). A pick asks what to do: open writes the session from its records
as Markdown and opens it in VS Code at the hit; "delete this for good" and "delete the whole session for good" first
say what goes and what stays, how many lines, and ask once more. Nothing else of ix deletes what was said, and a Claude
that runs claude-search is refused (`fzta_forget`). `workspace`, `workspaces` and `ws-entries` change and list the VS Code workspace `D:\workspace\perpetual.code-workspace`; an edit rewrites only
its folders and keeps its settings in their order. The workspace profiles that lived in the profile
repos went with them (config-into-ix step 3), and `ws-profiles` with them.

## Not ported

- **launch-codex (0 uses) and resume-codex (0 uses).** Codex isn't used any more: fzt-automate's
  failure log records resume-claude 7 times, launch-claude 3 times and these two 0 times, and
  Codex's own session records stop on 2026-11-16. Run, they say they aren't ported (ORD-412).
- **What waits on a door in ix/platform** fails clearly and names ORD-166:
  - fnlock (Windows' HID calls).
  - restart-fzt-picker (stopping processes by name).
  - explore and the folder picker (launch-* given a folder, work-on-app with no app recognized).
  - A program run attached to a terminal outside a pane.
- **Gone with the shell:** AT_SCRIPTS, AT_PICK, ORDOS_PANE and `pwsh -Command`.

Every other difference from the Rust is listed by chunk on ORD-412.
