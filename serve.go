package main

// fzt-automate --serve: fzt-automate stays running and tmux draws the menus it
// asks for (FZTA-25). Starting a program in a popup for each menu cost 60 to
// 200 ms before the menu drew; a menu in a program already running draws in
// a few. tmux starts this once, as a program with no console of its own, and
// talks to it over its standard input and output; it starts it again when it
// exits.
//
// Each message is a frame: a kind byte, the menu's number and the length of
// what follows, both four bytes little-endian, then that many bytes. tmux
// numbers the menus. From tmux:
//
//	'O' open: columns and rows (four bytes each), the number of arguments
//	    (four bytes) and each argument (its length in four bytes, then it),
//	    then what the menu reads as standard input (its length, then it),
//	    then the folder it runs for, the caller's (its length, then it; a
//	    tmux before that sent none)
//	'I' input: the bytes of a key, a click or a paste, as a terminal sends them
//	'R' resize: columns and rows
//	'C' close: tmux has closed the menu's popup; nothing more is sent for it
//
// From fzt-automate:
//
//	'D' draw: terminal output, which tmux draws in the menu's popup
//	'X' exit: the exit code (four bytes), then what the menu wrote to its
//	    standard output (a tmux row's pick)
//	'Q' quit (menu 0, nothing after): a release has replaced the installed
//	    program and no menu is open here. tmux sends this one no more menus
//	    and closes its input once the menus it has sent end, and this one
//	    exits; tmux starts the new release for the next.
//
// The arguments are fzt-automate's own, as tmux would have started it with:
// the popup menu (--popup), or a script's picker (pick and fzt's flags, run by
// tmux's display-picker), whose relative paths are the caller's folder's. When tmux closes this one's input,
// it closes any menu still open and exits.

import (
	"bytes"
	"encoding/binary"
	"errors"
	"fmt"
	"io"
	"os"
	"path/filepath"
	"sync"
	"time"

	"github.com/gdamore/tcell/v2"
	"github.com/gdamore/tcell/v2/terminfo"
	"github.com/romaine-life/fzt-terminal/picker"
	"github.com/romaine-life/fzt-terminal/tui"
	"github.com/romaine-life/logline"
)

const (
	serveArg = "--serve"
	// pickArg starts a script's picker: fzt's flags follow (fzt-terminal's
	// picker package).
	pickArg = "pick"

	frameOpen   = 'O'
	frameInput  = 'I'
	frameResize = 'R'
	frameClose  = 'C'
	frameDraw   = 'D'
	frameExit   = 'X'
	frameQuit   = 'Q'

	frameHeader = 9
	frameMax    = 64 << 20 // no frame tmux sends comes near this
)

// frameWriter writes whole frames, one at a time, from any goroutine.
type frameWriter struct {
	mu sync.Mutex
	w  io.Writer
}

func (f *frameWriter) write(kind byte, id uint32, parts ...[]byte) error {
	n := 0
	for _, p := range parts {
		n += len(p)
	}
	buf := make([]byte, frameHeader, frameHeader+n)
	buf[0] = kind
	binary.LittleEndian.PutUint32(buf[1:], id)
	binary.LittleEndian.PutUint32(buf[5:], uint32(n))
	for _, p := range parts {
		buf = append(buf, p...)
	}
	f.mu.Lock()
	defer f.mu.Unlock()
	_, err := f.w.Write(buf)
	return err
}

func readFrame(r io.Reader) (kind byte, id uint32, payload []byte, err error) {
	var h [frameHeader]byte
	if _, err = io.ReadFull(r, h[:]); err != nil {
		return 0, 0, nil, err
	}
	n := binary.LittleEndian.Uint32(h[5:])
	if n > frameMax {
		return 0, 0, nil, detailf("a frame of %d bytes", n)
	}
	payload = make([]byte, n)
	if _, err = io.ReadFull(r, payload); err != nil {
		return 0, 0, nil, err
	}
	return h[0], binary.LittleEndian.Uint32(h[1:]), payload, nil
}

func u32(v uint32) []byte { return binary.LittleEndian.AppendUint32(nil, v) }

// openRequest is an 'O' frame's payload.
type openRequest struct {
	cols, rows int
	args       []string
	stdin      []byte
	dir        string // the caller's folder, or empty
}

func parseOpen(p []byte) (openRequest, error) {
	var req openRequest
	next := func() (uint32, error) {
		if len(p) < 4 {
			return 0, detailf("open frame cut short")
		}
		v := binary.LittleEndian.Uint32(p)
		p = p[4:]
		return v, nil
	}
	bytesField := func() ([]byte, error) {
		n, err := next()
		if err != nil {
			return nil, err
		}
		if uint32(len(p)) < n {
			return nil, detailf("open frame cut short")
		}
		b := p[:n]
		p = p[n:]
		return b, nil
	}
	cols, err := next()
	if err != nil {
		return req, err
	}
	rows, err := next()
	if err != nil {
		return req, err
	}
	argc, err := next()
	if err != nil {
		return req, err
	}
	req.cols, req.rows = int(cols), int(rows)
	for i := uint32(0); i < argc; i++ {
		a, err := bytesField()
		if err != nil {
			return req, err
		}
		req.args = append(req.args, string(a))
	}
	stdin, err := bytesField()
	if err != nil {
		return req, err
	}
	req.stdin = append([]byte(nil), stdin...)
	if len(p) >= 4 {
		dir, err := bytesField()
		if err != nil {
			return req, err
		}
		req.dir = string(dir)
	}
	return req, nil
}

// servedTty is a menu's terminal: what it draws goes to tmux as 'D' frames,
// and what tmux sends as 'I' frames is what it reads (a tcell.Tty).
type servedTty struct {
	id  uint32
	out *frameWriter

	mu       sync.Mutex
	cols     int
	rows     int
	onResize func()
	pending  []byte
	hungUp   bool
	ready    chan struct{} // a token when there is input, a drain or a hang-up
}

func newServedTty(id uint32, out *frameWriter, cols, rows int) *servedTty {
	return &servedTty{id: id, out: out, cols: cols, rows: rows, ready: make(chan struct{}, 1)}
}

func (t *servedTty) signal() {
	select {
	case t.ready <- struct{}{}:
	default:
	}
}

// input queues what tmux sent. tmux sends Escape as the kitty keyboard
// protocol's (CSI 27 u), which tcell reads at once, where a bare ESC would
// wait 50 ms to see if a sequence follows.
func (t *servedTty) input(b []byte) {
	t.mu.Lock()
	t.pending = append(t.pending, b...)
	t.mu.Unlock()
	t.signal()
}

func (t *servedTty) resize(cols, rows int) {
	t.mu.Lock()
	t.cols, t.rows = cols, rows
	cb := t.onResize
	t.mu.Unlock()
	if cb != nil {
		cb()
	}
}

// hangUp ends the menu's input: tmux closed its popup.
func (t *servedTty) hangUp() {
	t.mu.Lock()
	t.hungUp = true
	t.mu.Unlock()
	t.signal()
}

func (t *servedTty) Start() error { return nil }
func (t *servedTty) Stop() error  { return nil }

// Drain wakes a Read waiting for input, so tcell's reader sees it is stopping.
func (t *servedTty) Drain() error { t.signal(); return nil }

func (t *servedTty) NotifyResize(cb func()) {
	t.mu.Lock()
	t.onResize = cb
	t.mu.Unlock()
}

func (t *servedTty) WindowSize() (tcell.WindowSize, error) {
	t.mu.Lock()
	defer t.mu.Unlock()
	return tcell.WindowSize{Width: t.cols, Height: t.rows}, nil
}

func (t *servedTty) Read(p []byte) (int, error) {
	for {
		t.mu.Lock()
		if len(t.pending) > 0 {
			n := copy(p, t.pending)
			t.pending = t.pending[n:]
			if len(t.pending) > 0 {
				t.signal()
			}
			t.mu.Unlock()
			return n, nil
		}
		if t.hungUp {
			t.mu.Unlock()
			return 0, io.EOF
		}
		t.mu.Unlock()
		<-t.ready
		t.mu.Lock()
		empty := len(t.pending) == 0 && !t.hungUp
		t.mu.Unlock()
		if empty {
			return 0, nil // a drain: tcell's reader checks whether it is stopping
		}
	}
}

func (t *servedTty) Write(p []byte) (int, error) {
	if err := t.out.write(frameDraw, t.id, p); err != nil {
		return 0, err
	}
	return len(p), nil
}

func (t *servedTty) Close() error { return nil }

// crlf turns each newline written to it into CR LF, for text a menu prints
// as errors into its popup, where a bare LF only moves down a row.
type crlf struct{ w io.Writer }

func (c crlf) Write(p []byte) (int, error) {
	if _, err := c.w.Write(bytes.ReplaceAll(p, []byte("\n"), []byte("\r\n"))); err != nil {
		return 0, err
	}
	return len(p), nil
}

// servedTerminfo is the terminal the menus draw for: tmux reads xterm's
// sequences, with 24-bit colour.
func servedTerminfo() (*terminfo.Terminfo, error) {
	base, err := tcell.LookupTerminfo("xterm-256color")
	if err != nil {
		return nil, err
	}
	ti := *base
	ti.SetFgRGB = "\x1b[38;2;%p1%d;%p2%d;%p3%dm"
	ti.SetBgRGB = "\x1b[48;2;%p1%d;%p2%d;%p3%dm"
	ti.SetFgBgRGB = "\x1b[38;2;%p1%d;%p2%d;%p3%d;48;2;%p4%d;%p5%d;%p6%dm"
	return &ti, nil
}

// session is an open menu.
type session struct {
	tty *servedTty

	mu     sync.Mutex
	live   *tui.Live
	closed bool
}

// opened is given the menu once it is open; a close that came first closes it.
func (s *session) opened(live *tui.Live) {
	s.mu.Lock()
	s.live = live
	closed := s.closed
	s.mu.Unlock()
	if closed {
		live.Close()
	}
}

func (s *session) close() {
	s.mu.Lock()
	s.closed = true
	live := s.live
	s.mu.Unlock()
	if live != nil {
		live.Close()
	}
	s.tty.hangUp()
}

// runFunc runs an opened menu and returns its exit code.
type runFunc func(req openRequest, mio menuIO) int

// server reads tmux's frames and runs a session for each menu.
type server struct {
	out *frameWriter
	run runFunc
	ti  *terminfo.Terminfo

	mu       sync.Mutex
	sessions map[uint32]*session
	leaving  bool // a new release is installed: tell tmux once no menu is open
	quit     bool // and it has been told
}

func newServer(out io.Writer, run runFunc, ti *terminfo.Terminfo) *server {
	return &server{out: &frameWriter{w: out}, run: run, ti: ti, sessions: map[uint32]*session{}}
}

// serve reads frames until tmux closes the pipe, then closes any menu still
// open.
func (s *server) serve(in io.Reader) error {
	for {
		kind, id, payload, err := readFrame(in)
		if err != nil {
			s.closeAll()
			if errors.Is(err, io.EOF) {
				return nil
			}
			return err
		}
		s.handle(kind, id, payload)
	}
}

func (s *server) handle(kind byte, id uint32, payload []byte) {
	if kind == frameOpen {
		s.open(id, payload)
		return
	}
	s.mu.Lock()
	sess := s.sessions[id]
	s.mu.Unlock()
	if sess == nil {
		return // a menu that has ended; tmux hasn't seen its exit yet
	}
	switch kind {
	case frameInput:
		sess.tty.input(payload)
	case frameResize:
		if len(payload) >= 8 {
			sess.tty.resize(int(binary.LittleEndian.Uint32(payload)), int(binary.LittleEndian.Uint32(payload[4:])))
		}
	case frameClose:
		sess.close()
	}
}

func (s *server) open(id uint32, payload []byte) {
	req, err := parseOpen(payload)
	if err != nil {
		_ = s.out.write(frameExit, id, u32(1))
		return
	}
	sess := &session{tty: newServedTty(id, s.out, req.cols, req.rows)}
	s.mu.Lock()
	s.sessions[id] = sess
	s.mu.Unlock()
	go func() {
		defer logline.OpenFile(filepath.Join(configDir(), failureLogName)).Panic()
		var stdout bytes.Buffer
		mio := menuIO{stdin: bytes.NewReader(req.stdin), stdout: &stdout, stderr: crlf{sess.tty}, live: sess.opened}
		code := 1
		if screen, err := tcell.NewTerminfoScreenFromTtyTerminfo(sess.tty, s.ti); err != nil {
			fmt.Fprintln(mio.stderr, logFailure("", "menu", "", fail("the menu couldn't draw in this popup", err)))
		} else {
			mio.screen = screen
			code = s.run(req, mio)
		}
		s.mu.Lock()
		delete(s.sessions, id)
		s.mu.Unlock()
		_ = s.out.write(frameExit, id, u32(uint32(code)), stdout.Bytes())
		s.checkIdle()
	}()
}

func (s *server) closeAll() {
	s.mu.Lock()
	open := make([]*session, 0, len(s.sessions))
	for _, sess := range s.sessions {
		open = append(open, sess)
	}
	s.mu.Unlock()
	for _, sess := range open {
		sess.close()
	}
}

// leave has the server tell tmux it is leaving, once no menu is open.
func (s *server) leave() {
	s.mu.Lock()
	s.leaving = true
	s.mu.Unlock()
	s.checkIdle()
}

func (s *server) checkIdle() {
	s.mu.Lock()
	tell := s.leaving && !s.quit && len(s.sessions) == 0
	if tell {
		s.quit = true
	}
	s.mu.Unlock()
	if tell {
		_ = s.out.write(frameQuit, 0)
	}
}

// installedProgram is where the program this process runs from leads now,
// through the current-release link home-sync switches.
func installedProgram() string {
	exe, err := os.Executable()
	if err != nil {
		return ""
	}
	path, err := filepath.EvalSymlinks(exe)
	if err != nil {
		return ""
	}
	return path
}

// watchRelease tells the server to leave once the installed program is no
// longer the one this process started from.
func watchRelease(s *server, every time.Duration) {
	started := installedProgram()
	if started == "" {
		return
	}
	go func() {
		for range time.Tick(every) {
			if now := installedProgram(); now != "" && now != started {
				s.leave()
				return
			}
		}
	}()
}

// serveMenu runs a menu tmux asked for: the popup menu, as --popup would, or
// a script's picker, as fzt.exe would.
func serveMenu(req openRequest, mio menuIO) int {
	if len(req.args) > 0 && req.args[0] == pickArg {
		return picker.Main(req.args[1:], picker.IO{Stdin: mio.stdin, Stdout: mio.stdout, Stderr: mio.stderr, Screen: mio.screen, Dir: req.dir})
	}
	o := parseMenuArgs(req.args)
	if !o.popup {
		fmt.Fprintln(mio.stderr, logFailure("", "menu", req.dir, fail("tmux asked the at menu for something it doesn't draw", detailf("%s runs --popup or %s, not %q", serveArg, pickArg, req.args))))
		return 2
	}
	cfgDir := configDir()
	if err := os.MkdirAll(cfgDir, 0o755); err != nil {
		fmt.Fprintln(mio.stderr, onScreen(fail("the at menu couldn't make its folder "+cfgDir, err)))
		return 1
	}
	return popupMain(o, cfgDir, mio)
}

// serveMain is fzt-automate --serve. Its standard output is tmux's pipe, which
// its standard error shares, so nothing else may write to either: what the
// process itself would print is dropped, and a menu that panics is recorded in
// the failure log (failure_log.go) before it ends the program.
func serveMain() int {
	pipe := os.Stdout
	if f, err := os.OpenFile(os.DevNull, os.O_WRONLY, 0); err == nil {
		os.Stdout, os.Stderr = f, f
	}
	addScriptsToPath()
	ti, err := servedTerminfo()
	if err != nil {
		return 1
	}
	s := newServer(pipe, serveMenu, ti)
	watchRelease(s, 10*time.Second)
	if err := s.serve(os.Stdin); err != nil {
		return 1
	}
	return 0
}
