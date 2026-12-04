package fztautomate

import (
	"context"
	"os"
	"path/filepath"
	"strings"
	"testing"

	"github.com/romaine-life/fzt/core"
)

func TestCommandFolders(t *testing.T) {
	testBuiltin(t, &builtin{name: "zz-rows", rows: func(context.Context, []string) ([]folderRow, error) {
		return []folderRow{{name: "one", description: "first", action: "run-one"}, {name: "two"}}, nil
	}})
	program := helperLine(t, "print", "three\tthird\trun-three")
	items := []core.Item{
		{Fields: []string{"apps"}, HasChildren: true, ParentIdx: -1, Children: []int{1, 2, 3}},
		{Fields: []string{"windows"}, Depth: 1, ParentIdx: 0, Action: &core.ItemAction{Type: "command", Target: "folder:zz-rows"}},
		{Fields: []string{"notepad"}, Depth: 1, ParentIdx: 0, Action: &core.ItemAction{Type: "command", Target: "notepad"}},
		{Fields: []string{"printed"}, Depth: 1, ParentIdx: 0, Action: &core.ItemAction{Type: "command", Target: "folder:" + program}},
	}

	p := newCommandFolders(items)
	windows := items[1]
	if !windows.HasChildren || windows.Action == nil {
		t.Fatalf("windows should be a folder that keeps its action, got %+v", windows)
	}
	if items[2].Action == nil || items[2].Action.Target != "notepad" {
		t.Fatalf("notepad's action changed: %+v", items[2].Action)
	}

	children := p.LoadChildren(itemPath(items, 1))
	if len(children) != 2 {
		t.Fatalf("want 2 children, got %+v", children)
	}
	one, two := children[0], children[1]
	if one.Fields[0] != "one" || one.Fields[1] != "first" || one.Action.Target != "run-one" || !one.Quick {
		t.Errorf("first child: %+v", one)
	}
	if len(two.Fields) != 1 || two.Fields[0] != "two" || two.Action != nil {
		t.Errorf("second child: %+v", two)
	}

	printed := p.LoadChildren(itemPath(items, 3))
	if len(printed) != 1 || printed[0].Fields[1] != "third" || printed[0].Action.Target != "run-three" {
		t.Errorf("a program's rows: %+v", printed)
	}
	if p.LoadChildren(itemPath(items, 0)) != nil {
		t.Error("a menu folder that isn't a command folder loaded children")
	}
}

// A row whose action is "folder:<command>" is a folder too, filled when it is
// entered and read again each time (TMUX-206: strip › follow-ups › a follow-up).
func TestAFolderRowCanBeAFolder(t *testing.T) {
	calls := 0
	testBuiltin(t, &builtin{name: "zz-outer", rows: func(context.Context, []string) ([]folderRow, error) {
		return []folderRow{{name: "follow-ups", description: "2 open", action: "folder:zz-inner a/b"}, {name: "leaf", action: "run-leaf"}}, nil
	}})
	testBuiltin(t, &builtin{name: "zz-inner", rows: func(_ context.Context, args []string) ([]folderRow, error) {
		calls++
		return []folderRow{{name: "start", description: strings.Join(args, " "), action: "run-start"}}, nil
	}})
	items := []core.Item{{Fields: []string{"strip"}, ParentIdx: -1, Action: &core.ItemAction{Type: "command", Target: "folder:zz-outer"}}}
	p := newCommandFolders(items)
	outer := p.LoadChildren(itemPath(items, 0))
	if len(outer) != 2 || !outer[0].HasChildren || outer[1].HasChildren {
		t.Fatalf("outer rows: %+v", outer)
	}
	path := filepath.Join(itemPath(items, 0), "follow-ups")
	if !p.Volatile(path) {
		t.Fatal("the inner folder isn't read again on entry")
	}
	inner := p.LoadChildren(path)
	if len(inner) != 1 || inner[0].Fields[1] != "a/b" || inner[0].Action.Target != "run-start" {
		t.Fatalf("inner rows: %+v", inner)
	}
	p.LoadChildren(path)
	if calls != 2 {
		t.Fatalf("the inner folder was read %d times for two entries", calls)
	}
}

// In the popup a folder's program learns the tab and client it was opened over.
func TestAFolderProgramGetsTheTab(t *testing.T) {
	program := helperLine(t, "env", "TMUX_PANE", "TMUX_CLIENT")
	items := []core.Item{{Fields: []string{"strip"}, ParentIdx: -1, Action: &core.ItemAction{Type: "command", Target: "folder:" + program}}}
	p := newCommandFolders(items)
	p.tab = func() popupTab { return popupTab{pane: "%7", client: "client-42"} }
	got := p.LoadChildren(itemPath(items, 0))
	if len(got) != 2 || got[0].Fields[1] != "%7" || got[1].Fields[1] != "client-42" {
		t.Fatalf("rows: %+v", got)
	}
}

func TestAFolderThatCantListSaysSo(t *testing.T) {
	testBuiltin(t, &builtin{name: "zz-norows"})
	items := []core.Item{{Fields: []string{"x"}, ParentIdx: -1, Action: &core.ItemAction{Type: "command", Target: "folder:zz-norows"}}}
	p := newCommandFolders(items)
	got := p.LoadChildren(itemPath(items, 0))
	if len(got) != 1 || got[0].Fields[0] != "zz-norows failed" {
		t.Fatalf("got %+v", got)
	}
}

// Alt+Tab opens --open windows, the built-in's name, so the menu can label
// that folder alt-tab (SES-335); a folder's own name still wins.
func TestOpenFindsAFolderByItsCommand(t *testing.T) {
	folder := func(name, command string, parent, depth int) core.Item {
		return core.Item{Fields: []string{name}, Depth: depth, ParentIdx: parent, Action: &core.ItemAction{Type: "command", Target: "folder:" + command}}
	}
	items := []core.Item{
		folder("alt-tab", "windows", -1, 0),
		{Fields: []string{"open"}, HasChildren: true, ParentIdx: -1, Children: []int{2, 3}},
		folder("everything", "programs", 1, 1),
		folder("programs", "ws-entries", 1, 1),
	}
	p := newCommandFolders(items)
	for open, want := range map[string]string{
		"windows":         "alt-tab",
		"Alt-Tab":         "Alt-Tab",
		"open/programs":   "open/programs",
		"open/ws-entries": "open/programs",
		"nothing":         "nothing",
	} {
		if got := strings.Join(p.open(startFolder(open)), "/"); got != want {
			t.Errorf("--open %s opens %s; want %s", open, got, want)
		}
	}

	cfg := core.Config{Layout: "reverse", HidePalette: true, TreeMode: true, Tiered: true, DepthPenalty: 5}
	cfg.StartFolder = p.open(startFolder("windows"))
	s, searchCols := core.NewState(items, cfg)
	s.TopCtx().TreeExpanded = map[int]bool{}
	if !core.EnterFolder(s, cfg.StartFolder, cfg, searchCols) {
		t.Fatalf("--open windows found no folder at %v", cfg.StartFolder)
	}
}

// tmux-strip's palette is told the tab the popup is over as --pane and --client,
// before its folder path: it no longer reads TMUX_PANE or TMUX_CLIENT (ATT-55).
func TestStripPaletteIsToldTheTab(t *testing.T) {
	helperLine(t) // sets FZT_TEST_HELPER for the copy
	exe, err := os.Executable()
	if err != nil {
		t.Fatal(err)
	}
	data, err := os.ReadFile(exe)
	if err != nil {
		t.Fatal(err)
	}
	strip := filepath.Join(t.TempDir(), "tmux-strip"+filepath.Ext(exe))
	if err := os.WriteFile(strip, data, 0o755); err != nil {
		t.Fatal(err)
	}
	tab := func() popupTab { return popupTab{pane: "%7", client: "/dev/pts/3"} }
	items := []core.Item{
		{Fields: []string{"strip"}, ParentIdx: -1, Action: &core.ItemAction{Type: "command", Target: "folder:" + joinArgs(strip, "palette", "prs")}},
	}
	p := &commandFolders{tab: tab}
	p.reset(items)

	var got []string
	for _, row := range p.LoadChildren(itemPath(items, 0)) {
		got = append(got, row.Fields[0])
	}
	if want := []string{"--pane", "%7", "--client", "/dev/pts/3", "prs"}; strings.Join(got, " ") != strings.Join(want, " ") {
		t.Errorf("palette was told %q, want %q", got, want)
	}
}

func TestWithTabLeavesOtherProgramsAlone(t *testing.T) {
	tab := popupTab{pane: "%2", client: "c"}
	for _, args := range [][]string{{"tmux-strip", "menu"}, {"other", "palette"}, {"tmux-strip"}} {
		if got := withTab(args, tab); strings.Join(got, " ") != strings.Join(args, " ") {
			t.Errorf("withTab(%q) = %q", args, got)
		}
	}
	if got := withTab([]string{`C:\x\TMUX-STRIP.EXE`, "palette"}, popupTab{client: "c"}); strings.Join(got, " ") != `C:\x\TMUX-STRIP.EXE palette --client c` {
		t.Errorf("a pane the world didn't name is left out: %q", got)
	}
	// The world's file with the role first (a tool: reference, ordos.md 2.1) is the same role.
	if got := withTab([]string{`C:\w\ordos.exe`, "tmux-strip", "palette", "prs"}, tab); strings.Join(got, " ") != `C:\w\ordos.exe tmux-strip palette --pane %2 --client c prs` {
		t.Errorf("tmux-strip run as the world's role: %q", got)
	}
	if got := withTab([]string{`C:\w\ordos.exe`, "other", "palette"}, tab); len(got) != 3 {
		t.Errorf("another role was told the tab: %q", got)
	}
}
