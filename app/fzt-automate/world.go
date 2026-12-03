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
	"strconv"
	"strings"
	"sync"
	"time"

	at "forgejo.romaine.life/romaine-life/at-protocol/gen/go"
)

// worldName is the world fzt-automate's requests go to: Nelson's.
const worldName = "at"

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
}

// world is the connection fzt-automate's requests go over.
var world sessions = &connection{}

// connection is a connection to the world made at its first request and kept.
// Once it has ended (the world moved onto a new build), the next request
// connects again, so the resident menu outlives a move.
type connection struct {
	mu sync.Mutex
	w  *at.World
}

func (c *connection) get() (*at.World, error) {
	c.mu.Lock()
	defer c.mu.Unlock()
	if c.w == nil {
		w, err := at.Connect(worldName)
		if err != nil {
			return nil, err
		}
		c.w = w
	}
	return c.w, nil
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
func ask[T any](c *connection, again bool, send func(*at.World) (T, error)) (T, error) {
	for try := 0; ; try++ {
		w, err := c.get()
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
	return ask(c, true, func(w *at.World) (*at.Record, error) { return w.Query(ctx, r) })
}

func (c *connection) ShowOptions(ctx context.Context, r *at.ShowOptions) (*at.Options, error) {
	return ask(c, true, func(w *at.World) (*at.Options, error) { return w.ShowOptions(ctx, r) })
}

func (c *connection) SetOption(ctx context.Context, r *at.SetOption) error {
	_, err := ask(c, true, func(w *at.World) (struct{}, error) { return struct{}{}, w.SetOption(ctx, r) })
	return err
}

func (c *connection) RespawnPane(ctx context.Context, r *at.RespawnPane) error {
	_, err := ask(c, false, func(w *at.World) (struct{}, error) { return struct{}{}, w.RespawnPane(ctx, r) })
	return err
}

func (c *connection) NewWindow(ctx context.Context, r *at.NewWindow) (*at.NewWindowAnswer, error) {
	return ask(c, false, func(w *at.World) (*at.NewWindowAnswer, error) { return w.NewWindow(ctx, r) })
}

func (c *connection) Batch(ctx context.Context, r *at.Batch) (*at.Answers, error) {
	return ask(c, false, func(w *at.World) (*at.Answers, error) { return w.Batch(ctx, r) })
}

// Targets.

func paneTarget(id uint32) *at.Target {
	return &at.Target{Target: &at.Target_Pane{Pane: &at.PaneId{Id: id}}}
}

func windowTarget(id uint32) *at.Target {
	return &at.Target{Target: &at.Target_Window{Window: &at.WindowId{Id: id}}}
}

func clientTarget(name string) *at.Target {
	return &at.Target{Target: &at.Target_Client{Client: &at.ClientId{Name: name}}}
}

func sessionTarget(name string) *at.Target {
	return &at.Target{Target: &at.Target_SessionNamed{SessionNamed: name}}
}

// callerTarget is the pane the request comes from.
func callerTarget() *at.Target {
	return &at.Target{Target: &at.Target_Caller{Caller: &at.Caller{}}}
}

// parseWindow reads a window as the sessions role names one to a program it
// starts (@3): the menu's --window, and originWindowEnv.
func parseWindow(s string) (*at.Target, error) {
	id, err := strconv.ParseUint(strings.TrimPrefix(s, "@"), 10, 32)
	if err != nil || !strings.HasPrefix(s, "@") {
		return nil, fmt.Errorf("%q is not a window (@N)", s)
	}
	return windowTarget(uint32(id)), nil
}

// Fields.

func known(f at.Field) *at.FieldRef { return &at.FieldRef{Field: &at.FieldRef_Known{Known: f}} }

func userOption(name string) *at.FieldRef {
	return &at.FieldRef{Field: &at.FieldRef_UserOption{UserOption: name}}
}

// value is f's value in r, nil when r doesn't have it.
func value(r *at.Record, f *at.FieldRef) *at.Value {
	for _, fv := range r.GetValues() {
		g := fv.GetField()
		if g.GetKnown() == f.GetKnown() && g.GetUserOption() == f.GetUserOption() {
			return fv.GetValue()
		}
	}
	return nil
}

// isNotFound says the world answered that a target doesn't exist: for the
// caller, that the request didn't come from a pane.
func isNotFound(err error) bool {
	var we *at.WorldError
	return errors.As(err, &we) && we.Kind == at.ErrorKind_ERROR_NOT_FOUND
}

func textValue(s string) *at.Value { return &at.Value{Value: &at.Value_Text{Text: s}} }

func unsetValue() *at.Value { return &at.Value{Value: &at.Value_Unset{Unset: &at.Unset{}}} }

// errNotInPane is a launcher's answer outside a pane of the world.
var errNotInPane = errors.New("not in a pane of the world: run it from the at menu")

// callerPane is the pane this process runs in, and whether this process is
// that pane's own program, the one the sessions role started there, rather
// than something run from the pane's shell. Outside a pane it is errNotInPane.
var callerPane = func() (pane uint32, mine bool, err error) {
	ctx, cancel := context.WithTimeout(context.Background(), askTimeout)
	defer cancel()
	id, pid := known(at.Field_FIELD_PANE_ID), known(at.Field_FIELD_PANE_PID)
	r, err := world.Query(ctx, &at.Query{Target: callerTarget(), Fields: []*at.FieldRef{id, pid}})
	if err != nil {
		if isNotFound(err) {
			return 0, false, errNotInPane
		}
		return 0, false, fmt.Errorf("the world didn't say which pane this is: %w", err)
	}
	p := value(r, id).GetPane()
	if p == nil {
		return 0, false, errNotInPane
	}
	return p.GetId(), value(r, pid).GetNumber() == int64(os.Getpid()), nil
}
