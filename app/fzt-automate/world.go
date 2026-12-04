package fztautomate

// fzt-automate asks the world (ordos) for what it needs in the world's own
// language: typed requests to the sessions role over its connection, answered
// with typed values (ATT-55). It never runs tmux and reads no TMUX variable:
// the sessions role finds the pane a request comes from by the caller's
// process (Target.caller).

import (
	"context"
	"errors"
	"fmt"
	"os"
	"sync"
	"time"

	at "forgejo.romaine.life/romaine-life/at-protocol/gen/go"
)

// askTimeout bounds a request that answers at once (a read, a setting).
const askTimeout = 10 * time.Second

// sessions is what fzt-automate asks of the world's sessions role; tests
// stand in for it.
type sessions interface {
	Query(context.Context, *at.Query) (*at.Record, error)
	ShowOptions(context.Context, *at.ShowOptions) (*at.Options, error)
	SetOption(context.Context, *at.SetOption) error
	RespawnPane(context.Context, *at.RespawnPane) error
	NewWindow(context.Context, *at.NewWindow) (*at.NewWindowAnswer, error)
	Batch(context.Context, *at.Batch) (*at.Answers, error)
	MakeSystemSession(context.Context, *at.MakeSystemSession) error
	ListRoles(context.Context, *at.ListRoles) (*at.RunningRoles, error)
	ListProcesses(context.Context, *at.ListProcesses) (*at.Processes, error)
	OpenOutside(context.Context, *at.OpenOutside) error
}

// world is the connection fzt-automate's requests go over.
var world sessions = &connection{}

// connectWorld connects to the world this process runs in, which the world
// finds from the process, and names it; tests replace it.
var connectWorld = func(ctx context.Context) (*at.World, string, error) {
	mine, err := at.ConnectCaller(ctx)
	if err != nil {
		return nil, "", err
	}
	return mine.World, mine.Name, nil
}

// connection is a connection to the world made at its first request and kept.
// Once it has ended (the world moved onto a new build), the next request
// connects again, to the same world by name, so the resident menu outlives a
// move.
type connection struct {
	mu   sync.Mutex
	w    *at.World
	name string // the world's, once found
}

func (c *connection) get(ctx context.Context) (*at.World, error) {
	c.mu.Lock()
	defer c.mu.Unlock()
	if c.w != nil {
		return c.w, nil
	}
	if c.name != "" {
		w, err := at.Connect(ctx, c.name)
		if err != nil {
			return nil, err
		}
		c.w = w
		return w, nil
	}
	w, name, err := connectWorld(ctx)
	if err != nil {
		return nil, err
	}
	c.w, c.name = w, name
	return w, nil
}

// ended forgets w when err says its connection has ended.
func (c *connection) ended(w *at.World, err error) bool {
	if !errors.Is(err, at.ErrClosed) {
		return false
	}
	c.mu.Lock()
	if c.w == w {
		c.w = nil
	}
	c.mu.Unlock()
	_ = w.Close()
	return true
}

// ask sends one request. again says it may be sent twice, which a read or a
// setting can: then a connection found ended is made again and it is resent.
func ask[T any](ctx context.Context, c *connection, again bool, send func(*at.World) (T, error)) (T, error) {
	for try := 0; ; try++ {
		w, err := c.get(ctx)
		if err != nil {
			var none T
			return none, err
		}
		v, err := send(w)
		if c.ended(w, err) && again && try == 0 {
			continue
		}
		return v, err
	}
}

func (c *connection) Query(ctx context.Context, r *at.Query) (*at.Record, error) {
	return ask(ctx, c, true, func(w *at.World) (*at.Record, error) { return w.Query(ctx, r) })
}

func (c *connection) ShowOptions(ctx context.Context, r *at.ShowOptions) (*at.Options, error) {
	return ask(ctx, c, true, func(w *at.World) (*at.Options, error) { return w.ShowOptions(ctx, r) })
}

func (c *connection) SetOption(ctx context.Context, r *at.SetOption) error {
	_, err := ask(ctx, c, true, func(w *at.World) (struct{}, error) { return struct{}{}, w.SetOption(ctx, r) })
	return err
}

func (c *connection) RespawnPane(ctx context.Context, r *at.RespawnPane) error {
	_, err := ask(ctx, c, false, func(w *at.World) (struct{}, error) { return struct{}{}, w.RespawnPane(ctx, r) })
	return err
}

func (c *connection) ListRoles(ctx context.Context, r *at.ListRoles) (*at.RunningRoles, error) {
	return ask(ctx, c, true, func(w *at.World) (*at.RunningRoles, error) { return w.ListRoles(ctx, r) })
}

func (c *connection) ListProcesses(ctx context.Context, r *at.ListProcesses) (*at.Processes, error) {
	return ask(ctx, c, true, func(w *at.World) (*at.Processes, error) { return w.ListProcesses(ctx, r) })
}

func (c *connection) OpenOutside(ctx context.Context, r *at.OpenOutside) error {
	_, err := ask(ctx, c, false, func(w *at.World) (struct{}, error) { return struct{}{}, w.OpenOutside(ctx, r) })
	return err
}

func (c *connection) MakeSystemSession(ctx context.Context, r *at.MakeSystemSession) error {
	_, err := ask(ctx, c, false, func(w *at.World) (struct{}, error) { return struct{}{}, w.MakeSystemSession(ctx, r) })
	return err
}

func (c *connection) NewWindow(ctx context.Context, r *at.NewWindow) (*at.NewWindowAnswer, error) {
	return ask(ctx, c, false, func(w *at.World) (*at.NewWindowAnswer, error) { return w.NewWindow(ctx, r) })
}

func (c *connection) Batch(ctx context.Context, r *at.Batch) (*at.Answers, error) {
	return ask(ctx, c, false, func(w *at.World) (*at.Answers, error) { return w.Batch(ctx, r) })
}

// parseWindow reads a window as the sessions role names one to a program it
// starts (@3): the menu's --window, and originWindowOption.
func parseWindow(s string) (*at.Target, error) {
	w, err := at.ParseWindow(s)
	if err != nil {
		return nil, err
	}
	return at.WindowTarget(w.GetId()), nil
}

// errNotInPane is a launcher's answer outside a pane of the world.
var errNotInPane = errors.New("not in a pane of the world: run it from the at menu")

// callerPane is the pane this process runs in, and whether this process is
// that pane's own program, the one the sessions role started there, rather
// than something run from the pane's shell. Outside a pane it is errNotInPane.
var callerPane = func() (pane uint32, mine bool, err error) {
	ctx, cancel := context.WithTimeout(context.Background(), askTimeout)
	defer cancel()
	r, err := world.Query(ctx, &at.Query{Target: at.CallerTarget(), Fields: at.Fields(at.Field_FIELD_PANE_ID, at.Field_FIELD_PANE_PID)})
	if err != nil {
		if at.NotFound(err) {
			return 0, false, errNotInPane
		}
		return 0, false, fmt.Errorf("the world didn't say which pane this is: %w", err)
	}
	p := r.Get(at.Field_FIELD_PANE_ID).GetPane()
	if p == nil {
		return 0, false, errNotInPane
	}
	return p.GetId(), r.Get(at.Field_FIELD_PANE_PID).GetNumber() == int64(os.Getpid()), nil
}
