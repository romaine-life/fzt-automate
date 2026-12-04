package fztautomate

import (
	"context"
	"fmt"
	"path/filepath"
	"strings"
	"sync"

	at "forgejo.romaine.life/romaine-life/at-protocol/gen/go"
	selfrole "forgejo.romaine.life/romaine-life/at-protocol/gen/go/self"
)

// A pick runs in the folder of the tab the menu was opened over, when that tab
// has said which folder it is in: a shell reports it with OSC 7 (the
// world's pane_path), and a Claude Code session through its hooks (@claude-cwd).
// The sessions role on Windows can't read a process's folder itself (pane_current_path is
// empty there).

type dirKey struct{}

func withDir(ctx context.Context, dir string) context.Context {
	return context.WithValue(ctx, dirKey{}, dir)
}

// pickDir is the folder a built-in runs in: the tab's, else empty.
func pickDir(ctx context.Context) string {
	dir, _ := ctx.Value(dirKey{}).(string)
	return dir
}

// popupTab is the tab the popup is over: its active pane ("%7", empty when the
// world didn't say) and the popup's client.
type popupTab struct{ pane, client string }

// env is what a folder's program or a quick pick gets added to its environment:
// the pane as TMUX_PANE and the client as TMUX_CLIENT (TMUX-206), which the at
// commands not yet moved off PowerShell read.
func (t popupTab) env() []string {
	var env []string
	if t.pane != "" {
		env = append(env, "TMUX_PANE="+t.pane)
	}
	if t.client != "" {
		env = append(env, "TMUX_CLIENT="+t.client)
	}
	return env
}

// tabOf is the tab the popup over window is over, for client. The world is asked
// once, when a folder or a pick first needs it.
func tabOf(window, client string) func() popupTab {
	return sync.OnceValue(func() popupTab {
		t := popupTab{client: client}
		if target, err := parseWindow(window); err == nil {
			ctx, cancel := context.WithTimeout(context.Background(), askTimeout)
			defer cancel()
			id := at.Known(at.Field_FIELD_PANE_ID)
			if r, err := world.Query(ctx, &at.Query{Target: target, Fields: []*at.FieldRef{id}}); err == nil {
				if pane := r.Lookup(id).GetPane(); pane != nil {
					t.pane = fmt.Sprintf("%%%d", pane.GetId())
				}
			}
		}
		return t
	})
}

// withTab names the tab to a program that is told it rather than reading it from
// the environment: `tmux-strip palette [path...]`, the strip's folders (TMUX-206),
// which no longer reads TMUX_PANE or TMUX_CLIENT (ATT-55) and so gets --pane and
// --client before its path. Which role a command line runs is ordos's own dispatch
// (argvRole), so tmux-strip is recognized however it is named. Any other program's args
// come back unchanged.
func withTab(args []string, t popupTab) []string {
	role, at := argvRole(args)
	if role != "tmux-strip" || len(args) <= at || args[at] != "palette" {
		return args
	}
	out := append([]string{}, args[:at+1]...)
	if t.pane != "" {
		out = append(out, "--pane", t.pane)
	}
	if t.client != "" {
		out = append(out, "--client", t.client)
	}
	return append(out, args[at+1:]...)
}

// argvRole is the role a command line runs, by ordos's dispatch (ordos.md 2.1): the
// world's file (ordos) runs the role its first argument names, and a hard link or
// symlink named for a role (a bare name) runs that role. args0 is the index of the
// role's first argument.
func argvRole(args []string) (role string, args0 int) {
	if len(args) == 0 {
		return "", 0
	}
	name := commandName(args[0])
	if name == selfrole.Name {
		if len(args) < 2 {
			return "", 1
		}
		return args[1], 2
	}
	return name, 1
}

// tabFolder asks the world for the folder of the active pane in window.
func tabFolder(window string) string {
	target, err := parseWindow(window)
	if err != nil {
		return ""
	}
	ctx, cancel := context.WithTimeout(context.Background(), askTimeout)
	defer cancel()
	fields := []*at.FieldRef{at.User("codex-cwd"), at.User("claude-cwd"), at.Known(at.Field_FIELD_PANE_PATH)}
	r, err := world.Query(ctx, &at.Query{Target: target, Fields: fields})
	if err != nil {
		return ""
	}
	var reports []string
	for _, f := range fields {
		reports = append(reports, r.Lookup(f).GetText())
	}
	return cleanTabFolder(reports)
}

// cleanTabFolder gives the first folder the tab reported, in the order asked
// (@codex-cwd, @claude-cwd, pane_path): a file:// URL in OSC 7's form, with
// doubled slashes collapsed.
func cleanTabFolder(reports []string) string {
	for _, p := range reports {
		p = strings.TrimSpace(p)
		if p == "" {
			continue
		}
		if strings.HasPrefix(p, "file://") {
			p = strings.TrimPrefix(p, "file://")
			if i := strings.IndexByte(p, '/'); i >= 0 {
				p = p[i:] // drop the host
			}
			if len(p) > 2 && p[0] == '/' && p[2] == ':' {
				p = p[1:] // /D:/repos
			}
		}
		for strings.Contains(p, "//") {
			p = strings.ReplaceAll(p, "//", "/")
		}
		return filepath.Clean(filepath.FromSlash(p))
	}
	return ""
}
