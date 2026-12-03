package fztautomate

import (
	"encoding/json"
	"os"
	"path/filepath"
	"runtime"
	"slices"
	"testing"
)

// Every built-in is a command typed in any shell under its own name, not only a
// menu pick (FZTA-24): at-app.json lists each one, and at-update installs each
// name as a link to this program (AHT-234). A built-in added without its line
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
	listed := slices.Sorted(slices.Values(m.Apps["fzt-automate"].Commands))
	var names []string
	for name := range builtins {
		names = append(names, name)
	}
	slices.Sort(names)
	// at-update installs on the home PCs (Windows), where every built-in is
	// registered; elsewhere some (lights) aren't, but each one there is listed.
	if runtime.GOOS == "windows" {
		if !slices.Equal(listed, names) {
			t.Errorf("at-app.json's commands are %q; the built-ins are %q: each built-in is listed there, and nothing else", listed, names)
		}
		return
	}
	for _, name := range names {
		if !slices.Contains(listed, name) {
			t.Errorf("built-in %s isn't in at-app.json's commands", name)
		}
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
