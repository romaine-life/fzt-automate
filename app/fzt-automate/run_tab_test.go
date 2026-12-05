package fztautomate

import (
	"slices"
	"strings"
	"testing"

	at "forgejo.romaine.life/ordos/language/gen/go"
	"google.golang.org/protobuf/proto"
)

// respawnOf is the PaneRespawn in b, its last request.
func respawnOf(t *testing.T, b *at.Batch) *at.PaneRespawn {
	t.Helper()
	reqs := b.GetRequests()
	if len(reqs) == 0 || reqs[len(reqs)-1].GetPaneRespawn() == nil {
		t.Fatalf("batch %v doesn't end with a PaneRespawn", b)
	}
	return reqs[len(reqs)-1].GetPaneRespawn()
}

// A pick in the --run tab becomes the pane's program, started as the popup's
// takeover would start it, so the pane's start command is the pick's
// (FZTA-12: reload-app reran the menu).
func TestRunTabBecomesItsPick(t *testing.T) {
	program := step{kind: stepProgram, args: []string{"recorder.exe", "--x"}}
	b := respawnPickRequest(7, `D:\repos`, program)
	want := &at.Batch{Requests: []*at.Request{{Request: &at.Request_PaneRespawn{PaneRespawn: &at.PaneRespawn{
		Target: at.PaneTarget(7), Kill: true, Program: &at.Program{Argv: takeoverProgram(program), WorkingDirectory: `D:\repos`}}}}}}
	if !proto.Equal(b, want) {
		t.Fatalf("program: %v, want %v", b, want)
	}

	testBuiltin(t, &builtin{name: "zz-term", terminal: true})
	bt, _ := resolve("zz-term x")
	r := respawnOf(t, respawnPickRequest(7, "", bt))
	if argv := r.GetProgram().GetArgv(); len(argv) < 3 || !slices.Equal(argv[1:], []string{"zz-term", "x"}) || r.GetProgram().GetWorkingDirectory() != "" {
		t.Fatalf("built-in: %v", r)
	}
}

// The --run tab closed without a pick exits 0, so tmux's remain-on-exit=failed
// closes it instead of leaving a dead pane; the shell wrapper's menu still
// gives 130 (FT-20).
func TestRunTabClosedWithoutAPickSucceeds(t *testing.T) {
	if got := closedCode(parseMenuArgs([]string{"--run"})); got != 0 {
		t.Fatalf("--run closed: exit %d, want 0", got)
	}
	if got := closedCode(parseMenuArgs(nil)); got != 130 {
		t.Fatalf("wrapper menu closed: exit %d, want 130", got)
	}
}

// An old command is marked on its pane, as its takeover tab is, before the
// pane restarts as it, in the same run of the queue.
func TestRunTabMarksAnOldCommand(t *testing.T) {
	b := respawnPickRequest(7, `D:\repos`, step{kind: stepScript, line: "gitprune"})
	reqs := b.GetRequests()
	mark := &at.OptionSet{Scope: at.OptionScope_OPTION_SCOPE_PANE, Target: at.PaneTarget(7), Name: "@session-set-shell", Value: at.TextValue("1")}
	if len(reqs) != 2 || !proto.Equal(reqs[0].GetOptionSet(), mark) {
		t.Fatalf("old command: %v", b)
	}
	p := respawnOf(t, b).GetProgram()
	if p.GetEnvironment()["AT_PICK"] != "1" || !strings.Contains(strings.Join(p.GetArgv(), " "), "-NoExit") {
		t.Fatalf("old command's program: %v", p)
	}
	if b := respawnPickRequest(7, "", step{kind: stepProgram, args: []string{"spt"}}); len(b.GetRequests()) != 1 {
		t.Fatalf("a program is marked: %v", b)
	}
}

// The world answers a respawn it refuses in its place in the batch; the pick
// fails, saying why, rather than the menu ending as though it had run.
func TestBecomePickFailsWhenTheWorldRefusesTheRespawn(t *testing.T) {
	t.Setenv("FZT_CONFIG_DIR", t.TempDir())
	useWorld(t, &fakeWorld{fail: notFound("can't find pane %7")})
	if code := becomePick("spt", 7, step{kind: stepScript, line: "gitprune"}); code != 1 {
		t.Fatalf("exit %d, want 1", code)
	}
	useWorld(t, &fakeWorld{})
	if code := becomePick("spt", 7, step{kind: stepScript, line: "gitprune"}); code != 0 {
		t.Fatalf("exit %d, want 0", code)
	}
}
