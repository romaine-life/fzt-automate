package fztautomate

import (
	"bufio"
	"io"
	"regexp"
	"strconv"
	"strings"
	"unicode"

	"forgejo.romaine.life/ordos/fzt/core"
)

var hasScheme = regexp.MustCompile(`^[a-zA-Z][a-zA-Z0-9+.-]*:`)

// withScheme gives a bookmark saved without one ("photos.google.com") https.
func withScheme(target string) string {
	if hasScheme.MatchString(target) {
		return target
	}
	return "https://" + target
}

const (
	// paletteFolder is the label of the folder the sessions role's palette rows
	// are grafted into, and savedPaletteFolder the name of a saved top-level
	// menu entry that is that folder (the strip, TMUX-206). Both are still
	// "tmux": what the folder is called now is Nelson's to say (ORD-23).
	paletteFolder      = "tmux"
	savedPaletteFolder = "tmux"
	// paletteAction is the action type of a row the sessions role supplied: its
	// target is the row's id, which the sessions role runs on the tab the menu
	// was opened over.
	paletteAction = "palette"
)

// readPaletteRows reads `palette open`'s rows: depth, name, description, the
// hint of a row that asks for text, id and tags, separated by tabs.
func readPaletteRows(r io.Reader) ([]string, error) {
	var rows []string
	sc := bufio.NewScanner(r)
	sc.Buffer(make([]byte, 64*1024), 1024*1024)
	for sc.Scan() {
		if line := strings.TrimRight(sc.Text(), "\r"); line != "" {
			rows = append(rows, line)
		}
	}
	return rows, sc.Err()
}

// graftPalette appends the sessions role's palette rows to the menu as its
// paletteFolder. The rows are built by the sessions role on each press, so they
// are never saved to the cloud menu. Inside it, search goes by tag
// (core.TagSearchOn). A top-level menu entry named savedPaletteFolder is that
// folder: its own entries (the strip, TMUX-206) come first and are saved as
// menu entries, and the palette's rows join them.
func graftPalette(items []core.Item, rows []string) []core.Item {
	if len(rows) == 0 {
		return items
	}
	folder := -1
	for i, it := range items {
		if it.ParentIdx == -1 && len(it.Fields) > 0 && it.Fields[0] == savedPaletteFolder {
			folder = i
			break
		}
	}
	if folder == -1 {
		folder = len(items)
		items = append(items, core.Item{
			Fields:     []string{paletteFolder, "Tabs, windows and everything tmux offers"},
			ParentIdx:  -1,
			Path:       paletteFolder,
			PropertyOf: -1,
			Injected:   true,
		})
	}
	items[folder].HasChildren = true
	// Searched by tag inside, with tag mode off elsewhere (TMUX-196).
	items[folder].TagDefault = true
	stack := []int{folder} // stack[d] is the parent of a row at depth d
	for _, line := range rows {
		f := strings.Split(line, "\t")
		if len(f) < 5 {
			continue
		}
		depth, err := strconv.Atoi(f[0])
		if err != nil || depth < 0 || depth >= len(stack) {
			continue
		}
		stack = stack[:depth+1]
		parent := stack[depth]
		fields, styled := paletteFields(f[1], f[2])
		idx := len(items)
		items = append(items, core.Item{
			Fields:       fields,
			StyledFields: styled,
			Depth:        depth + 1,
			ParentIdx:    parent,
			Path:         items[parent].Path + " › " + fields[0],
			Input:        f[3],
			Action:       &core.ItemAction{Type: paletteAction, Target: f[4]},
			PropertyOf:   -1,
			Injected:     true,
		})
		if len(f) > 5 {
			// For tag search (FZT-67): separated by spaces or commas, as fzt's --tags-col.
			items[idx].Tags = strings.FieldsFunc(f[5], func(r rune) bool { return r == ',' || unicode.IsSpace(r) })
		}
		items[parent].Children = append(items[parent].Children, idx)
		if parent != folder {
			// A row with rows under it is a sub-menu: entering it is the pick.
			items[parent].HasChildren = true
			items[parent].Action = nil
			items[parent].Input = ""
		}
		stack = append(stack, idx)
	}
	return items
}

// paletteFields is a row's name and description, the description only if it has
// one. The sessions role colours some of them (a tab by its Claude state, TMUX-205) with
// SGR codes: the fields are the plain text, which search matches, and the
// colours go to StyledFields for drawing, which is nil for a row with none.
func paletteFields(name, desc string) ([]string, [][]core.StyledRune) {
	raw := []string{name}
	if desc != "" {
		raw = append(raw, desc)
	}
	fields := make([]string, len(raw))
	coloured := false
	for i, r := range raw {
		fields[i] = core.StripANSI(r)
		if fields[i] != r {
			coloured = true
		}
	}
	if !coloured {
		return fields, nil
	}
	styled := make([][]core.StyledRune, len(raw))
	for i, r := range raw {
		styled[i] = core.ParseANSI(r)
	}
	return fields, styled
}

// palettePick is what `palette open` reads back for a palette row: its id, and
// the typed text for a row that asks for it.
func palettePick(item core.Item, text string, hasInput bool) string {
	if hasInput {
		return item.Action.Target + "\t" + text
	}
	return item.Action.Target
}
