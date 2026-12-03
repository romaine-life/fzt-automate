// fzt-automate — shell automation tool powered by fzt.
//
// Loads its menu cache from a config directory, presents an interactive tree
// picker, and prints the selected leaf name to stdout. The shell wrapper
// executes it as a function.
//
// Config directory is determined in this order:
//  1. $FZT_CONFIG_DIR if set
//  2. %LOCALAPPDATA%\fzt-automate (Windows)
//  3. $XDG_CONFIG_HOME/fzt-automate (Linux/Mac with XDG)
//  4. $HOME/.config/fzt-automate (fallback)
//
// Usage:
//
//	fzt-automate
//	fzt-automate --title "What would you like to do?"
//	fzt-automate --sync    # pull the menu into the cache, without the picker (renews the token from the TPM key if needed)
//	fzt-automate --run     # the menu as a tab's program (Ctrl+T Ctrl+A): in the
//	                       # world the tab becomes its pick, the not-yet-moved scripts too
//	fzt-automate --popup --window @3 --client /dev/pty0 [--open tmux] < rows
//	                       # the popup at over a tab, run by tmux's display-palette
//	                       # with its rows on stdin: runs picks itself (popup.go);
//	                       # --open tmux/nav/window opens a folder inside a folder;
//	                       # --open windows finds a command folder by its command
//	fzt-automate --serve  # stays running for tmux, which draws the menus it
//	                       # asks for (serve.go)
//	fzt-automate <built-in> [arguments]
//	                       # one of the at commands it runs itself (builtins.go),
//	                       # as a pick would: `fzt-automate lights off 30`
package fztautomate

import (
	"context"
	"errors"
	"fmt"
	"os"
	"os/exec"
	"os/signal"
	"path/filepath"
	"runtime"
	"slices"
	"sort"
	"strconv"
	"strings"

	frontend "github.com/romaine-life/fzt-frontend"
	"github.com/romaine-life/fzt-terminal/tui"
	"github.com/romaine-life/fzt/core"
	"github.com/romaine-life/fzt/render"

	at "forgejo.romaine.life/romaine-life/at-protocol/gen/go"
	selfrole "forgejo.romaine.life/romaine-life/at-protocol/gen/go/self"
)

// configDir returns the directory holding fzt-automate's menu cache and state.
// Honors $FZT_CONFIG_DIR if set, otherwise uses the OS convention.
//
// On Windows, uses %USERPROFILE%\.fzt-automate rather than %LOCALAPPDATA%
// because Windows Terminal (a Store-packaged app) virtualizes LOCALAPPDATA
// for its child processes — files placed there by non-WT processes aren't
// visible to WT-spawned shells. USERPROFILE isn't virtualized.
func configDir() string {
	if d := os.Getenv("FZT_CONFIG_DIR"); d != "" {
		return d
	}
	if runtime.GOOS == "windows" {
		return filepath.Join(os.Getenv("USERPROFILE"), ".fzt-automate")
	}
	if xdg := os.Getenv("XDG_CONFIG_HOME"); xdg != "" {
		return filepath.Join(xdg, "fzt-automate")
	}
	return filepath.Join(os.Getenv("HOME"), ".config", "fzt-automate")
}

// commandName is the name this program was started by, without a folder or
// .exe: fzt-automate, or a built-in's name when it was typed as one.
func commandName(arg0 string) string {
	name := strings.ToLower(filepath.Base(strings.ReplaceAll(arg0, "\\", "/")))
	return strings.TrimSuffix(name, ".exe")
}

// shellOpenArg runs this program as the opener shellOpen starts (Windows).
const shellOpenArg = "--shell-open"

// Role is fzt-automate's role in ordos: the name ordos starts it by.
const Role = "fzt-automate"

// self is how this process starts fzt-automate again (a takeover's built-in,
// the background sync, the Windows opener): its own executable, or, as ordos's
// role, this build's ordos.exe with the role named (asRole).
var self = func() []string { return []string{selfProgram()} }

// asRole makes self this build's ordos.exe with fzt-automate's role (ordos.md
// 2.1): never the name this process was started by, which may be a built-in's
// hard link (resume-claude.exe) that runs that built-in.
func asRole() bool {
	argv, err := selfrole.Role(Role)
	if err != nil {
		fmt.Fprintln(os.Stderr, "fzt-automate:", err)
		return false
	}
	self = func() []string { return slices.Clone(argv) }
	return true
}

// Run is fzt-automate as ordos's role, started as `ordos fzt-automate ...`:
// args are what follows the role's name. It returns the exit code.
func Run(args []string) int {
	setVersion()
	if !asRole() {
		return 1
	}
	return run(args)
}

// RunAs is one of fzt-automate's built-ins started by its own name (a name at
// the world's PATH that leads to ordos: resume-claude, lights): args are what
// follows that name.
func RunAs(name string, args []string) int {
	setVersion()
	if !asRole() {
		return 1
	}
	b, ok := bare(commandName(name))
	if !ok {
		fmt.Fprintf(os.Stderr, "fzt-automate: %s is not one of its commands\n", name)
		return 2
	}
	return runSubcommand(b, args)
}

// Main is fzt-automate as its own program, for the repo's tests and go run:
// argv is the whole command line, its first element the name it was started
// by, which may be a built-in's (resume-claude.exe).
func Main(argv []string) int {
	setVersion()
	if len(argv) > 0 {
		if b, ok := bare(commandName(argv[0])); ok {
			return runSubcommand(b, argv[1:])
		}
		argv = argv[1:]
	}
	return run(argv)
}

// Commands is the name of every built-in reached by its name alone, each a
// name ordos answers to; a prefixed one is reached only as fzt-automate <name>.
func Commands() []string {
	names := make([]string, 0, len(builtins))
	for name := range builtins {
		if _, ok := bare(name); ok {
			names = append(names, name)
		}
	}
	sort.Strings(names)
	return names
}

func run(args []string) int {
	if len(args) > 0 {
		if args[0] == serveArg {
			return serveMain()
		}
		if args[0] == shellOpenArg {
			return shellOpenMain(args[1:])
		}
		if b, ok := builtins[args[0]]; ok {
			return runSubcommand(b, args[1:])
		}
		if args[0] == "--help" || args[0] == "-h" {
			fmt.Print("fzt-automate: the at menu. Its built-in commands:\n\n" + builtinList())
			return 0
		}
	}

	o := parseMenuArgs(args)
	if o.version {
		fmt.Println(render.Version)
		return 0
	}

	cfgDir := configDir()
	if err := os.MkdirAll(cfgDir, 0o755); err != nil {
		fmt.Fprintf(os.Stderr, "fzt-automate: creating config dir %s: %v\n", cfgDir, err)
		return 1
	}

	if o.syncOnly {
		n, version, err := frontend.SyncMenu(cfgDir)
		if err != nil {
			fmt.Fprintf(os.Stderr, "fzt-automate: sync: %v\n", err)
			return 1
		}
		fmt.Printf("synced %d items, menu version %d\n", n, version)
		return 0
	}

	if o.popup || o.runAll {
		addScriptsToPath()
	}
	if o.popup {
		return popupMain(o, cfgDir, menuIO{stdin: os.Stdin, stdout: os.Stdout, stderr: os.Stderr})
	}

	folders := &commandFolders{}
	items, err := loadMenu(filepath.Join(cfgDir, menuCacheFile), o.header, nil, folders)
	if err != nil {
		fmt.Fprintf(os.Stderr, "fzt-automate: %v\n", err)
		return 1
	}
	cfg := menuConfig(o, cfgDir, folders)

	pick, err := tui.Run(items, cfg)
	if err != nil {
		fmt.Fprintf(os.Stderr, "fzt-automate: %v\n", err)
		return 1
	}

	switch {
	case pick.Kind == "cancel":
		return 130
	case pick.Kind == "command" && pick.Output == "unloaded":
		fmt.Fprintln(os.Stderr, "menu cache cleared")
		tui.PauseIfInteractive()
		return 130
	case pick.Kind == "command" && pick.Output == "synced":
		fmt.Fprintln(os.Stderr, "synced — reopen to see menu")
		tui.PauseIfInteractive()
		return 130
	}

	line := pickLine(pick)
	isURL := pick.Item.Action != nil && pick.Item.Action.Type == "url"
	switch {
	case o.runAll && isURL:
		if err := openURL(line); err != nil {
			fmt.Fprintf(os.Stderr, "fzt-automate: %v\n", err)
			return 1
		}
		return 0
	case !isURL && line != "":
		if code, ran := runHere(line, o.runAll); ran {
			return code
		}
	}
	fmt.Println(line)
	return 0
}

// runHere runs a one-shot pick in this terminal when it is a built-in or a
// program, and an at command not yet moved off PowerShell too when scripts is
// set (--run); otherwise that is printed for the at wrapper, as before. In the
// tab it owns (Ctrl+T Ctrl+A) the pick becomes the tab's program; typed in a
// shell, it runs as the shell's, with its environment (FZTA-24, handoff.go).
func runHere(line string, scripts bool) (int, bool) {
	s, err := resolve(line)
	if err != nil {
		fmt.Fprintln(os.Stderr, logFailure("", line, "", fmt.Sprintf("fzt-automate: %v", err)))
		return 1, true
	}
	if s.app != "" {
		if client, err := callerClient(); err == nil {
			return openAppHere(line, client, s), true
		}
	}
	if scripts {
		if pane, mine, err := callerPane(); err == nil && mine {
			return becomePick(line, pane, s), true
		}
	}
	var cmd *exec.Cmd
	switch s.kind {
	case stepBuiltin:
		return runSubcommand(s.b, s.args), true
	case stepScript:
		if !scripts {
			return 0, false
		}
		cmd = scriptCommand(s.line)
		cmd.Env = append(os.Environ(), "AT_PICK=1")
	case stepProgram:
		if cmd, err = programCommand(s.args); err != nil {
			fmt.Fprintln(os.Stderr, logFailure("", line, "", fmt.Sprintf("fzt-automate: %v", err)))
			return 1, true
		}
	}
	cmd.Stdin, cmd.Stdout, cmd.Stderr = os.Stdin, os.Stdout, os.Stderr
	signal.Ignore(os.Interrupt) // Ctrl+C is the pick's to handle
	defer signal.Reset(os.Interrupt)
	if err := cmd.Run(); err != nil {
		message := logFailure("", line, cmd.Dir, fmt.Sprintf("fzt-automate: %v", err))
		var exit *exec.ExitError
		if errors.As(err, &exit) {
			if strings.Contains(message, "\nCouldn't save failure log:") {
				fmt.Fprintln(os.Stderr, message)
			}
			return exit.ExitCode(), true
		}
		fmt.Fprintln(os.Stderr, message)
		return 1, true
	}
	return 0, true
}

// callerClient is the client showing the pane this process runs in; outside
// a pane of the world it is an error.
var callerClient = func() (string, error) {
	ctx, cancel := context.WithTimeout(context.Background(), askTimeout)
	defer cancel()
	name := at.Known(at.Field_FIELD_CLIENT_NAME)
	r, err := world.Query(ctx, &at.Query{Target: at.CallerTarget(), Fields: []*at.FieldRef{name}})
	if err != nil {
		return "", err
	}
	if c := r.Lookup(name).GetText(); c != "" {
		return c, nil
	}
	return "", errors.New("the world didn't say which terminal this is")
}

// openAppHere brings a system app's window to client, the terminal this runs
// in, as the popup does; outside the world the app runs here as a program.
func openAppHere(line, client string, s step) int {
	fail := func(err error) int {
		fmt.Fprintln(os.Stderr, logFailure("", line, "", fmt.Sprintf("fzt-automate: %v", err)))
		return 1
	}
	if err := openSystemSession(); err != nil {
		return fail(err)
	}
	ctx, cancel := context.WithCancel(context.Background())
	defer cancel()
	if _, err := world.NewWindow(ctx, appRequest(client, s)); err != nil {
		return fail(err)
	}
	return 0
}

// becomePick has the world restart the --run tab's pane as the pick, started
// as the popup's takeover starts one in a new tab, and the menu ends. The
// pane's start command is then the pick's, so reload-app and a session-set
// restore bring back the pick, not the menu.
func becomePick(line string, pane uint32, s step) int {
	dir, _ := os.Getwd()
	fail := func(err error) int {
		fmt.Fprintln(os.Stderr, logFailure("", line, dir, fmt.Sprintf("fzt-automate: %v", err)))
		return 1
	}
	if s.kind == stepProgram {
		if _, err := programCommand(s.args); err != nil {
			return fail(err)
		}
	}
	ctx, cancel := context.WithTimeout(context.Background(), askTimeout)
	defer cancel()
	answers, err := world.Batch(ctx, respawnPickRequest(pane, dir, s))
	if err != nil {
		return fail(err)
	}
	// A request the world refuses is answered in its place in the batch, not
	// as the batch's error.
	for _, a := range answers.GetAnswers() {
		if e := a.GetError(); e != nil {
			return fail(&at.WorldError{Kind: e.GetKind(), Message: e.GetMessage()})
		}
	}
	return 0
}

// respawnPickRequest restarts pane as the pick in dir, in one run of the
// sessions role's queue. An at command not yet moved gets what its takeover tab
// gets: AT_PICK, and the mark that brings it back from a restore as a shell.
func respawnPickRequest(pane uint32, dir string, s step) *at.Batch {
	var reqs []*at.Request
	program := &at.Program{Argv: takeoverProgram(s), WorkingDirectory: dir}
	if s.kind == stepScript {
		mark := &at.SetOption{Scope: at.OptionScope_OPTION_SCOPE_PANE, Target: at.PaneTarget(pane), Name: "@session-set-shell", Value: at.TextValue("1")}
		reqs = append(reqs, &at.Request{Request: &at.Request_SetOption{SetOption: mark}})
		program.Environment = map[string]string{"AT_PICK": "1"}
	}
	respawn := &at.RespawnPane{Target: at.PaneTarget(pane), Kill: true, Program: program}
	reqs = append(reqs, &at.Request{Request: &at.Request_RespawnPane{RespawnPane: respawn}})
	return &at.Batch{Requests: reqs}
}

// pickLine is the line the at wrapper runs for a pick: the picked item's
// action (a URL opens in the browser; a command survives renames), else what
// the picker printed for it.
func pickLine(pick tui.Pick) string {
	if pick.Kind == "input" && pick.Item.Input != "" {
		// An entry that declares an input runs with the typed text as its argument.
		_, line := classify(pick.Item, pick.Text, true)
		return line
	}
	if pick.Kind == "select" && pick.Item.Action != nil {
		return pick.Item.Action.Target
	}
	return pick.Output
}

// loadMenu reads the menu cache (none yet is an empty menu), adds tmux's rows
// as the tmux folder, points the command-folder provider at it and puts the
// header row in front.
func loadMenu(cacheFile, header string, tmuxRows []string, folders *commandFolders) ([]core.Item, error) {
	var items []core.Item
	if _, err := os.Stat(cacheFile); err == nil {
		if items, err = core.LoadYAML(cacheFile); err != nil {
			return nil, err
		}
	}
	items = graftTmux(items, tmuxRows)
	// Before the header goes in front: ParentIdx counts from the first menu item.
	folders.reset(items)
	if header != "" {
		items = append([]core.Item{{Fields: strings.Split(header, "\t"), Depth: -1}}, items...)
	}
	return items, nil
}

// readMenuVersion is the menu version saved by the last sync, for conflict
// detection on save.
func readMenuVersion(cfgDir string) int {
	data, err := os.ReadFile(filepath.Join(cfgDir, ".menu-version"))
	if err != nil {
		return 0
	}
	v, _ := strconv.Atoi(strings.TrimSpace(string(data)))
	return v
}

// startFolder is where --open opens the popup: a folder path with its names
// separated by "/" (tmux/window-nav).
func startFolder(open string) []string {
	if open == "" {
		return nil
	}
	return strings.Split(open, "/")
}
