package fztautomate

import (
	"context"
	"io"
	"os"
	"path/filepath"
	"reflect"
	"strings"
	"testing"
	"time"

	"forgejo.romaine.life/ordos/fzt-terminal/tui"
	"forgejo.romaine.life/ordos/fzt/core"
	"github.com/gdamore/tcell/v2"
)

var _ core.SearchedProvider = (*commandFolders)(nil)

// Only the windows folder is listed for a search from the top: the reboot
// folder's restart, the installed programs and a program's folder exist only
// once opened (FT-19).
func TestOnlyTheWindowsFolderIsSearched(t *testing.T) {
	items, err := core.LoadYAMLFromString(`
- name: alt-tab
  action: folder:windows
- name: open
  children:
    - name: everything
      action: folder:programs
    - name: windows again
      action: folder:windows
- name: reboot
  action: folder:reboot
- name: strip
  action: folder:strip --rows
`)
	if err != nil {
		t.Fatal(err)
	}
	got := newCommandFolders(items).SearchedFolders()
	want := []string{"alt-tab", filepath.Join("open", "windows again")}
	if !reflect.DeepEqual(got, want) {
		t.Fatalf("searched folders %q, want %q", got, want)
	}
}

// screenText is everything on a simulated screen.
func screenText(s tcell.SimulationScreen) string {
	cells, w, _ := s.GetContents()
	var b strings.Builder
	for i, c := range cells {
		if i%w == 0 {
			b.WriteByte('\n')
		}
		if len(c.Runes) > 0 {
			b.WriteRune(c.Runes[0])
		}
	}
	return b.String()
}

// In the popup, typing a program's name at the top and pressing Enter
// switches to its open window, though the alt-tab folder was never opened and
// the program's own entry, lower in the menu, ties with it (FT-19).
func TestPopupSearchFindsAnOpenWindow(t *testing.T) {
	focused := make(chan string, 1)
	testBuiltin(t, &builtin{name: "zz-windows", searched: true, rows: func(context.Context, []string) ([]folderRow, error) {
		return []folderRow{
			{name: "chrome", description: "Inbox", action: "zz-focus 11"},
			{name: "discord", description: "Friends - Discord", action: "zz-focus 22"},
		}, nil
	}})
	testBuiltin(t, &builtin{name: "zz-focus", run: func(_ context.Context, _ io.Writer, args []string) (string, error) {
		focused <- strings.Join(args, " ")
		return "", nil
	}})
	testBuiltin(t, &builtin{name: "zz-launch", run: func(context.Context, io.Writer, []string) (string, error) {
		focused <- "launched"
		return "", nil
	}})
	dir := t.TempDir()
	cache := filepath.Join(dir, menuCacheFile)
	if err := os.WriteFile(cache, []byte(`
- name: alt-tab
  description: Switch to an open window
  action: folder:zz-windows
- name: open
  description: Open a program, or switch to it if open
  children:
    - name: discord
      description: Discord
      action: zz-launch
      quick: true
`), 0o644); err != nil {
		t.Fatal(err)
	}
	folders := &commandFolders{}
	o := menuOptions{title: "test", header: "Name	Description", popup: true}
	items, err := loadMenu(cache, o.header, nil, folders)
	if err != nil {
		t.Fatal(err)
	}
	cfg := menuConfig(o, dir, folders)
	m := &popupMenu{cfgDir: dir, out: io.Discard, load: func() ([]core.Item, int, error) { return items, 0, nil }}
	screen := tcell.NewSimulationScreen("")
	screen.SetSize(100, 30)
	lives := make(chan *tui.Live, 1)
	done := make(chan error, 1)
	go func() { done <- runPopup(m, items, cfg, screen, func(l *tui.Live) { lives <- l }) }()
	live := <-lives
	t.Cleanup(func() {
		live.Close()
		<-done
	})

	for _, r := range "discord" {
		screen.InjectKey(tcell.KeyRune, r, tcell.ModNone)
	}
	deadline := time.Now().Add(5 * time.Second)
	for !strings.Contains(screenText(screen), "Friends - Discord") {
		if time.Now().After(deadline) {
			t.Fatalf("the discord window never showed:%s", screenText(screen))
		}
		time.Sleep(20 * time.Millisecond)
	}
	screen.InjectKey(tcell.KeyEnter, 0, tcell.ModNone)
	select {
	case got := <-focused:
		if got != "22" {
			t.Fatalf("Enter ran %q, want the discord window's focus 22", got)
		}
	case <-time.After(5 * time.Second):
		t.Fatal("Enter ran nothing")
	}
}
