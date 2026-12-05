package fztautomate

import (
	"bytes"
	"strings"
	"testing"

	"forgejo.romaine.life/ordos/fzt-terminal/tui"
	"forgejo.romaine.life/ordos/fzt/core"
	"github.com/gdamore/tcell/v2"
)

// `palette open`'s rows: depth, name, description, hint, id, tags.
const paletteRows = "0\tpane split\tSplit a pane\t\t0\tpane split,tab\n" +
	"0\ttab rename\tRename the tab\tnew name\t1\n" +
	"0\tmove-tab\tMove this tab\t\t2\n" +
	"1\tsession-a\t\t\t3\n" +
	"1\tsession-b\t\t\t4\n" +
	"0\treopen-tab\tReopen the tab closed last\t\t5\n"

func TestGraftPaletteBuildsTheFolder(t *testing.T) {
	rows, err := readPaletteRows(strings.NewReader(strings.ReplaceAll(paletteRows, "\n", "\r\n")))
	if err != nil {
		t.Fatal(err)
	}
	menu := []core.Item{{Fields: []string{"lights"}, ParentIdx: -1, PropertyOf: -1}}
	items := graftPalette(menu, rows)

	folder := items[1]
	if folder.Fields[0] != paletteFolder || !folder.HasChildren || !folder.Injected || folder.Depth != 0 || !folder.TagDefault {
		t.Fatalf("palette folder = %+v", folder)
	}
	var names []string
	for _, c := range folder.Children {
		names = append(names, items[c].Fields[0])
	}
	if strings.Join(names, ",") != "pane split,tab rename,move-tab,reopen-tab" {
		t.Fatalf("palette folder holds %v", names)
	}
	if got := strings.Join(items[2].Tags, "|"); got != "pane|split|tab" {
		t.Fatalf("pane split tags = %q", got)
	}
	if len(items[3].Tags) != 0 {
		t.Fatalf("a row with no tags got %v", items[3].Tags)
	}
	rename, move := items[3], items[4]
	if rename.Input != "new name" || rename.Action.Target != "1" || rename.Path != paletteFolder+" › tab rename" {
		t.Fatalf("tab rename = %+v", rename)
	}
	if !move.HasChildren || move.Action != nil || len(move.Children) != 2 || items[move.Children[0]].Depth != 2 {
		t.Fatalf("move-tab sub-menu = %+v", move)
	}
	for _, it := range items[1:] {
		if !it.Injected {
			t.Fatalf("%s would be saved to the cloud menu", it.Fields[0])
		}
		if it.Palette {
			t.Fatalf("%s would run as a : palette command, not go back to the sessions role", it.Fields[0])
		}
	}
}

// A saved menu entry named savedPaletteFolder is the folder: its entries stay
// first and saved, and the palette's rows join them (TMUX-206).
func TestGraftPaletteJoinsTheMenusSavedEntry(t *testing.T) {
	rows, _ := readPaletteRows(strings.NewReader(paletteRows))
	menu := []core.Item{
		{Fields: []string{savedPaletteFolder, "Tabs"}, ParentIdx: -1, PropertyOf: -1, HasChildren: true, Children: []int{1}, Path: savedPaletteFolder},
		{Fields: []string{"strip"}, Depth: 1, ParentIdx: 0, PropertyOf: -1, Path: savedPaletteFolder + " › strip"},
	}
	items := graftPalette(menu, rows)
	folders := 0
	for _, it := range items {
		if it.ParentIdx == -1 && it.Fields[0] == savedPaletteFolder {
			folders++
		}
	}
	if folders != 1 {
		t.Fatalf("%d palette folders", folders)
	}
	folder := items[0]
	if folder.Injected || items[1].Injected || !folder.TagDefault {
		t.Fatalf("the menu's saved palette entry = %+v, strip = %+v", folder, items[1])
	}
	var names []string
	for _, c := range folder.Children {
		names = append(names, items[c].Fields[0])
	}
	if strings.Join(names, ",") != "strip,pane split,tab rename,move-tab,reopen-tab" {
		t.Fatalf("palette folder holds %v", names)
	}
	if items[2].Path != savedPaletteFolder+" › pane split" || !items[2].Injected {
		t.Fatalf("a palette row = %+v", items[2])
	}
}

func TestGraftPaletteWithoutRowsAddsNothing(t *testing.T) {
	menu := []core.Item{{Fields: []string{"lights"}, ParentIdx: -1, PropertyOf: -1}}
	if got := graftPalette(menu, nil); len(got) != 1 {
		t.Fatalf("no rows added %d items", len(got)-1)
	}
}

// A palette row goes back to `palette open` as its id (and typed text), and
// the popup closes so the sessions role can run it on the tab.
func TestPalettePickGoesBackToTheSessionsRole(t *testing.T) {
	rows, _ := readPaletteRows(strings.NewReader(paletteRows))
	items := graftPalette(nil, rows)
	for _, c := range []struct {
		pick tui.Pick
		want string
	}{
		{tui.Pick{Kind: "select", Item: items[1]}, "0\n"},
		{tui.Pick{Kind: "input", Item: items[2], Text: "logs"}, "1\tlogs\n"},
	} {
		var out bytes.Buffer
		m := &popupMenu{out: &out, overruns: map[string]bool{}}
		live := &fakeLive{}
		m.onPick(c.pick, live)
		if out.String() != c.want || !live.closed {
			t.Fatalf("%s: printed %q closed %v, want %q and closed", c.pick.Item.Fields[0], out.String(), live.closed, c.want)
		}
	}
}

// Enter on a palette row reaches the popup as a pick (FZT-73): a row that asks
// for text opens the text box, and one that doesn't is selected. Both were
// dropped as unknown : palette commands.
func TestEnterOnAPaletteRowPicksIt(t *testing.T) {
	enter := func(query string) (*core.State, string) {
		rows, _ := readPaletteRows(strings.NewReader(paletteRows))
		cfg := core.Config{Layout: "reverse", HidePalette: true, TreeMode: true, Tiered: true, DepthPenalty: 5, AcceptNth: []int{1}}
		s, searchCols := core.NewState(graftPalette(nil, rows), cfg)
		ctx := s.TopCtx()
		ctx.TreeExpanded = make(map[int]bool)
		ctx.QueryExpanded = make(map[int]bool)
		ctx.TreeCursor = -1
		for _, ch := range query {
			core.HandleUnifiedKeyResult(s, tcell.KeyRune, ch, false, cfg, searchCols)
		}
		r := core.HandleUnifiedKeyResult(s, tcell.KeyEnter, 0, false, cfg, searchCols)
		return s, tui.ProcessAction(s, r.Action)
	}
	if s, action := enter("tab rename"); action != "" || s.PromptPlaceholder != "new name" {
		t.Fatalf("Enter on tab rename: action %q, text box hint %q; want its text box", action, s.PromptPlaceholder)
	}
	if _, action := enter("reopen-tab"); !strings.HasPrefix(action, "select:") {
		t.Fatalf("Enter on reopen-tab: action %q, want it selected", action)
	}
}

// Inside the palette folder, where Ctrl+B opens the menu, a query searches by
// tag with tag mode off: "pane" resolves to pane split's tag. At the root the
// same query is a name search (TMUX-196).
func TestPaletteFolderSearchesByTag(t *testing.T) {
	search := func(inside bool) *core.TreeContext {
		rows, _ := readPaletteRows(strings.NewReader(paletteRows))
		menu := []core.Item{{Fields: []string{"lights"}, ParentIdx: -1, PropertyOf: -1}}
		cfg := core.Config{Layout: "reverse", HidePalette: true, TreeMode: true, Tiered: true, DepthPenalty: 5, AcceptNth: []int{1}}
		s, searchCols := core.NewState(graftPalette(menu, rows), cfg)
		ctx := s.TopCtx()
		ctx.TreeExpanded = make(map[int]bool)
		ctx.QueryExpanded = make(map[int]bool)
		ctx.TreeCursor = -1
		if inside && !core.EnterFolder(s, []string{paletteFolder}, cfg, searchCols) {
			t.Fatal("no palette folder to enter")
		}
		for _, ch := range "pane" {
			core.HandleUnifiedKeyResult(s, tcell.KeyRune, ch, false, cfg, searchCols)
		}
		return s.TopCtx()
	}
	ctx := search(true)
	if !core.TagSearchActive(ctx) || ctx.TagTerms[0].Tag != "pane" || len(ctx.Filtered) != 1 || ctx.Filtered[0].Fields[0] != "pane split" {
		t.Fatalf("inside the palette folder, pane: tag terms %v, %d results; want the tag pane and pane split", ctx.TagTerms, len(ctx.Filtered))
	}
	if ctx := search(false); core.TagSearchActive(ctx) {
		t.Fatalf("at the root, pane searched by tag with tag mode off: %v", ctx.TagTerms)
	}
}

// --open tmux/nav/tab opens the popup inside the nav folder's tab list
// (TMUX-202), and Enter picks a tab there.
func TestOpenAtANestedFolder(t *testing.T) {
	const navRows = "0\tnav\tGo to a tab or session\t\t0\n" +
		"1\ttab\t\t\t1\n" +
		"2\tw1\t\t\t2\n" +
		"2\tw2\t\t\t3\n" +
		"2\tw3\t\t\t4\n" +
		"1\tsession\t\t\t5\n" +
		"2\ts1\t\t\t6\n"
	if path := startFolder(""); path != nil {
		t.Fatalf("startFolder with no folder = %v; want nothing", path)
	}
	rows, _ := readPaletteRows(strings.NewReader(navRows))
	cfg := core.Config{Layout: "reverse", HidePalette: true, TreeMode: true, Tiered: true, DepthPenalty: 5, AcceptNth: []int{1}}
	cfg.StartFolder = startFolder(paletteFolder + "/nav/tab")
	s, searchCols := core.NewState(graftPalette(nil, rows), cfg)
	ctx := s.TopCtx()
	ctx.TreeExpanded = make(map[int]bool)
	ctx.QueryExpanded = make(map[int]bool)
	ctx.TreeCursor = -1
	if !core.EnterFolder(s, cfg.StartFolder, cfg, searchCols) {
		t.Fatalf("no folder %v", cfg.StartFolder)
	}
	visible := core.TreeVisibleItems(s)
	var names []string
	for i, v := range visible {
		names = append(names, v.Item.Fields[0])
		if v.Item.Fields[0] == "w2" {
			ctx.TreeCursor = i
		}
	}
	if !strings.Contains(strings.Join(names, ","), "tab,w1,w2,w3") {
		t.Fatalf("the tab folder is not open: %v", names)
	}
	r := core.HandleUnifiedKeyResult(s, tcell.KeyEnter, 0, false, cfg, searchCols)
	if action := tui.ProcessAction(s, r.Action); !strings.HasPrefix(action, "select:") {
		t.Fatalf("Enter on w2: action %q, want it picked", action)
	}
	if got := palettePick(visible[ctx.TreeCursor].Item, "", false); got != "3" {
		t.Fatalf("w2 goes back to the sessions role as %q, want its id 3", got)
	}
}

// A row the sessions role coloured (a tab by its Claude state, TMUX-205) is drawn in
// its colours and searched and picked by its plain text.
func TestPaletteRowColours(t *testing.T) {
	const coloured = "0\ttab-nav\tGo to a tab\t\t0\n" +
		"1\t1\t\x1b[38;2;57;186;230mbuild\x1b[39m\t\t1\n" +
		"1\t2\t[edit]\t\t2\n"
	rows, _ := readPaletteRows(strings.NewReader(coloured))
	items := graftPalette(nil, rows)
	build, edit := items[2], items[3]
	if build.Fields[1] != "build" || build.Path != paletteFolder+" › tab-nav › 1" {
		t.Fatalf("a coloured row's text = %q, path %q", build.Fields[1], build.Path)
	}
	if len(build.StyledFields) != 2 || len(build.StyledFields[1]) != len("build") {
		t.Fatalf("a coloured row's styles = %v", build.StyledFields)
	}
	if fg, _, _ := build.StyledFields[1][0].Style.Decompose(); fg != tcell.NewRGBColor(57, 186, 230) {
		t.Fatalf("build is drawn in %v, want #39bae6", fg)
	}
	if edit.StyledFields != nil {
		t.Fatalf("a row with no colour has styles %v", edit.StyledFields)
	}
}
