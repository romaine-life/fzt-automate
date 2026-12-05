package fztautomate

import (
	"context"
	"encoding/json"
	"io"
	"os"
	"path/filepath"
	"regexp"
	"runtime"
	"slices"
	"strings"
	"testing"
)

// Every built-in but a prefixed one is a command typed in any shell under its
// own name, not only a menu pick (FZTA-24): ordos.toml's names (and, until the
// cutover, at-app.json's commands) list each one, and the world makes each a
// name that reaches this role (AHT-234). A built-in added without its line
// fails here.
func TestEveryBuiltinIsACommand(t *testing.T) {
	b, err := os.ReadFile(filepath.Join("..", "..", "at-app.json"))
	if err != nil {
		t.Fatal(err)
	}
	var m struct {
		Apps map[string]struct {
			Commands []string `json:"commands"`
		} `json:"apps"`
	}
	if err := json.Unmarshal(b, &m); err != nil {
		t.Fatal(err)
	}
	toml, err := os.ReadFile(filepath.Join("..", "..", "ordos.toml"))
	if err != nil {
		t.Fatal(err)
	}
	block := regexp.MustCompile(`(?s)\nnames = \[(.*?)\]`).FindSubmatch(toml)
	if block == nil {
		t.Fatal("ordos.toml names no names")
	}
	var named []string
	for _, q := range regexp.MustCompile(`"([^"]+)"`).FindAllSubmatch(block[1], -1) {
		named = append(named, string(q[1]))
	}
	names := Commands()
	for file, listed := range map[string][]string{
		"at-app.json's commands": m.Apps["fzt-automate"].Commands,
		"ordos.toml's names":     named,
	} {
		listed = slices.Sorted(slices.Values(listed))
		// The home PCs (Windows) register every built-in; elsewhere some (lights)
		// aren't, but each one there is listed.
		if runtime.GOOS == "windows" {
			if !slices.Equal(listed, names) {
				t.Errorf("%s are %q; the commands are %q: each is listed there, and nothing else", file, listed, names)
			}
			continue
		}
		for _, name := range names {
			if !slices.Contains(listed, name) {
				t.Errorf("command %s isn't in %s", name, file)
			}
		}
	}
}

// show's bare name is the sessions role's old alias for option show, which it
// accepts until the old names go, so the built-in gives it up: it is no command of its own, and is reached as fzt-automate show.
func TestShowIsOnlyFztAutomateShow(t *testing.T) {
	if slices.Contains(Commands(), "show") {
		t.Error("show is still a command of its own")
	}
	if _, ok := bare("show"); ok {
		t.Error("show alone still reaches the built-in")
	}
	if b, ok := builtins["show"]; !ok || b.run == nil {
		t.Fatal("fzt-automate show is gone")
	}
	// fzt-automate show with no program is its usage, not an unknown command.
	if _, err := builtins["show"].run(context.Background(), io.Discard, nil); err == nil || !strings.Contains(err.Error(), "usage: show") {
		t.Errorf("fzt-automate show: %v", err)
	}
}

func TestCommandName(t *testing.T) {
	for arg0, want := range map[string]string{
		`C:\Program Files\at-home\fzt-automate\current\resume-claude.exe`: "resume-claude",
		`C:\Program Files\at-home\fzt-automate\current\fzt-automate.exe`:  "fzt-automate",
		"Resume-Claude.EXE":   "resume-claude",
		"/usr/local/bin/show": "show",
	} {
		if got := commandName(arg0); got != want {
			t.Errorf("commandName(%q) = %q, want %q", arg0, got, want)
		}
	}
}
