package fztautomate

// fzt-automate asks the world (ordos) for what it needs in the world's own
// language: typed requests to the sessions role over its connection, answered
// with typed values (ATT-55). It starts no program to ask and reads no TMUX variable:
// the sessions role finds the pane a request comes from by the caller's
// process (Target.caller).

import (
	"context"
	"os"
	"sync"
	"time"

	at "forgejo.romaine.life/ordos/language/gen/go"
)

// askTimeout bounds a request that answers at once (a read, a setting).
const askTimeout = 10 * time.Second

// sessions is what fzt-automate asks of the world's sessions role; tests
// stand in for it.
type sessions interface {
	Query(context.Context, *at.Query) (*at.Record, error)
	OptionShow(context.Context, *at.OptionShow) (*at.Options, error)
	OptionSet(context.Context, *at.OptionSet) error
	PaneRespawn(context.Context, *at.PaneRespawn) error
	TabNew(context.Context, *at.TabNew) (*at.TabNewAnswer, error)
	Batch(context.Context, *at.Batch) (*at.Answers, error)
	SessionSystem(context.Context, *at.SessionSystem) error
	RoleList(context.Context, *at.RoleList) (*at.RunningRoles, error)
	RoleProcesses(context.Context, *at.RoleProcesses) (*at.Processes, error)
	OutsideOpen(context.Context, *at.OutsideOpen) error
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

// connection is a connection to the world made at its first request and kept for
// the world's life: the sessions role carries every idle connection across its own
// move, so nothing connects again, and a connection that has ended means the world
// is gone, which its requests then say. The resident menu lives in the world's job
// and ends with it.
type connection struct {
	mu sync.Mutex
	w  *at.World
}

func (c *connection) get(ctx context.Context) (*at.World, error) {
	c.mu.Lock()
	defer c.mu.Unlock()
	if c.w != nil {
		return c.w, nil
	}
	w, _, err := connectWorld(ctx)
	if err != nil {
		return nil, err
	}
	c.w = w
	return w, nil
}

// ask sends one request on the connection.
func ask[T any](ctx context.Context, c *connection, send func(*at.World) (T, error)) (T, error) {
	w, err := c.get(ctx)
	if err != nil {
		var none T
		return none, err
	}
	return send(w)
}

func (c *connection) Query(ctx context.Context, r *at.Query) (*at.Record, error) {
	return ask(ctx, c, func(w *at.World) (*at.Record, error) { return w.Query(ctx, r) })
}

func (c *connection) OptionShow(ctx context.Context, r *at.OptionShow) (*at.Options, error) {
	return ask(ctx, c, func(w *at.World) (*at.Options, error) { return w.OptionShow(ctx, r) })
}

func (c *connection) OptionSet(ctx context.Context, r *at.OptionSet) error {
	_, err := ask(ctx, c, func(w *at.World) (struct{}, error) { return struct{}{}, w.OptionSet(ctx, r) })
	return err
}

func (c *connection) PaneRespawn(ctx context.Context, r *at.PaneRespawn) error {
	_, err := ask(ctx, c, func(w *at.World) (struct{}, error) { return struct{}{}, w.PaneRespawn(ctx, r) })
	return err
}

func (c *connection) RoleList(ctx context.Context, r *at.RoleList) (*at.RunningRoles, error) {
	return ask(ctx, c, func(w *at.World) (*at.RunningRoles, error) { return w.RoleList(ctx, r) })
}

func (c *connection) RoleProcesses(ctx context.Context, r *at.RoleProcesses) (*at.Processes, error) {
	return ask(ctx, c, func(w *at.World) (*at.Processes, error) { return w.RoleProcesses(ctx, r) })
}

func (c *connection) OutsideOpen(ctx context.Context, r *at.OutsideOpen) error {
	_, err := ask(ctx, c, func(w *at.World) (struct{}, error) { return struct{}{}, w.OutsideOpen(ctx, r) })
	return err
}

func (c *connection) SessionSystem(ctx context.Context, r *at.SessionSystem) error {
	_, err := ask(ctx, c, func(w *at.World) (struct{}, error) { return struct{}{}, w.SessionSystem(ctx, r) })
	return err
}

func (c *connection) TabNew(ctx context.Context, r *at.TabNew) (*at.TabNewAnswer, error) {
	return ask(ctx, c, func(w *at.World) (*at.TabNewAnswer, error) { return w.TabNew(ctx, r) })
}

func (c *connection) Batch(ctx context.Context, r *at.Batch) (*at.Answers, error) {
	return ask(ctx, c, func(w *at.World) (*at.Answers, error) { return w.Batch(ctx, r) })
}

// parseTab reads a tab as the sessions role names one to a program it
// starts (@3): the menu's --tab, and originTabOption.
func parseTab(s string) (*at.Target, error) {
	w, err := at.ParseTab(s)
	if err != nil {
		return nil, err
	}
	return at.TabTarget(w.GetId()), nil
}

// errNotInPane is a launcher's answer outside a pane of the world.
var errNotInPane = failf("not in a pane of the world: run it from the at menu")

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
		return 0, false, fail("the world didn't say which pane this is", err)
	}
	p := r.Get(at.Field_FIELD_PANE_ID).GetPane()
	if p == nil {
		return 0, false, errNotInPane
	}
	return p.GetId(), r.Get(at.Field_FIELD_PANE_PID).GetNumber() == int64(os.Getpid()), nil
}
