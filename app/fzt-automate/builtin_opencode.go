package fztautomate

import (
	"context"
	"encoding/json"
	"errors"
	"fmt"
	"io"
	"os"
	"os/exec"
	"path/filepath"
	"runtime"
	"strings"

	at "forgejo.romaine.life/romaine-life/at-protocol/gen/go"
)

// npm's Windows command is a .cmd shim. Start the executable shipped by that
// package directly, just as Unix starts its executable, with no shell wrapper.
func openCodeProgram() (string, error) {
	program, err := exec.LookPath("opencode")
	if err != nil {
		return "", errors.New("OpenCode isn't installed here (not on PATH); run sync-home")
	}
	if runtime.GOOS == "windows" && !strings.EqualFold(filepath.Ext(program), ".exe") {
		program = filepath.Join(filepath.Dir(program), "node_modules", "@opencode", "cli", "bin", "opencode.exe")
		if info, err := os.Stat(program); err != nil || info.IsDir() {
			return "", errors.New("OpenCode's npm executable is missing; run sync-home to repair @opencode/cli")
		}
	}
	return program, nil
}

func checkOpenCodeAuth(file string) error {
	data, err := os.ReadFile(file)
	if err != nil {
		return errors.New("OpenCode's Anthropic API login can't be read; run sync-home to provision it")
	}
	var auth struct {
		Anthropic struct {
			Type string `json:"type"`
			Key  string `json:"key"`
		} `json:"anthropic"`
	}
	// Never include the file contents or parser error: they may contain the key.
	if json.Unmarshal(data, &auth) != nil || auth.Anthropic.Type != "api" || strings.TrimSpace(auth.Anthropic.Key) == "" {
		return errors.New("OpenCode has no Anthropic API key login; run sync-home to provision it")
	}
	return nil
}

func runLaunchOpenCode(ctx context.Context, out io.Writer, args []string) (string, error) {
	if len(args) > 1 {
		return "", usageError(builtins["launch-opencode"])
	}
	if _, _, err := callerPane(); err != nil {
		return "", err
	}
	program, err := openCodeProgram()
	if err != nil {
		return "", err
	}
	home, err := os.UserHomeDir()
	if err != nil {
		return "", err
	}
	dataHome := os.Getenv("XDG_DATA_HOME")
	if dataHome == "" {
		dataHome = filepath.Join(home, ".local", "share")
	}
	if err := checkOpenCodeAuth(filepath.Join(dataHome, "opencode", "auth.json")); err != nil {
		return "", err
	}
	dir, err := launchFolder(ctx, out, "Claude in OpenCode (API key)", reposRoot, args)
	if err != nil || dir == "" {
		return "", err
	}
	fmt.Fprintln(out, "Starting Claude in OpenCode using the Anthropic API key…")
	// In its own tab the pane restarts as OpenCode and stays when it starts but
	// exits unsuccessfully; a failure before that returns through the built-in's
	// error display. Typed in a shell, OpenCode runs as the shell's (handoff.go).
	return "", respawnHere(dir, "OpenCode", &at.Program{Argv: []string{program}, WorkingDirectory: dir, Keep: at.Keep_KEEP_FAILED})
}
