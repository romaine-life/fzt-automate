package main

import (
	"context"
	"errors"
	"io"
	"os"
	"path/filepath"
	"runtime"
	"slices"
	"strings"
	"testing"
)

// setClaudeApp makes tmux's @claude-app read as app for one test.
func setClaudeApp(t *testing.T, app string, err error) {
	old := claudeAppSetting
	claudeAppSetting = func() (string, error) { return app, err }
	t.Cleanup(func() { claudeAppSetting = old })
}

func TestReadClaudeApp(t *testing.T) {
	setClaudeApp(t, "at-claude", nil)
	if app, err := readClaudeApp(); err != nil || app != "at-claude" {
		t.Errorf("readClaudeApp = %q, %v", app, err)
	}
	setClaudeApp(t, "", nil)
	if _, err := readClaudeApp(); err == nil || !strings.Contains(err.Error(), "doesn't say which Claude app") {
		t.Errorf("no @claude-app: %v", err)
	}
	setClaudeApp(t, "", errors.New("no server"))
	if _, err := readClaudeApp(); err == nil || !strings.Contains(err.Error(), "no server") {
		t.Errorf("tmux failed: %v", err)
	}
}

func TestClaudeArgv(t *testing.T) {
	for _, c := range []struct {
		session string
		chrome  bool
		want    []string
	}{
		{"", false, []string{"claude"}},
		{"abc", false, []string{"claude", "--resume", "abc"}},
		{"abc", true, []string{"claude", "--resume", "abc", "--chrome"}},
	} {
		got, err := claudeArgv(appClaudeCode, c.session, c.chrome)
		if err != nil || !slices.Equal(got, c.want) {
			t.Errorf("claude-code %q %v: %q, %v; want %q", c.session, c.chrome, got, err, c.want)
		}
	}
	if _, err := claudeArgv("claude", "", false); err == nil || !strings.Contains(err.Error(), "at-claude or claude-code") {
		t.Errorf("unknown app: %v", err)
	}

	if runtime.GOOS != "windows" {
		return
	}
	programFiles := t.TempDir()
	t.Setenv("ProgramFiles", programFiles)
	program := filepath.Join(programFiles, "at-home", "at-claude", "current", "at-claude.exe")
	os.MkdirAll(filepath.Dir(program), 0o755)
	if err := os.WriteFile(program, nil, 0o755); err != nil {
		t.Fatal(err)
	}
	record := filepath.Join(t.TempDir(), "tools.json")
	if err := os.WriteFile(record, []byte(`[{"tool": "at-claude", "entry": "at-claude.exe"}]`), 0o644); err != nil {
		t.Fatal(err)
	}
	oldRecord := installedTools
	installedTools = record
	defer func() { installedTools = oldRecord }()
	for _, c := range []struct {
		session string
		chrome  bool
		want    []string
	}{
		{"", false, []string{program}},
		{"abc", false, []string{program, "-resume", "abc"}},
		{"abc", true, []string{program, "-resume", "abc", "-claude-arg=--chrome"}},
	} {
		got, err := claudeArgv(appAtClaude, c.session, c.chrome)
		if err != nil || !slices.Equal(got, c.want) {
			t.Errorf("at-claude %q %v: %q, %v; want %q", c.session, c.chrome, got, err, c.want)
		}
	}
}

// Every Claude launcher reads @claude-app before it does anything else, so an
// unset one stops it with the reason rather than starting a default.
func TestLaunchersReadClaudeApp(t *testing.T) {
	setClaudeApp(t, "", nil)
	t.Setenv("TMUX_PANE", "%1")
	if err := startClaude(t.TempDir(), "abc", true); err == nil || !strings.Contains(err.Error(), "doesn't say which Claude app") {
		t.Errorf("startClaude: %v", err)
	}
	for _, args := range [][]string{{"abc"}, {"abc", "--chrome"}} {
		if _, err := runResumeClaude(context.Background(), io.Discard, args); err == nil || !strings.Contains(err.Error(), "doesn't say which Claude app") {
			t.Errorf("resume-claude %q: %v", args, err)
		}
	}
	for _, args := range [][]string{{"--chrome"}, {"abc", "--other"}, {"abc", "--chrome", "x"}} {
		if _, err := runResumeClaude(context.Background(), io.Discard, args); err == nil || !strings.Contains(err.Error(), "usage:") {
			t.Errorf("resume-claude %q: %v, want usage", args, err)
		}
	}
}

// launch-claude with at-claude starts it at once on its own repo list, in the
// repos folder (ATC-194): the list loads in the window, which deals the
// session's avatars meanwhile. Nothing is picked here.
func TestLaunchClaudeLetsAtClaudePick(t *testing.T) {
	if runtime.GOOS != "windows" {
		t.Skip("at-claude is found through at-update's install, which only Windows has")
	}
	setClaudeApp(t, appAtClaude, nil)
	t.Setenv("TMUX_PANE", "%7")
	programFiles := t.TempDir()
	t.Setenv("ProgramFiles", programFiles)
	program := filepath.Join(programFiles, "at-home", "at-claude", "current", "at-claude.exe")
	os.MkdirAll(filepath.Dir(program), 0o755)
	if err := os.WriteFile(program, nil, 0o755); err != nil {
		t.Fatal(err)
	}
	record := filepath.Join(t.TempDir(), "tools.json")
	if err := os.WriteFile(record, []byte(`[{"tool": "at-claude", "entry": "at-claude.exe"}]`), 0o644); err != nil {
		t.Fatal(err)
	}
	oldRecord, oldTmux := installedTools, runTmux
	t.Cleanup(func() { installedTools, runTmux = oldRecord, oldTmux })
	installedTools = record
	paneOwnedBy(t, true)
	var ran []string
	runTmux = func(args ...string) ([]byte, error) { ran = args; return nil, nil }

	if _, err := runLaunchClaude(context.Background(), io.Discard, nil); err != nil {
		t.Fatal(err)
	}
	want := append([]string{"respawn-pane", "-k", "-t", "%7", "-c", reposRoot}, tmuxProgram([]string{program, "-pick-repo"})...)
	if !slices.Equal(ran, want) {
		t.Errorf("tmux %q, want %q", ran, want)
	}
}

// paneOwnedBy makes this test's fzt-automate the pane's own program (mine) or
// one typed in the pane's shell.
func paneOwnedBy(t *testing.T, mine bool) {
	t.Helper()
	old := paneIsMine
	t.Cleanup(func() { paneIsMine = old })
	paneIsMine = func(string) bool { return mine }
}

// Typed in a shell, a launcher runs the program as the shell's, so it keeps the
// shell's environment (an ANTHROPIC_API_KEY set there), and tmux restarts
// nothing (FZTA-24).
func TestRespawnAsTypedInShellRunsHere(t *testing.T) {
	t.Setenv("TMUX_PANE", "%7")
	paneOwnedBy(t, false)
	oldTmux, oldShell := runTmux, runInShell
	t.Cleanup(func() { runTmux, runInShell = oldTmux, oldShell })
	runTmux = func(args ...string) ([]byte, error) {
		t.Errorf("tmux %q: typed in a shell, the tab isn't restarted", args)
		return nil, nil
	}
	var dir string
	var ran []string
	runInShell = func(d, name string, argv []string) error { dir, ran = d, argv; return nil }

	if err := respawnAs("D:/repos/x", "at-claude", []string{"at-claude", "-resume", "abc"}); err != nil {
		t.Fatal(err)
	}
	if dir != "D:/repos/x" || !slices.Equal(ran, []string{"at-claude", "-resume", "abc"}) {
		t.Errorf("ran %q in %q", ran, dir)
	}
}

// In the tab it owns, a launcher has tmux restart the tab as the program.
func TestRespawnAsInOwnTabRestartsIt(t *testing.T) {
	t.Setenv("TMUX_PANE", "%7")
	paneOwnedBy(t, true)
	oldTmux, oldShell := runTmux, runInShell
	t.Cleanup(func() { runTmux, runInShell = oldTmux, oldShell })
	runInShell = func(string, string, []string) error {
		t.Error("ran in a shell in the tab fzt-automate owns")
		return nil
	}
	var ran []string
	runTmux = func(args ...string) ([]byte, error) { ran = args; return nil, nil }

	if err := respawnAs("D:/repos/x", "at-claude", []string{"at-claude", "-resume", "abc"}); err != nil {
		t.Fatal(err)
	}
	want := append([]string{"respawn-pane", "-k", "-t", "%7", "-c", "D:/repos/x"}, tmuxProgram([]string{"at-claude", "-resume", "abc"})...)
	if !slices.Equal(ran, want) {
		t.Errorf("tmux %q, want %q", ran, want)
	}
}

// The real runner gives the program this process's environment and folder.
func TestRunInShellKeepsEnvironment(t *testing.T) {
	if runtime.GOOS != "windows" {
		t.Skip("uses cmd.exe")
	}
	t.Setenv("FZTA24_PROBE", "from-the-shell")
	dir := t.TempDir()
	if err := runInShell(dir, "cmd", []string{"cmd.exe", "/c", "echo %FZTA24_PROBE% %CD%> seen.txt"}); err != nil {
		t.Fatal(err)
	}
	got, err := os.ReadFile(filepath.Join(dir, "seen.txt"))
	if err != nil {
		t.Fatal(err)
	}
	if want := "from-the-shell " + dir; strings.TrimSpace(string(got)) != want {
		t.Errorf("program saw %q, want %q", strings.TrimSpace(string(got)), want)
	}
}
