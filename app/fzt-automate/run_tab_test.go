package fztautomate

import (
	"slices"
	"strings"
	"testing"

	at "forgejo.romaine.life/romaine-life/at-protocol/gen/go"
	"google.golang.org/protobuf/proto"
)

// respawnOf is the RespawnPane in b, its last request.
func respawnOf(t *testing.T, b *at.Batch) *at.RespawnPane {
	t.Helper()
	reqs := b.GetRequests()
	if len(reqs) == 0 || reqs[len(reqs)-1].GetRespawnPane() == nil {
		t.Fatalf("batch %v doesn't end with a RespawnPane", b)
	}
	return reqs[len(reqs)-1].GetRespawnPane()
}

// A pick in the --run tab becomes the pane's program, started as the popup's
// takeover would start it, so the pane's start command is the pick's
// (FZTA-12: reload-app reran the menu).
func TestRunTabBecomesItsPick(t *testing.T) {
	program := step{kind: stepProgram, args: []string{"recorder.exe", "--x"}}
	b := respawnPickRequest(7, `D:\repos`, program)
	want := &at.Batch{Requests: []*at.Request{{Request: &at.Request_RespawnPane{RespawnPane: &at.RespawnPane{
		Target: paneTarget(7), Kill: true, Program: &at.Program{Argv: takeoverProgram(program), WorkingDirectory: `D:\repos`}}}}}}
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

// An old command is marked on its pane, as its takeover tab is, before the
// pane restarts as it, in the same run of the queue.
func TestRunTabMarksAnOldCommand(t *testing.T) {
	b := respawnPickRequest(7, `D:\repos`, step{kind: stepScript, line: "gitprune"})
	reqs := b.GetRequests()
	mark := &at.SetOption{Scope: at.OptionScope_OPTION_SCOPE_PANE, Target: paneTarget(7), Name: "@session-set-shell", Value: textValue("1")}
	if len(reqs) != 2 || !proto.Equal(reqs[0].GetSetOption(), mark) {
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
