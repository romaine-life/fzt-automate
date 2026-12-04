//go:build windows

package fztautomate

import (
	"slices"
	"testing"
)

// A program the menu launches (mGBA with its script) is handed to the PC with its
// arguments as words and its own folder to start in; an installed app by its
// AppsFolder name.
func TestALaunchedProgramIsHandedOutside(t *testing.T) {
	f := useWorld(t, &fakeWorld{})
	program := `C:\Program Files\at-home\mgba\current\mGBA.exe`
	args := []string{"--script", `C:\Program Files\at-home\power-lines\current\strings.lua`, "-C", "savegamePath=power-lines"}
	if err := startProgram(program, args); err != nil {
		t.Fatal(err)
	}
	if err := openApp("Microsoft.WindowsCalculator_8wekyb3d8bbwe!App"); err != nil {
		t.Fatal(err)
	}
	got := f.opened()
	if len(got) != 2 {
		t.Fatalf("%v", got)
	}
	if p := got[0].GetProgram(); !slices.Equal(p.GetArgv(), append([]string{program}, args...)) || p.GetWorkingDirectory() != `C:\Program Files\at-home\mgba\current` {
		t.Fatalf("%v", p)
	}
	if p := got[1].GetProgram(); !slices.Equal(p.GetArgv(), []string{`shell:AppsFolder\Microsoft.WindowsCalculator_8wekyb3d8bbwe!App`}) {
		t.Fatalf("%v", p)
	}
}
