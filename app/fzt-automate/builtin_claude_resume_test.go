package fztautomate

import (
	"os"
	"path/filepath"
	"strings"
	"testing"
	"time"
)

func writeTranscript(t *testing.T, projects, project, id string, lines ...string) string {
	t.Helper()
	dir := filepath.Join(projects, project)
	if err := os.MkdirAll(dir, 0o755); err != nil {
		t.Fatal(err)
	}
	f := filepath.Join(dir, id+".jsonl")
	if err := os.WriteFile(f, []byte(strings.Join(lines, "\n")+"\n"), 0o644); err != nil {
		t.Fatal(err)
	}
	return f
}

func TestClaudeSessions(t *testing.T) {
	projects, titles, work := t.TempDir(), t.TempDir(), t.TempDir()
	folder := func(name string) string {
		f := filepath.Join(work, name)
		if err := os.MkdirAll(f, 0o755); err != nil {
			t.Fatal(err)
		}
		return f
	}
	a, b, c, e, g := folder("a"), folder("b"), folder("c"), folder("e"), folder("g")
	gone := filepath.Join(work, "gone")
	const (
		meta    = `{"type":"user","isMeta":true,"cwd":"D:\\x","message":{"role":"user","content":"Caveat: local commands"}}`
		command = `{"type":"user","cwd":"D:\\x","message":{"role":"user","content":"<command-name>/model</command-name>"}}`
		tool    = `{"type":"user","cwd":"D:\\x","message":{"role":"user","content":[{"type":"tool_result","content":"ok"}]}}`
	)
	esc := func(cwd string) string { return strings.ReplaceAll(cwd, `\`, `\\`) }
	user := func(cwd, text string) string {
		return `{"type":"user","cwd":"` + esc(cwd) + `","message":{"role":"user","content":"` + text + `"}}`
	}
	// It started in a, and the first prompt typed came after the agent moved into a
	// worktree since removed: it is resumed in a, where Claude keeps it (SES-320).
	started := `{"type":"user","isMeta":true,"cwd":"` + esc(a) + `","message":{"role":"user","content":"Caveat"}}`
	old := writeTranscript(t, projects, "D--repos-a", "aaa", started, meta, command, user(gone+"-worktree", "the strip is wrong"),
		`{"type":"ai-title","aiTitle":"Strip shows wrong PR"}`, tool,
		`{"type":"custom-title","customTitle":"his-name"}`, `{"type":"ai-title","aiTitle":"Later title"}`)
	os.Chtimes(old, time.Now().Add(-time.Hour), time.Now().Add(-time.Hour))
	writeTranscript(t, projects, "D--repos-b", "bbb", user(b, "fix the lights"),
		`{"type":"ai-title","aiTitle":"Fix the lights"}`)
	os.WriteFile(filepath.Join(titles, "bbb"), []byte("lights-scene-fix\n"), 0o644)
	// A one-shot claude -p run: a prompt, never a name (SES-320).
	writeTranscript(t, projects, "D--repos-c", "ccc", user(c, "An agent is about to propose"))
	writeTranscript(t, projects, "D--repos-d", "ddd", meta, tool) // nothing typed: not listed
	blocks := `{"type":"user","cwd":"` + esc(e) + `","message":{"role":"user","content":[{"type":"text","text":"pasted"},{"type":"text","text":" text"}]}}`
	writeTranscript(t, projects, "D--e", "eee", blocks, `{"type":"ai-title","aiTitle":"Pasted"}`)
	// A named session whose folder is gone can't be resumed there (SES-320).
	writeTranscript(t, projects, "D--gone", "fff", user(gone, "in a scratch folder"),
		`{"type":"custom-title","customTitle":"scratch-work"}`)
	// at-claude's placeholder: a window not named yet, listed by its first prompt.
	writeTranscript(t, projects, "D--g", "ggg", `{"type":"custom-title","customTitle":"at-claude"}`,
		user(g, "naming never landed"), `{"type":"custom-title","customTitle":"at-claude"}`)

	got, err := claudeSessions(projects, titles)
	if err != nil {
		t.Fatal(err)
	}
	byID := map[string]claudeSession{}
	for _, s := range got {
		byID[s.id] = s
	}
	if len(got) != 4 || got[len(got)-1].id != "aaa" {
		t.Fatalf("got %+v, want 4 sessions with the oldest (aaa) last", got)
	}
	cases := map[string][3]string{
		"aaa": {"his-name", a, "the strip is wrong"},
		"bbb": {"lights-scene-fix", b, "fix the lights"},
		"eee": {"Pasted", e, "pasted text"},
		"ggg": {"naming never landed", g, "naming never landed"},
	}
	for id, want := range cases {
		s := byID[id]
		if s.name != want[0] || s.folder != want[1] || s.prompt != want[2] {
			t.Errorf("%s: got name %q folder %q prompt %q, want %q", id, s.name, s.folder, s.prompt, want)
		}
	}
}

func TestReadSessionTail(t *testing.T) {
	projects := t.TempDir()
	filler := `{"type":"assistant","message":{"content":"` + strings.Repeat("x", 1000) + `"}}`
	big := strings.ReplaceAll(t.TempDir(), `\`, `\\`)
	lines := []string{`{"type":"user","cwd":"` + big + `","message":{"role":"user","content":"a long session"}}`,
		`{"type":"ai-title","aiTitle":"Early title"}`}
	for range (sessionHead / 1000) + 50 {
		lines = append(lines, filler)
	}
	lines = append(lines, `{"type":"ai-title","aiTitle":"Final title"}`)
	f := writeTranscript(t, projects, "D--big", "big", lines...)
	s, ok := readSession(f, t.TempDir())
	if !ok || s.name != "Final title" || s.prompt != "a long session" {
		t.Errorf("got %+v %v", s, ok)
	}
}

func TestAgo(t *testing.T) {
	now := time.Date(2026, 11, 2, 18, 0, 0, 0, time.Local)
	cases := map[time.Duration]string{
		5 * time.Minute:     "5 min ago",
		3 * time.Hour:       "3 h ago",
		3 * 24 * time.Hour:  "3 days ago",
		30 * 24 * time.Hour: "2026-10-03",
	}
	for d, want := range cases {
		if got := ago(now.Add(-d), now); got != want {
			t.Errorf("%v: got %q, want %q", d, got, want)
		}
	}
}

func TestFolderLabel(t *testing.T) {
	cases := map[string]string{
		`D:\repos\at-tmux`: "at-tmux",
		`D:\repos\chess-tactics\.claude\worktrees\walls-rendering-above-level-cf9d38`: "chess-tactics (worktree)",
		`D:\workspace\at-home-tools\homecfg-129`:                                      "homecfg-129",
	}
	for in, want := range cases {
		if got := folderLabel(in); got != want {
			t.Errorf("folderLabel(%q) = %q, want %q", in, got, want)
		}
	}
}
