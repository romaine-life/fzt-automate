package fztautomate

import (
	"context"
	"os"
	"testing"

	at "forgejo.romaine.life/romaine-life/at-protocol/gen/go"
	"forgejo.romaine.life/romaine-life/at-protocol/gen/go/worldtest"
	"google.golang.org/protobuf/proto"
)

// fakeWorld stands in for the world's sessions role: it answers, through
// worldtest, from what a test set, and keeps every request, in order. No test
// reaches a real world (TestMain connects to none).
type fakeWorld struct {
	*worldtest.Fake

	caller   *fakePane            // the pane requests come from; nil: not in a pane
	windows  map[uint32]*fakePane // each window's active pane
	sessions map[string]bool
	globals  map[string]string              // global session options
	procs    map[uint32][]*at.ProcessRecord // the world's record of each pane's running processes
	fail     error                          // what every request other than a Query or ShowOptions answers
}

type fakePane struct {
	id      uint32
	pid     int64
	client  string
	path    string
	options map[string]string // user options, without the @
}

var notFound = worldtest.NotFound

// useWorld makes f the world for the rest of t.
func useWorld(t *testing.T, f *fakeWorld) *fakeWorld {
	f.Fake = worldtest.New(t, f.answer)
	old := world
	world = f.World
	t.Cleanup(func() { world = old })
	return f
}

// sent is every request so far.
func (f *fakeWorld) sent() []proto.Message { return f.Requests() }

func (f *fakeWorld) answer(req proto.Message, _ *at.CallerFacts) (proto.Message, error) {
	switch r := req.(type) {
	case *at.Query:
		return f.query(r)
	case *at.ShowOptions:
		out := &at.Options{}
		if v, ok := f.globals[r.GetName()]; ok {
			out.Options = append(out.Options, &at.OptionValue{Name: r.GetName(), Value: at.TextValue(v)})
		}
		return out, nil
	case *at.ListProcesses:
		return &at.Processes{Processes: f.procs[r.GetPane()]}, nil
	}
	return nil, f.fail
}

func (f *fakeWorld) query(r *at.Query) (*at.Record, error) {
	var p *fakePane
	switch t := r.GetTarget().GetTarget().(type) {
	case *at.Target_Caller:
		p = f.caller
	case *at.Target_Window:
		p = f.windows[t.Window.GetId()]
	case *at.Target_SessionNamed:
		if f.sessions[t.SessionNamed] {
			return &at.Record{}, nil
		}
	}
	if p == nil {
		return nil, notFound("no such target")
	}
	rec := &at.Record{}
	for _, fr := range r.GetFields() {
		var v *at.Value
		switch fr.GetKnown() {
		case at.Field_FIELD_PANE_ID:
			v = at.PaneValue(p.id)
		case at.Field_FIELD_PANE_PID:
			v = at.NumberValue(p.pid)
		case at.Field_FIELD_CLIENT_NAME:
			v = at.TextValue(p.client)
		case at.Field_FIELD_PANE_PATH:
			v = at.TextValue(p.path)
		case at.Field_FIELD_UNSPECIFIED:
			v = at.TextValue(p.options[fr.GetUserOption()])
		}
		rec.Values = append(rec.Values, fr.Is(v))
	}
	return rec, nil
}

func TestCallerPaneOutsideAPane(t *testing.T) {
	useWorld(t, &fakeWorld{})
	if _, _, err := callerPane(); err != errNotInPane {
		t.Fatalf("err = %v", err)
	}
}

func TestCallerPaneKnowsItsOwnProgram(t *testing.T) {
	f := useWorld(t, &fakeWorld{caller: &fakePane{id: 7, pid: 1}})
	if pane, mine, err := callerPane(); err != nil || pane != 7 || mine {
		t.Fatalf("pane %d mine %v err %v", pane, mine, err)
	}
	f.caller.pid = int64(os.Getpid())
	if _, mine, _ := callerPane(); !mine {
		t.Fatal("this process is the pane's program")
	}
}

func TestParseWindow(t *testing.T) {
	if w, err := parseWindow("@12"); err != nil || w.GetWindow().GetId() != 12 {
		t.Fatalf("@12: %v %v", w, err)
	}
	for _, bad := range []string{"", "12", "@", "%3", "@x"} {
		if _, err := parseWindow(bad); err == nil {
			t.Errorf("%q read as a window", bad)
		}
	}
}

// The connection is made at the first request and kept for the world's life: the
// sessions role carries it across its own move. Once it has ended the world is gone,
// and a request says so; nothing connects again.
func TestTheConnectionIsMadeOnceAndAnEndedOneIsTheWorldGone(t *testing.T) {
	f := worldtest.New(t, func(proto.Message, *at.CallerFacts) (proto.Message, error) {
		return at.NewRecord(), nil
	})
	connects := 0
	was := connectWorld
	t.Cleanup(func() { connectWorld = was })
	connectWorld = func(context.Context) (*at.World, string, error) {
		connects++
		return f.World, "test", nil
	}
	c := &connection{}
	ctx := context.Background()
	for range 2 {
		if _, err := c.Query(ctx, &at.Query{}); err != nil {
			t.Fatal(err)
		}
	}
	f.End() // the world is gone
	if _, err := c.Query(ctx, &at.Query{}); err == nil {
		t.Fatal("a request on an ended connection succeeded")
	}
	if connects != 1 {
		t.Fatalf("connected %d times, want once", connects)
	}
}
