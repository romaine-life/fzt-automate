package fztautomate

import (
	"context"
	"fmt"
	"path/filepath"
	"strings"
	"sync"

	at "forgejo.romaine.life/romaine-life/at-protocol/gen/go"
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

// tabEnv is the environment a folder's program gets in the popup: the active
// pane of the tab it is over as TMUX_PANE, and the popup's client as
// TMUX_CLIENT (TMUX-206), which the at commands not yet moved off PowerShell
// read. The world is asked once, when a folder first runs a program.
func tabEnv(window, client string) func() []string {
	return sync.OnceValue(func() []string {
		var env []string
		if target, err := parseWindow(window); err == nil {
			ctx, cancel := context.WithTimeout(context.Background(), askTimeout)
			defer cancel()
			id := known(at.Field_FIELD_PANE_ID)
			if r, err := world.Query(ctx, &at.Query{Target: target, Fields: []*at.FieldRef{id}}); err == nil {
				if pane := value(r, id).GetPane(); pane != nil {
					env = append(env, fmt.Sprintf("TMUX_PANE=%%%d", pane.GetId()))
				}
			}
		}
		if client != "" {
			env = append(env, "TMUX_CLIENT="+client)
		}
		return env
	})
}

// tabFolder asks the world for the folder of the active pane in window.
func tabFolder(window string) string {
	target, err := parseWindow(window)
	if err != nil {
		return ""
	}
	ctx, cancel := context.WithTimeout(context.Background(), askTimeout)
	defer cancel()
	fields := []*at.FieldRef{userOption("codex-cwd"), userOption("claude-cwd"), known(at.Field_FIELD_PANE_PATH)}
	r, err := world.Query(ctx, &at.Query{Target: target, Fields: fields})
	if err != nil {
		return ""
	}
	var reports []string
	for _, f := range fields {
		reports = append(reports, value(r, f).GetText())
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
