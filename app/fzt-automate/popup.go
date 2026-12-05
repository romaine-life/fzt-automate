package fztautomate

// The popup at (--popup): the menu as a popup over the tab you're on, opened
// by the sessions role's palette open (Win+backtick at the root, Ctrl+B inside the
// palette folder; SHELL-247). It stays open until you close it, or until Win summons
// at-terminal while it rests on a success (ATT-45). A quick pick runs in
// the background with its result in the panel above the search box; a
// takeover opens as a new tab right after yours, and the popup closes once
// the sessions role has switched to it; a row from the palette folder goes back to
// the sessions role,
// which runs it on your tab once the popup has closed.

import (
	"bytes"
	"context"
	"encoding/json"
	"errors"
	"fmt"
	"io"
	"os"
	"os/exec"
	"path/filepath"
	"strings"
	"sync"
	"time"

	"forgejo.romaine.life/ordos/fzt-terminal/tui"
	"forgejo.romaine.life/ordos/fzt/core"
	at "forgejo.romaine.life/ordos/language/gen/go"
	"github.com/gdamore/tcell/v2"
)

// pickKind is what a pick is before its action is resolved.
type pickKind int

const (
	pickNone    pickKind = iota // nothing to run (a folder, an informational row)
	pickURL                     // opened by the desktop, from here
	pickCommand                 // an action line: a built-in, a program, or an at command not yet moved
)

// classify gives the URL or the action line a pick runs. text is what was
// typed for an entry that declares an input; it is added as one argument.
func classify(item core.Item, text string, hasInput bool) (pickKind, string) {
	if item.Action != nil && item.Action.Type == "url" {
		return pickURL, item.Action.Target
	}
	line := ""
	switch {
	case item.Action != nil && item.Action.Target != "":
		line = item.Action.Target
	case item.Action == nil && !item.HasChildren && len(item.Fields) > 0:
		// A leaf with no action or url runs by its name (romaine-life/at README).
		line = item.Fields[0]
	}
	if line == "" || strings.HasPrefix(line, folderPrefix) {
		return pickNone, ""
	}
	if hasInput {
		// Quoted the same way for an action line and for PowerShell.
		line += " " + "'" + strings.ReplaceAll(text, "'", "''") + "'"
	}
	return pickCommand, line
}

// isTakeover says whether a resolved pick opens as its own tab. A built-in
// knows whether it talks to the person; a program or an at command not yet
// moved is a takeover unless its entry is marked quick, so nothing lands in
// the three-line panel by accident. A system app always opens in its tab.
func isTakeover(s step, item core.Item) bool {
	if s.app != "" {
		return true
	}
	if s.kind == stepBuiltin {
		return s.b.terminal
	}
	return !item.Quick
}

func itemName(item core.Item) string {
	if len(item.Fields) > 0 {
		return item.Fields[0]
	}
	return "command"
}

// liveMenu is the part of *tui.Live the popup uses; tests stand in for it.
type liveMenu interface {
	Update(func(*core.State))
	Reload([]core.Item)
	OnAbort(func())
	Close()
}

// popupMenu is the state the popup keeps between picks.
type popupMenu struct {
	cfgDir   string
	load     func() ([]core.Item, int, error) // the menu and its version, as a fresh start reads them
	overruns map[string]bool
	tab      string    // the tab the popup is over (@3)
	client   string    // the terminal showing it
	out      io.Writer // where a palette row's pick goes back to palette open
	// tabEnv is what a quick program or command adds to its environment: the tab
	// the popup is over as ORDOS_PANE, as a folder's program gets it (popupTab
	// in tabdir.go). Nil adds nothing.
	tabEnv func() []string
	// done says whether the panel rests on a success (ATT-45): told true with a
	// green result, false with anything else. Nil records nothing.
	done func(bool)
}

const (
	overrunsFile   = "overruns.json"
	lastOutputFile = "last-output.txt"
)

// runPopup runs the popup on screen, or the terminal when it is nil; opened,
// if set, is given the menu once it is open.
func runPopup(m *popupMenu, items []core.Item, cfg tui.Config, screen tcell.Screen, opened func(*tui.Live)) error {
	m.overruns = map[string]bool{}
	if data, err := os.ReadFile(filepath.Join(m.cfgDir, overrunsFile)); err == nil {
		_ = json.Unmarshal(data, &m.overruns)
	}
	cfg.ShowPanel = true
	setup := func(live *tui.Live) {
		live.OnInput(func() { m.markDone(false) })
		live.Update(func(s *core.State) { s.Overruns = m.overruns })
		if opened != nil {
			opened(live)
		}
	}
	onPick := func(p tui.Pick, live *tui.Live) { m.onPick(p, live) }
	if screen != nil {
		return tui.RunLoopOn(screen, items, cfg, setup, onPick)
	}
	return tui.RunLoop(items, cfg, setup, onPick)
}

func (m *popupMenu) onPick(p tui.Pick, live liveMenu) {
	switch p.Kind {
	case "cancel":
		live.Close()
		return
	case "command":
		m.onCommand(p.Output, live)
		return
	case "select", "input":
	default:
		return
	}
	if a := p.Item.Action; a != nil && a.Type == paletteAction {
		fmt.Fprintln(m.out, palettePick(p.Item, p.Text, p.Kind == "input"))
		live.Close()
		return
	}
	kind, line := classify(p.Item, p.Text, p.Kind == "input")
	name := itemName(p.Item)
	switch kind {
	case pickURL:
		if err := openURL(line); err != nil {
			text := logFailure(m.cfgDir, name, "", fail(name+" didn't open", err))
			m.showPanel(live, text, core.PanelFailed)
			return
		}
		m.showPanel(live, "opened "+name, core.PanelOK)
	case pickCommand:
		s, err := resolve(line)
		if err != nil {
			text := logFailure(m.cfgDir, name, "", fail(name+" can't run", err))
			m.showPanel(live, text, core.PanelFailed)
			return
		}
		s.dir = tabFolder(m.tab)
		if isTakeover(s, p.Item) {
			m.runTakeover(name, s, live)
		} else {
			m.runQuick(p.Item, name, line, s, live)
		}
	}
}

// onCommand handles the `:` palette results that end a one-shot menu.
func (m *popupMenu) onCommand(action string, live liveMenu) {
	switch action {
	case "synced", "unloaded":
		items, version, err := m.load()
		if err != nil {
			m.showPanel(live, logFailure(m.cfgDir, "menu reload", "", fail("the menu didn't reload", err)), core.PanelFailed)
			return
		}
		live.Reload(items)
		live.Update(func(s *core.State) { s.MenuVersion = version })
		msg := "menu synced"
		if action == "unloaded" {
			msg = "menu cache cleared"
		}
		m.showPanel(live, msg, core.PanelOK)
	}
}

// job is a quick pick or a takeover's request while it runs: wait ends with
// its verdict, stop ends it early.
type job struct {
	wait func() error
	stop func()
}

func startCmd(cmd *exec.Cmd) (job, error) {
	if err := cmd.Start(); err != nil {
		return job{}, err
	}
	return job{wait: cmd.Wait, stop: func() { _ = cmd.Process.Kill() }}, nil
}

// runQuick runs a quick pick in the background, the menu frozen until it
// ends. Escape stops it. A built-in runs here and returns its sentence; a
// program's exit code is the verdict and its output the panel's text. The
// panel shows three lines, and the full output goes to the last-output file.
func (m *popupMenu) runQuick(item core.Item, name, line string, s step, live liveMenu) {
	var out bytes.Buffer
	var resultText string
	var start func() (job, error)
	switch s.kind {
	case stepBuiltin:
		start = func() (job, error) {
			ctx, cancel := context.WithCancel(withDir(context.Background(), s.dir))
			done := make(chan error, 1)
			go func() {
				text, err := s.b.run(ctx, &out, s.args)
				resultText = text
				done <- err
			}()
			return job{wait: func() error { defer cancel(); return <-done }, stop: cancel}, nil
		}
	default:
		start = func() (job, error) {
			var cmd *exec.Cmd
			if s.kind == stepScript {
				cmd = scriptCommand(s.line)
				cmd.Env = append(os.Environ(), "AT_PICK=1")
			} else {
				var err error
				if cmd, err = programCommand(s.args); err != nil {
					return job{}, err
				}
			}
			if m.tabEnv != nil {
				if env := m.tabEnv(); len(env) > 0 {
					if cmd.Env == nil {
						cmd.Env = os.Environ()
					}
					cmd.Env = append(cmd.Env, env...)
				}
			}
			cmd.Dir = s.dir
			cmd.Stdout = &out
			cmd.Stderr = &out
			return startCmd(cmd)
		}
	}
	m.runFrozen(start, "running "+name+"…", name, live, func(err error, stopped bool) (string, int, error) {
		written := strings.TrimSpace(out.String())
		full := strings.TrimSpace(written + "\n" + resultText)
		var exit *exec.ExitError
		switch {
		case stopped:
			m.saveLastOutput(line, full)
			return "stopped " + name, core.PanelFailed, nil
		case s.kind == stepBuiltin && err != nil:
			// What a built-in wrote as it went is its own message; its error shows
			// only what it says in this program's words.
			failed := saidOr(err, name+" failed")
			m.saveLastOutput(line, strings.TrimSpace(written+"\n"+inFull(failed)))
			if written != "" {
				return "", core.PanelFailed, told(written+"\n"+onScreen(failed), failed)
			}
			return "", core.PanelFailed, failed
		case errors.As(err, &exit):
			// A quick program's output is its message to the person: a quick entry
			// prints a sentence for this panel, so it shows as printed.
			m.saveLastOutput(line, full)
			if full == "" {
				return "", core.PanelFailed, fail(name+" failed without saying why", err)
			}
			return "", core.PanelFailed, told(full, err)
		case err != nil:
			m.saveLastOutput(line, full)
			return "", core.PanelFailed, fail(name+" failed", err)
		}
		m.saveLastOutput(line, full)
		if full == "" {
			return name + " done", core.PanelOK, nil
		}
		return full, core.PanelOK, nil
	}, item.Path, s.dir, nil)
}

// runTakeover opens the pick as a new tab right after the one the popup is
// over. The world creates it in the background and switches to it once its program
// has drawn (the sessions role's `tab new -W`, FZT-64), so the screen never
// shows a blank pane; until then the menu is frozen with the panel saying so,
// and Escape stops waiting, leaving the tab where it is. Once the world has
// switched, the popup closes.
func (m *popupMenu) runTakeover(name string, s step, live liveMenu) {
	req, err := takeoverRequest(m.tab, m.client, s)
	if err != nil {
		text := logFailure(m.cfgDir, name, s.dir, fail(name+" can't open", err))
		m.showPanel(live, text, core.PanelFailed)
		return
	}
	where := "after yours"
	if s.app != "" {
		where = "in " + systemSession
	}
	m.runFrozen(func() (job, error) {
		if s.app != "" {
			if err := openSystemSession(); err != nil {
				return job{}, err
			}
		}
		return startTabNew(req), nil
	}, "starting "+name+"…", name, live, func(err error, stopped bool) (string, int, error) {
		switch {
		case stopped:
			return "stopped waiting for " + name + "; its tab is " + where, core.PanelFailed, nil
		case err != nil:
			return "", core.PanelFailed, fail("the world couldn't open "+name, err)
		}
		return "opened " + name, core.PanelOK, nil
	}, "", s.dir, func(err error, stopped bool) {
		if err == nil && !stopped {
			live.Close()
		}
	})
}

// startTabNew sends req; the world answers once the tab has drawn and
// the client has switched to it (background_for). Stopping it stops waiting
// for that answer: the tab is still made.
var startTabNew = func(req *at.TabNew) job {
	ctx, cancel := context.WithCancel(context.Background())
	done := make(chan error, 1)
	go func() {
		_, err := world.TabNew(ctx, req)
		done <- err
	}()
	return job{wait: func() error { defer cancel(); return <-done }, stop: cancel}
}

// runFrozen runs a job with the menu frozen and the panel showing running.
// Escape stops it. When it ends, result gives the panel's text and style, or
// the failure, which is logged and shows as it says (logFailure); path, when set, is the entry whose overrun mark the result updates.
// done, when set, runs once the panel shows the result.
func (m *popupMenu) runFrozen(start func() (job, error), running, name string, live liveMenu, result func(err error, stopped bool) (string, int, error), path, dir string, done func(err error, stopped bool)) {
	live.Update(func(s *core.State) {
		s.Freeze()
		s.SetPanel(running, core.PanelRunning)
	})
	m.markDone(false)
	j, err := start()
	if err != nil {
		text := logFailure(m.cfgDir, name, dir, fail(name+" didn't start", err))
		live.Update(func(s *core.State) {
			s.SetPanel(text, core.PanelFailed)
			s.Unfreeze()
		})
		m.markDone(false)
		return
	}
	stopped := make(chan struct{}, 1)
	live.OnAbort(func() {
		select {
		case stopped <- struct{}{}:
		default:
		}
		j.stop()
	})
	go func() {
		err := j.wait()
		live.OnAbort(nil)
		wasStopped := false
		select {
		case <-stopped:
			wasStopped = true
		default:
		}
		text, style, failed := result(err, wasStopped)
		if failed != nil {
			text = logFailure(m.cfgDir, name, dir, failed)
		}
		live.Update(func(s *core.State) {
			s.SetPanel(text, style)
			if path != "" {
				m.markOverrun(path, s.Panel.Clipped)
			}
			s.Overruns = m.overruns
			s.Unfreeze()
		})
		m.markDone(style == core.PanelOK)
		if done != nil {
			done(err, wasStopped)
		}
	}()
}

func (m *popupMenu) saveLastOutput(line, output string) {
	body := fmt.Sprintf("%s\n%s\n\n%s", line, time.Now().Format(time.RFC3339), output)
	_ = os.WriteFile(filepath.Join(m.cfgDir, lastOutputFile), []byte(body), 0o644)
}

// markOverrun records whether an entry's last run printed past the panel, so
// its row stays marked until it is fixed or moved to the takeover side.
func (m *popupMenu) markOverrun(path string, clipped bool) {
	if m.overruns[path] == clipped {
		return
	}
	if clipped {
		m.overruns[path] = true
	} else {
		delete(m.overruns, path)
	}
	if data, err := json.Marshal(m.overruns); err == nil {
		_ = os.WriteFile(filepath.Join(m.cfgDir, overrunsFile), data, 0o644)
	}
}

// takeoverProgram is what a takeover tab runs. A built-in that talks to the
// person runs as this fzt-automate's subcommand; a program runs as itself. An
// at command not yet moved runs as before: in a shell with the profile,
// closing with it when it succeeds and dropping to a prompt when it fails.
func takeoverProgram(s step) []string {
	switch s.kind {
	case stepBuiltin:
		return append(append(self(), s.b.name), s.args...)
	case stepScript:
		return []string{powershell(), "-NoLogo", "-NoExit", "-Command",
			s.line + "; if ($? -and -not $LASTEXITCODE) { exit }"}
	}
	return s.args
}

// takeoverRequest is the request that opens a takeover after tab, for the
// client showing it: made in the background, and the client switched to it
// once its program has drawn (the sessions role's `tab new -W`, FZT-64). A tab whose
// program fails stays open with its output (keep failed, which holds from the
// moment the tab is made, before the program can end). An old command's tab
// comes back from a restore as a shell (@session-set-shell): its prompt after a
// failure is a shell, and rerunning it would repeat what it did.
func takeoverRequest(tab, client string, s step) (*at.TabNew, error) {
	if tab == "" || client == "" {
		return nil, failf("the world didn't say which tab the menu is over")
	}
	if s.app != "" {
		return appRequest(client, s), nil
	}
	target, err := parseTab(tab)
	if err != nil {
		return nil, err
	}
	program := &at.Program{Argv: takeoverProgram(s), WorkingDirectory: s.dir, Keep: at.Keep_KEEP_FAILED}
	req := &at.TabNew{Detached: true, After: true, Target: target, BackgroundFor: at.ClientTarget(client), Program: program}
	switch s.kind {
	case stepScript:
		program.Environment = map[string]string{"AT_PICK": "1"}
		req.Options = map[string]string{"@session-set-shell": "1"}
	case stepBuiltin:
		req.Options = map[string]string{originTabOption: tab}
	}
	return req, nil
}

// systemSession is the session system apps live in.
const systemSession = "system"

// appRequest is the request that brings a system app's one tab to client
// (the sessions role's `tab new -M`): moved into the system session from wherever it is,
// started again if its program has stopped, or made when there is none. The
// tab stays when its program ends, for any reason, saying so, and Enter
// starts it again (keep relaunch). It keeps its own folder, not the tab's the
// menu was over, since a relaunch starts it there.
func appRequest(client string, s step) *at.TabNew {
	app := s.app
	return &at.TabNew{
		Detached:      true,
		App:           &app,
		Target:        at.SessionNamedTarget(systemSession),
		BackgroundFor: at.ClientTarget(client),
		Program:       &at.Program{Argv: s.args, Keep: at.Keep_KEEP_RELAUNCH},
	}
}

// openSystemSession makes the system session whole: the world makes it, with
// every system tab the programs declare, if it isn't there (SessionSystem,
// gap d of ATT-55).
var openSystemSession = func() error {
	ctx, cancel := context.WithTimeout(context.Background(), askTimeout)
	defer cancel()
	if err := world.SessionSystem(ctx, &at.SessionSystem{}); err != nil {
		return fail("there's no "+systemSession+" session, and the world couldn't make one", err)
	}
	return nil
}

// showPanel puts a result in the panel and records whether it is a success.
func (m *popupMenu) showPanel(live liveMenu, text string, style int) {
	live.Update(func(s *core.State) { s.SetPanel(text, style) })
	m.markDone(style == core.PanelOK)
}

func (m *popupMenu) markDone(ok bool) {
	if m.done != nil {
		m.done(ok)
	}
}

// doneOption is the at server's record of the terminal whose at menu rests on
// a success: a quick pick that exited 0, a link opened, the menu synced. Win's
// summon closes that menu, since nothing in it is left to read; Ctrl+Win leaves
// it (at-tmux at-defaults.c, ATT-45). It names the client, so a menu on one
// terminal never closes another's.
const doneOption = "@at-menu-done"

// doneMark keeps doneOption in step with the popup's panel. Its requests go on
// markRequests, in order, so the menu never waits on the world, and only a
// change reaches them: a key pressed with the mark already clear costs nothing.
// It starts cleared, so a mark left by a popup that was killed never outlives
// the next menu, and it is cleared as the menu ends.
type doneMark struct {
	client string
	send   func(*at.OptionSet) error
	q      *requestQueue

	mu   sync.Mutex
	last bool // what was last asked for
}

func newDoneMark(client string, send func(*at.OptionSet) error) *doneMark {
	d := &doneMark{client: client, send: send, q: markRequests}
	d.ask(false)
	return d
}

func (d *doneMark) ask(ok bool) {
	req := &at.OptionSet{Scope: at.OptionScope_OPTION_SCOPE_SERVER, Name: doneOption, Value: at.UnsetValue()}
	if ok {
		req.Value = at.TextValue(d.client)
	}
	d.q.add(func() { _ = d.send(req) })
}

func (d *doneMark) mark(ok bool) {
	d.mu.Lock()
	same := ok == d.last
	d.last = ok
	d.mu.Unlock()
	if !same {
		d.ask(ok)
	}
}

// close clears the mark as the popup exits; the clear is sent behind what
// was asked before it. It returns at once, so a menu's end never waits on the
// world (a move in progress included, ATT-55): sent reports when the world has
// had every request this menu asked, which a process that exits with the menu
// waits for.
func (d *doneMark) close() (sent <-chan struct{}) {
	d.ask(false)
	return d.q.flushed()
}

// markRequests carries every menu's done-mark requests in this process, one at
// a time in the order they were asked, so a clear from a menu that has closed
// never lands after the next menu's mark.
var markRequests = &requestQueue{}

// requestQueue runs what is added to it one at a time, in order, on its own
// goroutine, started at the first add; add never waits.
type requestQueue struct {
	mu      sync.Mutex
	pending []func()
	running bool
}

func (q *requestQueue) add(f func()) {
	q.mu.Lock()
	q.pending = append(q.pending, f)
	start := !q.running
	q.running = true
	q.mu.Unlock()
	if start {
		go q.run()
	}
}

func (q *requestQueue) run() {
	for {
		q.mu.Lock()
		if len(q.pending) == 0 {
			q.running = false
			q.mu.Unlock()
			return
		}
		f := q.pending[0]
		q.pending = q.pending[1:]
		q.mu.Unlock()
		f()
	}
}

// flushed is closed once everything added before it has run.
func (q *requestQueue) flushed() <-chan struct{} {
	done := make(chan struct{})
	q.add(func() { close(done) })
	return done
}

// setOption sets an option in the world, waiting for it at most askTimeout.
func setOption(req *at.OptionSet) error {
	ctx, cancel := context.WithTimeout(context.Background(), askTimeout)
	defer cancel()
	return world.OptionSet(ctx, req)
}
