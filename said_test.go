package main

import (
	"context"
	"errors"
	"go/ast"
	"go/parser"
	"go/token"
	"io"
	"os"
	"path/filepath"
	"regexp"
	"strings"
	"testing"

	authclient "forgejo.romaine.life/romaine-life/auth-client"
	"github.com/romaine-life/fzt/core"
)

// TestScreenTextIsOnlyOurs pins FZTA-30's one path: an error this program makes is a
// failure (said.go), so the screen shows only its own words. Anywhere else, errors.New
// and fmt.Errorf would make an error the screen can't tell from another program's,
// err.Error() would pass a cause through whole, and printing an error value would
// too. said.go holds the only ways to the full text (inFull, detailf, ranFailed),
// each for the log.
func TestScreenTextIsOnlyOurs(t *testing.T) {
	files, err := filepath.Glob("*.go")
	if err != nil {
		t.Fatal(err)
	}
	printing := map[string]bool{"Print": true, "Printf": true, "Println": true, "Fprint": true, "Fprintf": true,
		"Fprintln": true, "Sprint": true, "Sprintf": true, "Sprintln": true}
	fset := token.NewFileSet()
	for _, file := range files {
		if strings.HasSuffix(file, "_test.go") || file == "said.go" {
			continue
		}
		f, err := parser.ParseFile(fset, file, nil, 0)
		if err != nil {
			t.Fatal(err)
		}
		ast.Inspect(f, func(n ast.Node) bool {
			call, ok := n.(*ast.CallExpr)
			if !ok {
				return true
			}
			sel, ok := call.Fun.(*ast.SelectorExpr)
			if !ok {
				return true
			}
			pkg, _ := sel.X.(*ast.Ident)
			where := fset.Position(call.Pos())
			switch {
			case pkg != nil && pkg.Name == "errors" && sel.Sel.Name == "New",
				pkg != nil && pkg.Name == "fmt" && sel.Sel.Name == "Errorf":
				t.Errorf("%s: %s.%s makes an error the screen can't tell from another program's: use fail or failf", where, pkg.Name, sel.Sel.Name)
			case sel.Sel.Name == "Error" && len(call.Args) == 0:
				t.Errorf("%s: .Error() passes a failure's cause through whole: use onScreen, or inFull for the log", where)
			case pkg != nil && pkg.Name == "fmt" && printing[sel.Sel.Name]:
				for _, arg := range call.Args {
					if id, ok := arg.(*ast.Ident); ok && (id.Name == "err" || strings.HasSuffix(id.Name, "Err")) {
						t.Errorf("%s: fmt.%s prints %s whole: use onScreen, or detailf for the log", where, sel.Sel.Name, id.Name)
					}
				}
			}
			return true
		})
	}
}

// leaked is text that is never the person's: Go and OS error chains, tmux's and
// git's words, IDs.
var leaked = regexp.MustCompile(`exit status|exec: |executable file not found|dial tcp|no such host|json: |HTTP \d|HRESULT|` +
	`[0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-|(^|\s)[%@]\d+\b|\bbg_|\bpid\b|fatal: |usage: tmux|can't find window|machine sign-in:|OpenBao`)

func assertHuman(t *testing.T, where, text string) {
	t.Helper()
	if m := leaked.FindString(text); m != "" {
		t.Errorf("%s shows %q, which isn't for the person: %q", where, m, text)
	}
}

func TestOnScreenSaysOnlyFailures(t *testing.T) {
	dial := errors.New("dial tcp 10.0.0.5:443: connect: connection refused")
	cases := []struct {
		name string
		err  error
		want string
	}{
		{"own words", failf("no K400+ receiver is plugged in"), "no K400+ receiver is plugged in"},
		{"a cause stays in the log", fail("can't reach home-hub", dial), "can't reach home-hub" + logPointer},
		{"contexts join", fail("nothing was changed", fail("can't reach home-hub", dial)), "nothing was changed: can't reach home-hub" + logPointer},
		{"a foreign wrapper between", fail("lights", wrapped{fail("can't reach home-hub", nil)}), "lights: can't reach home-hub"},
		{"nothing said", dial, "something failed" + logPointer},
		{"a program's own message", told("strip: no such follow-up", errors.New("exit status 2")), "strip: no such follow-up"},
		{"said once", fail("x", fail("x", nil)), "x"},
	}
	for _, c := range cases {
		if got := onScreen(c.err); got != c.want {
			t.Errorf("%s: got %q, want %q", c.name, got, c.want)
		}
	}
	if full := inFull(fail("can't reach home-hub", dial)); !strings.Contains(full, "connection refused") {
		t.Errorf("the log lost the cause: %q", full)
	}
}

// wrapped is another package's error wrapping one of ours.
type wrapped struct{ err error }

func (w wrapped) Error() string { return "outer: " + w.err.Error() }
func (w wrapped) Unwrap() error { return w.err }

func TestServiceAnswersAreSaidForThePerson(t *testing.T) {
	for status, want := range map[int]string{
		401: "home-hub refused this PC's sign-in",
		403: "home-hub refused this PC's sign-in",
		404: "home-hub doesn't have it",
		502: "home-hub is down or restarting; try again in a minute",
		400: "home-hub turned the request down",
	} {
		err := answered("home-hub", status, []byte(`{"error":"bad mode"}`))
		if got := onScreen(err); got != want+logPointer {
			t.Errorf("%d: got %q", status, got)
		}
		if !strings.Contains(inFull(err), `{"error":"bad mode"}`) {
			t.Errorf("%d: the log lost the answer: %q", status, inFull(err))
		}
	}
}

// The sign-in's own account (OpenBao's address, the kind as a code word) goes to the
// log; the screen says what it means.
func TestSignInFailureIsSaidForThePerson(t *testing.T) {
	err := signInFailed("home-hub", &authclient.AuthError{Kind: "unreachable", Detail: "cannot reach OpenBao at https://bao.example: dial tcp: i/o timeout"})
	got := onScreen(err)
	if got != "this PC couldn't sign in to home-hub: the sign-in service didn't answer"+logPointer {
		t.Fatalf("got %q", got)
	}
	assertHuman(t, "a failed sign-in", got)
	if !strings.Contains(inFull(err), "cannot reach OpenBao") {
		t.Fatalf("the log lost the detail: %q", inFull(err))
	}
}

// Every way the popup's panel shows a failure, given causes full of text that
// isn't the person's, shows none of it, and the log keeps all of it.
func TestPopupFailuresShowNoPassedThroughText(t *testing.T) {
	foreign := errors.New(`exec: "tmux": executable file not found in %PATH%; dial tcp 10.0.0.5:443; bg_oUSwlTHg_8xnEpqE`)
	testBuiltin(t, &builtin{name: "zz-foreign", run: func(context.Context, io.Writer, []string) (string, error) {
		return "", foreign
	}})
	testBuiltin(t, &builtin{name: "zz-wrapped", run: func(context.Context, io.Writer, []string) (string, error) {
		return "", fail("can't reach home-hub", foreign)
	}})
	dir := t.TempDir()
	m := &popupMenu{cfgDir: dir, overruns: map[string]bool{}}
	live := &fakeLive{}
	for _, c := range []struct {
		item core.Item
		want string
	}{
		{cmdItem("lights", "zz-foreign", true), "lights failed" + logPointer},
		{cmdItem("lights", "zz-wrapped", true), "can't reach home-hub" + logPointer},
		{cmdItem("bad", helperLine(t, "exit", "3"), true), "bad failed without saying why" + logPointer},
		{cmdItem("gone", "fzt-test-no-such-program", true), "gone didn't start: fzt-test-no-such-program isn't installed here (not on PATH)"},
		{cmdItem("quote", "x 'unclosed", true), "quote can't run: a ' quote is never closed"},
	} {
		s := pick(t, m, live, c.item)
		text := strings.Join(s.Panel.Lines, "\n")
		if s.Panel.Style != core.PanelFailed || text != c.want {
			t.Errorf("%s: panel %q, want %q", c.item.Action.Target, text, c.want)
		}
		assertHuman(t, c.item.Action.Target, text)
	}
	// A takeover tmux can't start: tmux isn't on PATH.
	t.Setenv("PATH", t.TempDir())
	m.window, m.client = "@123", "/dev/pts/3"
	m.runTakeover("program", step{kind: stepProgram, args: []string{"missing"}}, live)
	s := live.settled(t)
	assertHuman(t, "a takeover", strings.Join(s.Panel.Lines, "\n"))
	if got := strings.Join(s.Panel.Lines, "\n"); got != "program didn't start"+logPointer {
		t.Errorf("takeover panel %q", got)
	}

	var logged strings.Builder
	for _, e := range failureHistory(t, dir) {
		logged.WriteString(e["error"] + "\n")
	}
	for _, want := range []string{"bg_oUSwlTHg_8xnEpqE", "exit status 3", "executable file not found"} {
		if !strings.Contains(logged.String(), want) {
			t.Errorf("the log lost %q:\n%s", want, logged.String())
		}
	}
}

// A takeover whose tmux call fails says so in the menu's words; tmux's own message
// goes to the log.
func TestTakeoverTmuxFailureShowsNoTmuxText(t *testing.T) {
	bin := t.TempDir()
	tmux := filepath.Join(bin, "tmux")
	script, mode := "#!/bin/sh\necho \"can't find window: @123\" >&2\nexit 1\n", os.FileMode(0o755)
	if os.PathSeparator == '\\' {
		tmux += ".bat"
		script = "@echo can't find window: @123 1>&2\r\n@exit /b 1\r\n"
	}
	if err := os.WriteFile(tmux, []byte(script), mode); err != nil {
		t.Fatal(err)
	}
	t.Setenv("PATH", bin)
	dir := t.TempDir()
	m := &popupMenu{cfgDir: dir, window: "@123", client: "/dev/pts/3", overruns: map[string]bool{}}
	live := &fakeLive{}
	m.runTakeover("claude", step{kind: stepProgram, args: []string{"claude"}}, live)
	s := live.settled(t)
	got := strings.Join(s.Panel.Lines, "\n")
	if got != "tmux couldn't open claude"+logPointer {
		t.Errorf("panel %q", got)
	}
	assertHuman(t, "a tmux failure", got)
	entries := failureHistory(t, dir)
	if len(entries) != 1 || !strings.Contains(entries[0]["error"], "can't find window: @123") {
		t.Errorf("tmux's message didn't reach the log: %+v", entries)
	}
}
