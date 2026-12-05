package fztautomate

import (
	"bytes"
	"encoding/binary"
	"errors"
	"io"
	"os"
	"os/exec"
	"path/filepath"
	"strings"
	"testing"
	"time"

	"forgejo.romaine.life/ordos/fzt-terminal/tui"
	"forgejo.romaine.life/ordos/fzt/core"
	"github.com/gdamore/tcell/v2"
	"github.com/gdamore/tcell/v2/terminfo"
)

// openFrame is an 'O' frame's payload, as the sessions role builds it.
func openFrame(cols, rows int, args []string, stdin string) []byte {
	p := u32(uint32(cols))
	p = append(p, u32(uint32(rows))...)
	p = append(p, u32(uint32(len(args)))...)
	for _, a := range args {
		p = append(p, u32(uint32(len(a)))...)
		p = append(p, a...)
	}
	p = append(p, u32(uint32(len(stdin)))...)
	return append(p, stdin...)
}

type frame struct {
	kind    byte
	id      uint32
	payload []byte
}

// peer is the sessions role's side of a server: it sends frames and collects what comes back.
type peer struct {
	t      *testing.T
	send   *frameWriter
	frames chan frame
	drawn  map[uint32]*bytes.Buffer
}

func newPeer(t *testing.T, toServer io.Writer, fromServer io.Reader) *peer {
	p := &peer{t: t, send: &frameWriter{w: toServer}, frames: make(chan frame, 1024), drawn: map[uint32]*bytes.Buffer{}}
	go func() {
		defer close(p.frames)
		for {
			kind, id, payload, err := readFrame(fromServer)
			if err != nil {
				return
			}
			p.frames <- frame{kind, id, payload}
		}
	}()
	return p
}

// await reads frames until want accepts one, keeping what each menu drew.
func (p *peer) await(what string, want func(frame) bool) frame {
	p.t.Helper()
	timeout := time.After(10 * time.Second)
	for {
		select {
		case f, ok := <-p.frames:
			if !ok {
				p.t.Fatalf("the server ended while waiting for %s", what)
			}
			if f.kind == frameDraw {
				if p.drawn[f.id] == nil {
					p.drawn[f.id] = &bytes.Buffer{}
				}
				p.drawn[f.id].Write(f.payload)
			}
			if want(f) {
				return f
			}
		case <-timeout:
			p.t.Fatalf("no %s within 10 s", what)
		}
	}
}

// awaitDrawn waits until menu id has drawn text since the last call.
func (p *peer) awaitDrawn(id uint32, text string) {
	p.t.Helper()
	if b := p.drawn[id]; b != nil {
		b.Reset()
	}
	p.await("a draw showing "+text, func(f frame) bool {
		return f.kind == frameDraw && f.id == id && strings.Contains(p.drawn[id].String(), text)
	})
}

func (p *peer) awaitExit(id uint32) (int, string) {
	p.t.Helper()
	f := p.await("the menu's exit", func(f frame) bool { return f.kind == frameExit && f.id == id })
	if len(f.payload) < 4 {
		p.t.Fatalf("exit frame of %d bytes", len(f.payload))
	}
	return int(binary.LittleEndian.Uint32(f.payload)), string(f.payload[4:])
}

// The popup menu runs in fzt-automate --serve as the sessions role opens it: the palette's rows
// in, a frame of input, and the palette row's pick back with the exit.
func TestServedPopupPicksPaletteRow(t *testing.T) {
	cmd := exec.Command(os.Args[0], serveArg)
	cmd.Env = append(os.Environ(), "FZT_TEST_HELPER=1", "FZT_CONFIG_DIR="+t.TempDir())
	toServer, err := cmd.StdinPipe()
	if err != nil {
		t.Fatal(err)
	}
	fromServer, err := cmd.StdoutPipe()
	if err != nil {
		t.Fatal(err)
	}
	if err := cmd.Start(); err != nil {
		t.Fatal(err)
	}
	t.Cleanup(func() {
		toServer.Close()
		_ = cmd.Wait()
	})
	p := newPeer(t, toServer, fromServer)

	rows := "0\ttab new\tOpen a tab\t\t7\ttab\n"
	_ = p.send.write(frameOpen, 1, openFrame(80, 24, []string{"--popup", "--open", paletteFolder}, rows))
	p.awaitDrawn(1, "tab new")
	_ = p.send.write(frameInput, 1, []byte("\r"))
	code, out := p.awaitExit(1)
	if code != 0 || strings.TrimSpace(out) != "7" {
		t.Fatalf("exit %d with %q, want 0 with the row's id 7", code, out)
	}

	// Closing the sessions role's end ends the server.
	toServer.Close()
	done := make(chan error, 1)
	go func() { done <- cmd.Wait() }()
	select {
	case err := <-done:
		if err != nil {
			t.Fatalf("the server ended with %v", err)
		}
	case <-time.After(10 * time.Second):
		t.Fatal("the server kept running after its input closed")
	}
}

// inProcess runs a server in the test with run standing in for the menu.
func inProcess(t *testing.T, run runFunc) (*server, *peer) {
	t.Helper()
	ti, err := servedTerminfo()
	if err != nil {
		t.Fatal(err)
	}
	inR, inW := io.Pipe()
	outR, outW := io.Pipe()
	s := newServer(outW, run, ti)
	go func() { _ = s.serve(inR) }()
	t.Cleanup(func() { inW.Close(); outR.Close() })
	return s, newPeer(t, inW, outR)
}

// listMenu is a menu of two rows that prints its pick.
func listMenu(_ openRequest, mio menuIO) int {
	items, err := core.LoadYAMLFromString("- name: alpha\n- name: beta\n")
	if err != nil {
		return 1
	}
	pick, err := tui.RunOn(mio.screen, items, tui.Config{TreeMode: true, Tiered: true})
	if err != nil {
		return 1
	}
	if pick.Kind == "cancel" {
		return 130
	}
	if len(pick.Item.Fields) > 0 {
		io.WriteString(mio.stdout, pick.Item.Fields[0])
	}
	return 0
}

// Closing a popup in the sessions role ends its menu, and the server says so.
func TestServeCloseEndsMenu(t *testing.T) {
	_, p := inProcess(t, func(_ openRequest, mio menuIO) int {
		items, _ := core.LoadYAMLFromString("- name: alpha\n")
		cfg := tui.Config{TreeMode: true, Tiered: true}
		_ = tui.RunLoopOn(mio.screen, items, cfg, mio.live, func(tui.Pick, *tui.Live) {})
		return 0
	})
	_ = p.send.write(frameOpen, 3, openFrame(40, 10, nil, ""))
	p.awaitDrawn(3, "alpha")
	_ = p.send.write(frameClose, 3)
	p.awaitExit(3)
}

// Two menus open at once each draw and answer on their own.
func TestServeTwoMenus(t *testing.T) {
	_, p := inProcess(t, listMenu)
	_ = p.send.write(frameOpen, 1, openFrame(40, 10, nil, ""))
	p.awaitDrawn(1, "beta")
	_ = p.send.write(frameOpen, 2, openFrame(40, 10, nil, ""))
	p.awaitDrawn(2, "beta")
	_ = p.send.write(frameInput, 2, []byte("bet"))
	p.awaitDrawn(2, "bet")
	_ = p.send.write(frameInput, 2, []byte("\r"))
	if code, out := p.awaitExit(2); code != 0 || out != "beta" {
		t.Fatalf("menu 2: exit %d with %q, want beta", code, out)
	}
	_ = p.send.write(frameInput, 1, []byte("\r"))
	if code, out := p.awaitExit(1); code != 0 || out != "alpha" {
		t.Fatalf("menu 1: exit %d with %q, want alpha", code, out)
	}
}

// A menu the sessions role asks for that is neither the popup nor a picker is refused with
// exit 2.
func TestServeRefusesOtherMenus(t *testing.T) {
	_, p := inProcess(t, serveMenu)
	_ = p.send.write(frameOpen, 4, openFrame(40, 10, []string{"--run"}, ""))
	if code, _ := p.awaitExit(4); code != 2 {
		t.Fatalf("exit %d, want 2", code)
	}
	if !strings.Contains(p.drawn[4].String(), "tmux asked the at menu for something it doesn't draw") {
		t.Fatalf("drew %q, want the reason", p.drawn[4].String())
	}
}

// The sessions role sends Escape as kitty's (CSI 27 u), which the menu reads as Escape
// with no wait for a sequence to follow.
func TestServedEscape(t *testing.T) {
	tty := newServedTty(1, &frameWriter{w: io.Discard}, 40, 10)
	ti, err := servedTerminfo()
	if err != nil {
		t.Fatal(err)
	}
	screen, err := tcell.NewTerminfoScreenFromTtyTerminfo(tty, ti)
	if err != nil {
		t.Fatal(err)
	}
	if err := screen.Init(); err != nil {
		t.Fatal(err)
	}
	defer screen.Fini()
	tty.input([]byte("\x1b[27u"))
	for {
		if k, ok := screen.PollEvent().(*tcell.EventKey); ok {
			if k.Key() != tcell.KeyEsc {
				t.Fatalf("key %v, want Escape", k.Name())
			}
			return
		}
	}
}

// A script's picker runs in fzt-automate --serve as the sessions role's picker open starts
// it: the script's rows in, and its pick back with the exit, as fzt.exe would
// print it. A row's relative path is read from the caller's folder, which the sessions role
// sends after the rows.
func TestServedPicker(t *testing.T) {
	cmd := exec.Command(os.Args[0], serveArg)
	cmd.Env = append(os.Environ(), "FZT_TEST_HELPER=1", "FZT_CONFIG_DIR="+t.TempDir())
	toServer, err := cmd.StdinPipe()
	if err != nil {
		t.Fatal(err)
	}
	fromServer, err := cmd.StdoutPipe()
	if err != nil {
		t.Fatal(err)
	}
	if err := cmd.Start(); err != nil {
		t.Fatal(err)
	}
	t.Cleanup(func() {
		toServer.Close()
		_ = cmd.Wait()
	})
	p := newPeer(t, toServer, fromServer)

	dir := t.TempDir()
	if err := os.Mkdir(filepath.Join(dir, "beta"), 0o755); err != nil {
		t.Fatal(err)
	}
	open := openFrame(60, 12, []string{pickArg, "--layout", "reverse", "--title", "Which one?"}, "alpha\nbeta\n")
	open = append(open, u32(uint32(len(dir)))...)
	open = append(open, dir...)
	_ = p.send.write(frameOpen, 1, open)
	p.awaitDrawn(1, "alpha")
	_ = p.send.write(frameInput, 1, []byte("bet"))
	p.awaitDrawn(1, "bet")
	_ = p.send.write(frameInput, 1, []byte("\r"))
	code, out := p.awaitExit(1)
	if code != 0 || strings.TrimSpace(out) != "beta" {
		t.Fatalf("exit %d with %q, want 0 with beta", code, out)
	}

	// Escape cancels with fzf's 130 and no pick.
	_ = p.send.write(frameOpen, 2, openFrame(60, 12, []string{pickArg}, "alpha\n"))
	p.awaitDrawn(2, "alpha")
	_ = p.send.write(frameInput, 2, []byte("\x1b[27u"))
	if code, out := p.awaitExit(2); code != 130 || out != "" {
		t.Fatalf("exit %d with %q, want 130 with nothing", code, out)
	}
}

// The caller's folder comes after the rows; a sessions role that sends none leaves it
// empty.
func TestOpenFrameFolder(t *testing.T) {
	plain := openFrame(10, 5, []string{"a"}, "rows")
	req, err := parseOpen(plain)
	if err != nil || req.dir != "" || string(req.stdin) != "rows" {
		t.Fatalf("%+v %v", req, err)
	}
	withDir := append(append(append([]byte{}, plain...), u32(4)...), "D:/x"...)
	if req, err = parseOpen(withDir); err != nil || req.dir != "D:/x" {
		t.Fatalf("%+v %v", req, err)
	}
}

// The sessions role counts a resident up only once it says it serves (at-tmux resident.c,
// 'U'): the first frame it writes is 'U' for menu 0 with no data, written once, as it starts
// reading, and never again however many menus it serves.
func TestServeSaysItServesFirstAndOnce(t *testing.T) {
	inR, inW := io.Pipe()
	outR, outW := io.Pipe()
	done := make(chan int, 1)
	go func() { done <- serveOn(outW, inR, servedTerminfo) }()
	t.Cleanup(func() { inW.Close(); outR.Close() })
	frames := make(chan frame, 1024)
	go func() {
		defer close(frames)
		for {
			kind, id, payload, err := readFrame(outR)
			if err != nil {
				return
			}
			frames <- frame{kind, id, payload}
		}
	}()
	next := func() frame {
		t.Helper()
		select {
		case f, ok := <-frames:
			if !ok {
				t.Fatal("the server's output ended")
			}
			return f
		case <-time.After(10 * time.Second):
			t.Fatal("no frame came")
		}
		return frame{}
	}
	// Before any menu is asked of it.
	if f := next(); f.kind != frameUp || f.id != 0 || len(f.payload) != 0 {
		t.Fatalf("first frame %c for menu %d with %d bytes, want 'U' for menu 0 with no data", f.kind, f.id, len(f.payload))
	}
	// Two menus, each ending at once; nothing they bring says it serves again.
	send := &frameWriter{w: inW}
	for _, id := range []uint32{1, 2} {
		if err := send.write(frameOpen, id, openFrame(40, 10, []string{"--not-a-menu"}, "")); err != nil {
			t.Fatal(err)
		}
	}
	for exits := 0; exits < 2; {
		switch f := next(); f.kind {
		case frameUp:
			t.Fatal("it said it serves a second time")
		case frameExit:
			exits++
		}
	}
	inW.Close()
	select {
	case code := <-done:
		if code != 0 {
			t.Fatalf("serve exited %d", code)
		}
	case <-time.After(10 * time.Second):
		t.Fatal("serve kept running after its input closed")
	}
}

// A serve that fails before it can take a menu says nothing: the move then finds the copy
// ended, not up.
func TestServeThatFailsBeforeServingSaysNothing(t *testing.T) {
	var out bytes.Buffer
	code := serveOn(&out, strings.NewReader(""), func() (*terminfo.Terminfo, error) { return nil, errors.New("no terminal description") })
	if code == 0 || out.Len() != 0 {
		t.Fatalf("exited %d having written %q, want a failure and nothing written", code, out.Bytes())
	}
}
