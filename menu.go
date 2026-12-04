package main

// The menu as fzt-automate opens it: from its arguments, in the terminal it was
// started in, or on a screen tmux draws when it runs resident (serve.go).

import (
	"fmt"
	"io"
	"os"
	"path/filepath"

	"github.com/gdamore/tcell/v2"
	frontend "github.com/romaine-life/fzt-frontend"
	"github.com/romaine-life/fzt-terminal/tui"
	"github.com/romaine-life/fzt/core"
	"github.com/romaine-life/fzt/render"
)

const menuCacheFile = "menu-cache.yaml"

// menuOptions is how the menu was asked for.
type menuOptions struct {
	title, header        string
	syncOnly, popup      bool
	runAll               bool // --run: the one-shot menu runs every pick itself, scripts and URLs too
	version              bool
	window, client, open string
}

func parseMenuArgs(args []string) menuOptions {
	o := menuOptions{title: "What would you like to do?", header: "Name\tDescription"}
	for i := 0; i < len(args); i++ {
		switch args[i] {
		case "--title", "--header", "--window", "--client", "--open":
			if i+1 < len(args) {
				switch args[i] {
				case "--title":
					o.title = args[i+1]
				case "--header":
					o.header = args[i+1]
				case "--window":
					o.window = args[i+1]
				case "--client":
					o.client = args[i+1]
				case "--open":
					o.open = args[i+1]
				}
				i++
			}
		case "--sync":
			o.syncOnly = true
		case "--popup":
			o.popup = true
		case "--run":
			o.runAll = true
		case "--version":
			o.version = true
		}
	}
	return o
}

// closedCode is the exit status of a menu closed without a pick. The shell
// wrapper's menu gives 130, so the wrapper runs nothing; the --run tab gives 0,
// since tmux opens it with remain-on-exit=failed and a failure would keep the
// tab open as a dead pane instead of closing it (FT-20).
func closedCode(o menuOptions) int {
	if o.runAll {
		return 0
	}
	return 130
}

// addScriptsToPath puts AT_SCRIPTS first on PATH. Started by tmux, not a
// shell, the at commands not yet moved off PowerShell reach PATH through
// AT_SCRIPTS, which tmux holds (set-fzt.ps1).
func addScriptsToPath() {
	if dir := os.Getenv("AT_SCRIPTS"); dir != "" {
		os.Setenv("PATH", dir+string(os.PathListSeparator)+os.Getenv("PATH"))
	}
}

// menuConfig is the menu's fzt configuration.
func menuConfig(o menuOptions, cfgDir string, folders *commandFolders) tui.Config {
	return tui.Config{
		Layout:       "reverse",
		Border:       true,
		Tiered:       true,
		DepthPenalty: 5,
		HeaderLines:  1,
		Nth:          []int{1},
		AcceptNth:    []int{1},
		Title:        o.title,
		TreeMode:     true,
		EnvTags:      []string{"terminal"},
		FrontendName: "automate",
		// Identity for whoami display is the device's registered name: opening
		// the menu never waits on the network.
		FrontendVersion:    render.Version,
		InitialDisplay:     frontend.SignedInEmail(cfgDir),
		Provider:           folders,
		ConfigDir:          cfgDir,
		InitialMenuVersion: readMenuVersion(cfgDir),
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
}

// menuIO is where a popup reads tmux's rows, writes a tmux row's pick and its
// errors, and draws. A nil screen is the terminal fzt-automate runs in; live,
// if set, is given the menu once it is open, so its owner can close it.
type menuIO struct {
	stdin          io.Reader
	stdout, stderr io.Writer
	screen         tcell.Screen
	live           func(*tui.Live)
}

// popupMain is the popup at over a tab (--popup, popup.go), with tmux's rows
// on stdin, and returns its exit code.
func popupMain(o menuOptions, cfgDir string, mio menuIO) int {
	tmuxRows, err := readTmuxRows(mio.stdin)
	if err != nil {
		fmt.Fprintln(mio.stderr, logFailure(cfgDir, "menu", "", fail("the menu couldn't read tmux's rows", err)))
		return 1
	}
	folders := &commandFolders{env: tabEnv(o.window, o.client)}
	cacheFile := filepath.Join(cfgDir, menuCacheFile)
	load := func() ([]core.Item, error) { return loadMenu(cacheFile, o.header, tmuxRows, folders) }
	items, err := load()
	if err != nil {
		fmt.Fprintln(mio.stderr, logFailure(cfgDir, "menu", "", err))
		return 1
	}
	cfg := menuConfig(o, cfgDir, folders)
	cfg.StartFolder = folders.open(startFolder(o.open))
	m := &popupMenu{cfgDir: cfgDir, window: o.window, client: o.client, out: mio.stdout, tabEnv: folders.env, load: func() ([]core.Item, int, error) {
		items, err := load()
		return items, readMenuVersion(cfgDir), err
	}}
	var mark *doneMark
	if o.client != "" {
		mark = newDoneMark(o.client, runTmux)
		m.done = mark.mark
	}
	err = runPopup(m, items, cfg, mio.screen, mio.live)
	if mark != nil {
		mark.close()
	}
	if err != nil {
		fmt.Fprintln(mio.stderr, logFailure(cfgDir, "menu", "", fail("the menu couldn't draw", err)))
		return 1
	}
	return 0
}
