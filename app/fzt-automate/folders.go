package fztautomate

import (
	"bytes"
	"context"
	"os"
	"os/exec"
	"path/filepath"
	"sort"
	"strings"
	"sync"

	"forgejo.romaine.life/ordos/fzt/core"
)

// folderPrefix marks a menu item whose children come from a command, run each
// time the folder is entered: action "folder:openwindows" runs openwindows.
// The menu cache drops empty children, so the action is what survives sync.
const folderPrefix = "folder:"

// commandFolders is the tree provider for command folders. Each line the
// command prints is one child: name, then optionally a tab and a description,
// then a tab and the action run when the child is picked. A child whose action
// is itself "folder:<command>" is a folder of that command's lines (TMUX-206).
//
// The menu lists searched folders on goroutines of its own while it keeps
// using the provider, so mu guards the maps.
type commandFolders struct {
	mu       sync.Mutex
	commands map[string]string // folder path, as core.ItemFullPath builds it -> command
	// paths is every menu item's path, lowercased, so open can tell a name it
	// finds from one it must look up by command.
	paths map[string]bool
	// tab, when set, is the tab the popup is over, which a folder's program is
	// told: in its environment (ORDOS_PANE), and as --pane and
	// --client when it is strip's palette (withTab).
	tab func() popupTab
}

// newCommandFolders turns every "folder:" item into a folder with no children
// yet, and returns the provider that fills them. The folder keeps its action,
// so saving the menu keeps it a command folder.
func newCommandFolders(items []core.Item) *commandFolders {
	p := &commandFolders{}
	p.reset(items)
	return p
}

// reset points the provider at a new menu: a long-lived menu keeps one
// provider across reloads.
func (p *commandFolders) reset(items []core.Item) {
	p.mu.Lock()
	defer p.mu.Unlock()
	p.commands = map[string]string{}
	p.paths = map[string]bool{}
	for i := range items {
		p.paths[strings.ToLower(itemPath(items, i))] = true
		a := items[i].Action
		if a == nil || a.Type != "command" || !strings.HasPrefix(a.Target, folderPrefix) {
			continue
		}
		items[i].HasChildren = true
		p.commands[itemPath(items, i)] = strings.TrimPrefix(a.Target, folderPrefix)
	}
}

// open is where --open opens the menu: each name in path is a folder's name, or,
// when no folder at that level has it, the command behind a command folder
// there. A key bound to a folder (Alt+Tab to "windows") names the built-in, so
// the menu's label for it can change (SES-335). A name found neither way stays,
// for the menu to say it has no such folder.
func (p *commandFolders) open(path []string) []string {
	p.mu.Lock()
	defer p.mu.Unlock()
	var out []string
	for _, name := range path {
		parent := filepath.Join(out...)
		if !p.paths[strings.ToLower(filepath.Join(parent, name))] {
			if label, ok := p.labelOf(parent, name); ok {
				name = label
			}
		}
		out = append(out, name)
	}
	return out
}

// labelOf is the name of the command folder directly under parent whose
// command is command, the first by name when several share it. The caller
// holds mu.
func (p *commandFolders) labelOf(parent, command string) (string, bool) {
	var found []string
	for path, c := range p.commands {
		if c != command {
			continue
		}
		if dir := filepath.Dir(path); dir == parent || (parent == "" && dir == ".") {
			found = append(found, filepath.Base(path))
		}
	}
	if len(found) == 0 {
		return "", false
	}
	sort.Strings(found)
	return found[0], true
}

// Volatile: a command folder lists live state (the open windows), so it is
// read again every time it is entered.
func (p *commandFolders) Volatile(parentPath string) bool {
	p.mu.Lock()
	defer p.mu.Unlock()
	_, ok := p.commands[parentPath]
	return ok
}

// SearchedFolders: the command folders whose built-in is searched (the open
// windows), which the menu lists as a search starts, so typing a program's
// name at the top finds its window (FT-19). Any other folder's rows exist only
// once it is opened: the reboot folder's restart must never be one stray
// Enter away from a search.
func (p *commandFolders) SearchedFolders() []string {
	p.mu.Lock()
	defer p.mu.Unlock()
	var out []string
	for path, command := range p.commands {
		if words := strings.Fields(command); len(words) > 0 && builtins[words[0]] != nil && builtins[words[0]].searched {
			out = append(out, path)
		}
	}
	sort.Strings(out)
	return out
}

// itemPath matches core.ItemFullPath for menu names, which are never drive letters.
func itemPath(items []core.Item, i int) string {
	var parts []string
	for ; i >= 0; i = items[i].ParentIdx {
		parts = append([]string{items[i].Fields[0]}, parts...)
	}
	return filepath.Join(parts...)
}

func (p *commandFolders) LoadChildren(parentPath string) []core.Item {
	p.mu.Lock()
	command, ok := p.commands[parentPath]
	p.mu.Unlock()
	if !ok {
		return nil
	}
	var tab popupTab
	if p.tab != nil {
		tab = p.tab()
	}
	rows, err := folderRows(command, tab)
	if err != nil {
		text := logFailure("", "folder "+command, "", saidOr(err, "it failed"))
		return []core.Item{{Fields: []string{"this folder didn't load", text}, PropertyOf: -1}}
	}
	var children []core.Item
	for _, r := range rows {
		// A folder's rows pick something (a window, a program): quick, never a takeover.
		item := core.Item{Fields: []string{r.name}, PropertyOf: -1, Quick: true}
		if r.description != "" {
			item.Fields = append(item.Fields, r.description)
		}
		if r.action != "" {
			item.Action = &core.ItemAction{Type: "command", Target: r.action}
			if sub, ok := strings.CutPrefix(r.action, folderPrefix); ok {
				item.HasChildren = true
				p.mu.Lock()
				p.commands[filepath.Join(parentPath, r.name)] = sub
				p.mu.Unlock()
			}
		}
		children = append(children, item)
	}
	return children
}

// folderRows lists a command folder's children: a built-in's rows, or the lines
// a program or not-yet-moved at command prints, each "name", then optionally a
// tab and a description, then a tab and the action run when it is picked. A
// program or at command gets the tab added to its environment, and strip's
// palette gets it as arguments (withTab).
func folderRows(command string, tab popupTab) ([]folderRow, error) {
	s, err := resolve(command)
	if err != nil {
		return nil, err
	}
	var cmd *exec.Cmd
	switch s.kind {
	case stepBuiltin:
		if s.b.rows == nil {
			return nil, failf("%s doesn't list anything, so it can't fill a folder", s.b.name)
		}
		return s.b.rows(context.Background(), s.args)
	case stepScript:
		cmd = scriptCommand(s.line)
	default:
		if cmd, err = programCommand(withTab(s.args, tab)); err != nil {
			return nil, err
		}
	}
	if env := tab.env(); len(env) > 0 {
		cmd.Env = append(os.Environ(), env...)
	}
	var stderr bytes.Buffer
	cmd.Stderr = &stderr
	out, err := cmd.Output()
	if err != nil {
		// A folder's program is written for the menu: what it says when it fails is
		// its message to the person, as a quick pick's output is.
		if msg := strings.TrimSpace(stderr.String()); msg != "" {
			return nil, told(msg, err)
		}
		return nil, fail(s.label()+" failed without saying why", err)
	}
	var rows []folderRow
	for _, line := range strings.Split(string(out), "\n") {
		line = strings.TrimRight(line, "\r")
		if line == "" {
			continue
		}
		f := append(strings.Split(line, "\t"), "", "")
		rows = append(rows, folderRow{name: f[0], description: f[1], action: f[2]})
	}
	return rows, nil
}
