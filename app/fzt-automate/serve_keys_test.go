package fztautomate

// A menu open in the resident when a move starts (ATT-55, FZTA-27): the old
// resident keeps every menu it has until each ends, so what is tested here is
// that an open menu writes only what changed, takes keys whatever its output
// is doing, and ends without waiting on the world.

import (
	"context"
	"io"
	"strings"
	"testing"

	at "forgejo.romaine.life/romaine-life/at-protocol/gen/go"
)

// An open menu writes a frame only when what it shows changes: a key that
// changes nothing writes nothing, so the next frame is the next change's.
// (That nothing is written with no key at all is fzt-terminal's
// TestMenuShowsOnlyChangedFrames: the menu arms no timer while still.) Each
// write of the menu's screen opens with the synchronised-output start.
func TestServedMenuWritesOnlyChangedFrames(t *testing.T) {
	_, p := inProcess(t, listMenu)
	_ = p.send.write(frameOpen, 1, openFrame(40, 10, nil, ""))
	p.awaitDrawn(1, "beta")
	_ = p.send.write(frameInput, 1, []byte("x"))
	p.awaitDrawn(1, "x")                                // every frame from the menu's start is read
	_ = p.send.write(frameInput, 1, []byte("\x1b[24~")) // F12, which changes nothing
	_ = p.send.write(frameInput, 1, []byte("z"))
	p.awaitDrawn(1, "z")
	if n := strings.Count(p.drawn[1].String(), "\x1b[?2026h"); n != 1 {
		t.Fatalf("%d screens written for F12 then z, want 1 (z's): %q", n, p.drawn[1].String())
	}
}

// The resident takes a menu's keys while the menu's output is waiting on the
// pipe: nothing reads what it draws until every key has been sent, and each
// send returns only once the resident has read it. Once the output is read,
// the menu answers every key in order.
func TestServedMenuTakesKeysWhileItsOutputWaits(t *testing.T) {
	ti, err := servedTerminfo()
	if err != nil {
		t.Fatal(err)
	}
	inR, inW := io.Pipe()
	outR, outW := io.Pipe()
	s := newServer(outW, listMenu, ti)
	go func() { _ = s.serve(inR) }()
	t.Cleanup(func() { inW.Close(); outR.Close() })
	if kind, _, _, err := readFrame(outR); err != nil || kind != frameUp {
		t.Fatalf("first frame %q (%v), want 'U'", kind, err)
	}
	send := &frameWriter{w: inW}
	if err := send.write(frameOpen, 1, openFrame(40, 10, nil, "")); err != nil {
		t.Fatal(err)
	}
	for _, key := range []string{"b", "e", "t", "a", "\r"} {
		if err := send.write(frameInput, 1, []byte(key)); err != nil {
			t.Fatalf("sending %q: %v", key, err)
		}
	}
	p := newPeer(t, inW, outR)
	if code, out := p.awaitExit(1); code != 0 || out != "beta" {
		t.Fatalf("exit %d with %q, want 0 with beta", code, out)
	}
}

// heldWorld is a world that takes a setting and doesn't answer until released,
// as a sessions role busy with a move might not.
type heldWorld struct {
	sessions
	asked   chan *at.SetOption
	release chan struct{}
}

func (w *heldWorld) SetOption(_ context.Context, r *at.SetOption) error {
	w.asked <- r
	<-w.release
	return nil
}

// The popup ends as soon as Escape closes it, with its done mark's request to
// the world still unanswered: the resident's 'X' never waits on the world.
func TestServedPopupEndsWithoutWaitingOnTheWorld(t *testing.T) {
	t.Setenv("FZT_CONFIG_DIR", t.TempDir())
	held := &heldWorld{asked: make(chan *at.SetOption, 16), release: make(chan struct{})}
	old := world
	world = held
	t.Cleanup(func() { close(held.release); world = old })

	_, p := inProcess(t, serveMenu)
	rows := "0\tnew-window\tOpen a window\t\t7\twindow\n"
	_ = p.send.write(frameOpen, 1, openFrame(80, 24, []string{"--popup", "--client", "/dev/pts/3", "--open", "tmux"}, rows))
	p.awaitDrawn(1, "new-window")
	<-held.asked // the opening clear, which the world holds
	// Escape leaves the tmux folder the popup opened in, then closes the menu.
	_ = p.send.write(frameInput, 1, []byte("\x1b[27u"))
	_ = p.send.write(frameInput, 1, []byte("\x1b[27u"))
	if code, out := p.awaitExit(1); code != 0 || out != "" {
		t.Fatalf("exit %d with %q, want 0 with no pick", code, out)
	}
}
