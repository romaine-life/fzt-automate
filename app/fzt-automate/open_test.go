package fztautomate

import (
	"errors"
	"slices"
	"strings"
	"testing"

	at "forgejo.romaine.life/romaine-life/at-protocol/gen/go"
)

// opened is every OpenOutside the world was sent.
func (f *fakeWorld) opened() []*at.OpenOutside {
	var out []*at.OpenOutside
	for _, r := range f.sent() {
		if o, ok := r.(*at.OpenOutside); ok {
			out = append(out, o)
		}
	}
	return out
}

// A link the menu opens is handed to the PC by the world (OpenOutside), with a
// scheme when it was saved without one; nothing is started from the menu itself.
func TestALinkIsHandedOutside(t *testing.T) {
	f := useWorld(t, &fakeWorld{})
	if err := openURL("photos.google.com"); err != nil {
		t.Fatal(err)
	}
	got := f.opened()
	if len(got) != 1 || !slices.Equal(got[0].GetProgram().GetArgv(), []string{"https://photos.google.com"}) || got[0].GetProgram().GetWorkingDirectory() != "" {
		t.Fatalf("%v", got)
	}
}

// What the world refuses (its own file, a target the PC can't open) is the
// open's error, in the world's words.
func TestAnOpenTheWorldRefusesSaysWhy(t *testing.T) {
	useWorld(t, &fakeWorld{fail: errors.New("ordos.exe is the world's own file")})
	if err := openURL("C:/at-home/ordos/current/ordos.exe"); err == nil || !strings.Contains(err.Error(), "world's own file") {
		t.Fatal(err)
	}
}
