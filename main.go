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
//	fzt-automate --run     # the menu as a tab's program (Ctrl+T Ctrl+A): in tmux
//	                       # the tab becomes its pick, the not-yet-moved scripts too
//	fzt-automate --popup --window @3 --client /dev/pty0 [--open tmux] < rows
//	                       # the popup at over a tab, run by tmux's display-palette
//	                       # with its rows on stdin: runs picks itself (popup.go);
//	                       # --open tmux/nav/window opens a folder inside a folder;
//	                       # --open windows finds a command folder by its command
//	fzt-automate <built-in> [arguments]
//	                       # one of the at commands it runs itself (builtins.go),
//	                       # as a pick would: `fzt-automate lights off 30`
package main

import (
	"errors"
	"fmt"
	"os"
	"os/exec"
	"os/signal"
	"path/filepath"
	"runtime"
	"strconv"
	"strings"

	frontend "github.com/romaine-life/fzt-frontend"
	"github.com/romaine-life/fzt-terminal/tui"
	"github.com/romaine-life/fzt/core"
	"github.com/romaine-life/fzt/render"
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

func main() {
	// Typed as one of its commands (resume-claude.exe, a link at-update makes to
	// this program for each built-in at-app.json lists): that built-in.
	if b, ok := builtins[commandName(os.Args[0])]; ok {
		os.Exit(runSubcommand(b, os.Args[1:]))
	}
	if len(os.Args) > 1 {
		if os.Args[1] == shellOpenArg {
			os.Exit(shellOpenMain(os.Args[2:]))
		}
		if b, ok := builtins[os.Args[1]]; ok {
			os.Exit(runSubcommand(b, os.Args[2:]))
		}
		if os.Args[1] == "--help" || os.Args[1] == "-h" {
			fmt.Print("fzt-automate: the at menu. Its built-in commands:\n\n" + builtinList())
			os.Exit(0)
		}
	}

	title := "What would you like to do?"
	header := "Name\tDescription"
	syncOnly := false
	popup := false
	runAll := false // --run: the one-shot menu runs every pick itself, scripts and URLs too
	var window, client, open string

	args := os.Args[1:]
	for i := 0; i < len(args); i++ {
		switch args[i] {
		case "--title":
			if i+1 < len(args) {
				title = args[i+1]
				i++
			}
		case "--header":
			if i+1 < len(args) {
				header = args[i+1]
				i++
			}
		case "--sync":
			syncOnly = true
		case "--popup":
			popup = true
		case "--run":
			runAll = true
		case "--window", "--client", "--open":
			if i+1 < len(args) {
				switch args[i] {
				case "--window":
					window = args[i+1]
				case "--client":
					client = args[i+1]
				case "--open":
					open = args[i+1]
				}
				i++
			}
		case "--version":
			fmt.Println(render.Version)
			os.Exit(0)
		}
	}

	cfgDir := configDir()
	if err := os.MkdirAll(cfgDir, 0o755); err != nil {
		fmt.Fprintf(os.Stderr, "fzt-automate: creating config dir %s: %v\n", cfgDir, err)
		os.Exit(1)
	}
	cacheFile := filepath.Join(cfgDir, "menu-cache.yaml")

	if syncOnly {
		n, version, err := frontend.SyncMenu(cfgDir)
		if err != nil {
			fmt.Fprintf(os.Stderr, "fzt-automate: sync: %v\n", err)
			os.Exit(1)
		}
		fmt.Printf("synced %d items, menu version %d\n", n, version)
		os.Exit(0)
	}

	var tmuxRows []string
	if popup {
		rows, err := readTmuxRows(os.Stdin)
		if err != nil {
			fmt.Fprintf(os.Stderr, "fzt-automate: reading tmux's rows: %v\n", err)
			os.Exit(1)
		}
		tmuxRows = rows
	}
	if popup || runAll {
		// Started by tmux, not a shell: the at commands not yet moved off
		// PowerShell reach PATH through AT_SCRIPTS, which tmux holds (set-fzt.ps1).
		if dir := os.Getenv("AT_SCRIPTS"); dir != "" {
			os.Setenv("PATH", dir+string(os.PathListSeparator)+os.Getenv("PATH"))
		}
	}

	folders := &commandFolders{}
	if popup {
		folders.env = tabEnv(window, client)
	}
	load := func() ([]core.Item, error) { return loadMenu(cacheFile, header, tmuxRows, folders) }
	items, err := load()
	if err != nil {
		fmt.Fprintf(os.Stderr, "fzt-automate: %v\n", err)
		os.Exit(1)
	}

	// Identity for whoami display is the device's registered name: opening the
	// menu never waits on the network.
	identity := frontend.SignedInEmail(cfgDir)

	menuVersion := readMenuVersion(cfgDir)

	cfg := tui.Config{
		Layout:             "reverse",
		Border:             true,
		Tiered:             true,
		DepthPenalty:       5,
		HeaderLines:        1,
		Nth:                []int{1},
		AcceptNth:          []int{1},
		Title:              title,
		TreeMode:           true,
		EnvTags:            []string{"terminal"},
		FrontendName:       "automate",
		FrontendVersion:    render.Version,
		InitialDisplay:     identity,
		Provider:           folders,
		ConfigDir:          cfgDir,
		InitialMenuVersion: menuVersion,
		UpdateRepo:         "romaine-life/fzt-automate",
		UpdateAssetPrefix:  "fzt-automate",
		UpdateBinaryName:   "fzt-automate",
		// No edit or save commands: the menu changes only through fzt-frontend's API,
		// where a Claude session edits it (HOMECFG-213), since a save commits it and
		// starts home-sync on every PC.
		FrontendCommands: []core.CommandItem{
			{Name: "unload", Description: "Clear local menu cache", Action: "unload"},
			{Name: "sync", Description: "Sync menu from cloud", Action: "sync"},
			{Name: "update", Description: "Update fzt-automate to latest release", Action: "update"},
			{Name: "states", Description: "Toggle state inspector banner (suppresses action execution)", Action: "toggle-states"},
		},
	}

	if popup {
		cfg.StartFolder = folders.open(startFolder(open))
		m := &popupMenu{cfgDir: cfgDir, window: window, client: client, out: os.Stdout, tabEnv: folders.env, load: func() ([]core.Item, int, error) {
			items, err := load()
			return items, readMenuVersion(cfgDir), err
		}}
		var mark *doneMark
		if client != "" {
			mark = newDoneMark(client, runTmux)
			m.done = mark.mark
		}
		err := runPopup(m, items, cfg)
		if mark != nil {
			mark.close()
		}
		if err != nil {
			fmt.Fprintf(os.Stderr, "fzt-automate: %v\n", err)
			os.Exit(1)
		}
		return
	}

	pick, err := tui.Run(items, cfg)
	if err != nil {
		fmt.Fprintf(os.Stderr, "fzt-automate: %v\n", err)
		os.Exit(1)
	}

	switch {
	case pick.Kind == "cancel":
		os.Exit(130)
	case pick.Kind == "command" && pick.Output == "unloaded":
		fmt.Fprintln(os.Stderr, "menu cache cleared")
		tui.PauseIfInteractive()
		os.Exit(130)
	case pick.Kind == "command" && pick.Output == "synced":
		fmt.Fprintln(os.Stderr, "synced — reopen to see menu")
		tui.PauseIfInteractive()
		os.Exit(130)
	}

	line := pickLine(pick)
	isURL := pick.Item.Action != nil && pick.Item.Action.Type == "url"
	switch {
	case runAll && isURL:
		if err := openURL(line); err != nil {
			fmt.Fprintf(os.Stderr, "fzt-automate: %v\n", err)
			os.Exit(1)
		}
		return
	case !isURL && line != "":
		if code, ran := runHere(line, runAll); ran {
			os.Exit(code)
		}
	}
	fmt.Println(line)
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
	if s.app != "" && os.Getenv("TMUX") != "" {
		return openAppHere(line, s), true
	}
	if pane := os.Getenv("TMUX_PANE"); scripts && pane != "" && paneIsMine(pane) {
		return becomePick(line, pane, s), true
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

// openAppHere brings a system app's window to this terminal's tmux client,
// as the popup does; outside tmux the app runs here as a program.
func openAppHere(line string, s step) int {
	fail := func(err error) int {
		fmt.Fprintln(os.Stderr, logFailure("", line, "", fmt.Sprintf("fzt-automate: %v", err)))
		return 1
	}
	client, err := exec.Command("tmux", "display-message", "-p", "#{client_name}").Output()
	if err != nil {
		return fail(fmt.Errorf("tmux didn't say which terminal this is: %w", err))
	}
	if err := openSystemSession(); err != nil {
		return fail(err)
	}
	cmd := exec.Command("tmux", appArgs(strings.TrimSpace(string(client)), s)...)
	if out, err := cmd.CombinedOutput(); err != nil {
		if text := strings.TrimSpace(string(out)); text != "" {
			return fail(errors.New(text))
		}
		return fail(err)
	}
	return 0
}

// becomePick has tmux restart the --run tab's pane as the pick, started as the
// popup's takeover starts one in a new tab, and the menu ends. The pane's start
// command is then the pick's, so reload-app and a session-set restore bring back
// the pick, not the menu.
func becomePick(line, pane string, s step) int {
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
	if out, err := exec.Command("tmux", respawnPickArgs(pane, dir, s)...).CombinedOutput(); err != nil {
		if text := strings.TrimSpace(string(out)); text != "" {
			return fail(errors.New(text))
		}
		return fail(err)
	}
	return 0
}

// respawnPickArgs builds the tmux command that restarts pane as the pick in
// dir. An at command not yet moved gets what its takeover tab gets: AT_PICK,
// and the mark that brings it back from a restore as a shell.
func respawnPickArgs(pane, dir string, s step) []string {
	var args []string
	if s.kind == stepScript {
		args = []string{"set-option", "-p", "-t", pane, "@session-set-shell", "1", ";"}
	}
	args = append(args, "respawn-pane", "-k", "-t", pane)
	if dir != "" {
		args = append(args, "-c", dir)
	}
	if s.kind == stepScript {
		args = append(args, "-e", "AT_PICK=1")
	}
	return append(args, tmuxProgram(takeoverProgram(s))...)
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
