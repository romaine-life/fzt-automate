package fztautomate

import (
	"context"
	"io"
	"os"
	"path/filepath"
	"testing"

	at "forgejo.romaine.life/romaine-life/at-protocol/gen/go"
	"google.golang.org/protobuf/proto"
)

func TestNativeCodexProgram(t *testing.T) {
	dir := t.TempDir()
	if _, err := nativeCodexProgram(dir); err == nil {
		t.Fatal("missing executable accepted")
	}
	exe := filepath.Join(dir, "node_modules", "@openai", "codex", "node_modules", "@openai", "codex-win32-x64", "vendor", "x86_64-pc-windows-msvc", "bin", "codex.exe")
	if err := os.MkdirAll(filepath.Dir(exe), 0755); err != nil {
		t.Fatal(err)
	}
	if err := os.WriteFile(exe, []byte("fixture"), 0600); err != nil {
		t.Fatal(err)
	}
	got, err := nativeCodexProgram(dir)
	if err != nil || got != exe {
		t.Fatal(got, err)
	}
}

func TestCodexNeedsPaneBeforeLaunching(t *testing.T) {
	useWorld(t, &fakeWorld{})
	if _, err := runLaunchCodex(context.Background(), io.Discard, nil); err == nil {
		t.Fatal("launched outside a pane")
	}
	if err := startCodex(context.Background(), "missing", "."); err == nil {
		t.Fatal("respawned outside a pane")
	}
}

// In its own tab Codex replaces the pane, which stays when Codex fails.
func TestCodexRespawnsItsTab(t *testing.T) {
	f := ownPane(t, true)
	if err := startCodex(context.Background(), "codex", "D:/repos/x", "resume", "--all"); err != nil {
		t.Fatal(err)
	}
	want := &at.RespawnPane{Target: at.PaneTarget(7), Kill: true, Program: &at.Program{
		Argv: []string{"codex", "--no-daemon", "resume", "--all"}, WorkingDirectory: "D:/repos/x", Keep: at.Keep_KEEP_FAILED}}
	if got := lastRespawn(t, f); !proto.Equal(got, want) {
		t.Errorf("respawn %v, want %v", got, want)
	}
}
