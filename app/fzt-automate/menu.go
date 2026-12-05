package fztautomate

// The menu as fzt-automate opens it: from its arguments, in the terminal it was
// started in, or on a screen the sessions role draws when it runs resident (serve.go).

import (
	"fmt"
	"io"
	"os"
	"path/filepath"

	frontend "forgejo.romaine.life/ordos/fzt-frontend"
	"forgejo.romaine.life/ordos/fzt-terminal/tui"
	"forgejo.romaine.life/ordos/fzt/core"
	"forgejo.romaine.life/ordos/fzt/render"
	"github.com/gdamore/tcell/v2"
)

const menuCacheFile = "menu-cache.yaml"

// menuOptions is how the menu was asked for.
type menuOptions struct {
	title, header     string
	syncOnly, popup   bool
	runAll            bool // --run: the one-shot menu runs every pick itself, scripts and URLs too
	version           bool
	tab, client, open string
}

func parseMenuArgs(args []string) menuOptions {
	o := menuOptions{title: "What would you like to do?", header: "Name\tDescription"}
	for i := 0; i < len(args); i++ {
		switch args[i] {
		case "--title", "--header", "--tab", "--window", "--client", "--open":
			if i+1 < len(args) {
				switch args[i] {
				case "--title":
					o.title = args[i+1]
				case "--header":
					o.header = args[i+1]
				case "--tab", "--window": // --window: the sessions role's spelling before the names phase
					o.tab = args[i+1]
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
// since the world opens it to stay only when its program fails, and a failure
// would keep the tab open as a dead pane instead of closing it (FT-20).
func closedCode(o menuOptions) int {
	if o.runAll {
		return 0
	}
	return 130
}

// addScriptsToPath puts AT_SCRIPTS first on PATH. Started by the sessions role, not a
// shell, the at commands not yet moved off PowerShell reach PATH through
// AT_SCRIPTS, which the sessions role holds (set-fzt.ps1).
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
		// No edit or save commands: the menu changes only through fzt-frontend's API,
		// where a Claude session edits it (HOMECFG-213), since a save commits it and
		// starts home-sync on every PC.
		FrontendCommands: []core.CommandItem{
			{Name: "unload", Description: "Clear local menu cache", Action: "unload"},
			{Name: "sync", Description: "Sync menu from cloud", Action: "sync"},
			{Name: "states", Description: "Toggle state inspector banner (suppresses action execution)", Action: "toggle-states"},
		},
	}
}

// menuIO is where a popup reads the palette's rows, writes a palette row's pick and its
// errors, and draws. A nil screen is the terminal fzt-automate runs in; live,
// if set, is given the menu once it is open, so its owner can close it.
type menuIO struct {
	stdin          io.Reader
	stdout, stderr io.Writer
	screen         tcell.Screen
	live           func(*tui.Live)
	// resident is a menu in fzt-automate --serve, which keeps running after
	// it: its end waits on nothing the world does.
	resident bool
}

// popupMain is the popup at over a tab (--popup, popup.go), with the palette's rows
// on stdin, and returns its exit code.
func popupMain(o menuOptions, cfgDir string, mio menuIO) int {
	paletteRows, err := readPaletteRows(mio.stdin)
	if err != nil {
		fmt.Fprintln(mio.stderr, logFailure(cfgDir, "menu", "", fail("the menu couldn't read the palette's rows", err)))
		return 1
	}
	tab := tabOf(o.tab, o.client)
	folders := &commandFolders{tab: tab}
	cacheFile := filepath.Join(cfgDir, menuCacheFile)
	load := func() ([]core.Item, error) { return loadMenu(cacheFile, o.header, paletteRows, folders) }
	items, err := load()
	if err != nil {
		fmt.Fprintln(mio.stderr, logFailure(cfgDir, "menu", "", err))
		return 1
	}
	cfg := menuConfig(o, cfgDir, folders)
	cfg.StartFolder = folders.open(startFolder(o.open))
	m := &popupMenu{cfgDir: cfgDir, tab: o.tab, client: o.client, out: mio.stdout, tabEnv: func() []string { return tab().env() }, load: func() ([]core.Item, int, error) {
		items, err := load()
		return items, readMenuVersion(cfgDir), err
	}}
	var mark *doneMark
	if o.client != "" {
		mark = newDoneMark(o.client, setOption)
		m.done = mark.mark
	}
	err = runPopup(m, items, cfg, mio.screen, mio.live)
	if mark != nil {
		sent := mark.close()
		if !mio.resident {
			<-sent // this process ends with the menu
		}
	}
	if err != nil {
		fmt.Fprintln(mio.stderr, logFailure(cfgDir, "menu", "", fail("the menu couldn't draw", err)))
		return 1
	}
	return 0
}
