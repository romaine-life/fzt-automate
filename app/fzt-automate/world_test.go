package fztautomate

import (
	"context"
	"os"
	"sync"
	"testing"

	at "forgejo.romaine.life/romaine-life/at-protocol/gen/go"
	"google.golang.org/protobuf/proto"
)

// fakeWorld stands in for the world's sessions role: it answers queries from
// what a test set and records every request, in order. No test reaches a
// real world (TestMain installs one with nothing set).
type fakeWorld struct {
	mu       sync.Mutex
	requests []proto.Message

	caller   *fakePane            // the pane requests come from; nil: not in a pane
	windows  map[uint32]*fakePane // each window's active pane
	sessions map[string]bool
	globals  map[string]string // global session options
	fail     error             // what every request other than a Query answers
}

type fakePane struct {
	id      uint32
	pid     int64
	client  string
	path    string
	options map[string]string // user options, without the @
}

func notFound(msg string) error {
	return &at.WorldError{Kind: at.ErrorKind_ERROR_NOT_FOUND, Message: msg}
}

// useWorld makes f the world for the rest of t.
func useWorld(t *testing.T, f *fakeWorld) *fakeWorld {
	old := world
	world = f
	t.Cleanup(func() { world = old })
	return f
}

func (f *fakeWorld) record(m proto.Message) {
	f.mu.Lock()
	defer f.mu.Unlock()
	f.requests = append(f.requests, m)
}

// sent is every request so far.
func (f *fakeWorld) sent() []proto.Message {
	f.mu.Lock()
	defer f.mu.Unlock()
	return append([]proto.Message(nil), f.requests...)
}

func (f *fakeWorld) Query(_ context.Context, r *at.Query) (*at.Record, error) {
	f.record(r)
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
			v = &at.Value{Value: &at.Value_Pane{Pane: &at.PaneId{Id: p.id}}}
		case at.Field_FIELD_PANE_PID:
			v = &at.Value{Value: &at.Value_Number{Number: p.pid}}
		case at.Field_FIELD_CLIENT_NAME:
			v = textValue(p.client)
		case at.Field_FIELD_PANE_PATH:
			v = textValue(p.path)
		case at.Field_FIELD_UNSPECIFIED:
			v = textValue(p.options[fr.GetUserOption()])
		}
		rec.Values = append(rec.Values, &at.FieldValue{Field: fr, Value: v})
	}
	return rec, nil
}

func (f *fakeWorld) ShowOptions(_ context.Context, r *at.ShowOptions) (*at.Options, error) {
	f.record(r)
	out := &at.Options{}
	if v, ok := f.globals[r.GetName()]; ok {
		out.Options = append(out.Options, &at.OptionValue{Name: r.GetName(), Value: textValue(v)})
	}
	return out, nil
}

func (f *fakeWorld) SetOption(_ context.Context, r *at.SetOption) error {
	f.record(r)
	return f.fail
}

func (f *fakeWorld) RespawnPane(_ context.Context, r *at.RespawnPane) error {
	f.record(r)
	return f.fail
}

func (f *fakeWorld) NewWindow(_ context.Context, r *at.NewWindow) (*at.NewWindowAnswer, error) {
	f.record(r)
	return &at.NewWindowAnswer{}, f.fail
}

func (f *fakeWorld) Batch(_ context.Context, r *at.Batch) (*at.Answers, error) {
	f.record(r)
	return &at.Answers{}, f.fail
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
