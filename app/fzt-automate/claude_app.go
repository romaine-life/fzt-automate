package fztautomate

// Every Claude launcher (launch-claude, work-on-app claude, resume-claude) starts
// the app the world's @claude-app names: at-claude, the terminal harness, or Claude Code
// itself (ATC-6, ATC-7). It is read at each launch, so a change to the setting takes
// effect at the next one.

import (
	"context"
	"fmt"

	at "forgejo.romaine.life/romaine-life/at-protocol/gen/go"
	selfrole "forgejo.romaine.life/romaine-life/at-protocol/gen/go/self"
)

const (
	appAtClaude   = "at-claude"
	appClaudeCode = "claude-code"
)

// claudeAppSetting gives the world's @claude-app (a global session option),
// empty when it isn't set.
var claudeAppSetting = func() (string, error) {
	ctx, cancel := context.WithTimeout(context.Background(), askTimeout)
	defer cancel()
	name := "@claude-app"
	opts, err := world.ShowOptions(ctx, &at.ShowOptions{Global: true, Name: &name, Quiet: true})
	if err != nil {
		return "", fmt.Errorf("can't ask the world which Claude app to start: %w", err)
	}
	for _, o := range opts.GetOptions() {
		if o.GetName() == name {
			return o.GetValue().GetText(), nil
		}
	}
	return "", nil
}

// readClaudeApp gives the world's @claude-app.
func readClaudeApp() (string, error) {
	app, err := claudeAppSetting()
	if err != nil {
		return "", err
	}
	if app == "" {
		return "", fmt.Errorf("the world's @claude-app doesn't say which Claude app to start: it is %s or %s", appAtClaude, appClaudeCode)
	}
	return app, nil
}

// claudeArgv is the program and arguments that start app, continuing sessionID
// when it is set, with Claude in Chrome connected when chrome is.
func claudeArgv(app, sessionID string, chrome bool) ([]string, error) {
	switch app {
	case appClaudeCode:
		argv := []string{"claude"}
		if sessionID != "" {
			argv = append(argv, "--resume", sessionID)
		}
		if chrome {
			argv = append(argv, "--chrome")
		}
		return argv, nil
	case appAtClaude:
		// at-claude is a role of the world: this build's ordos.exe runs it (ordos.md 2.1).
		argv, err := selfrole.Role("at-claude")
		if err != nil {
			return nil, err
		}
		if sessionID != "" {
			argv = append(argv, "-resume", sessionID)
		}
		if chrome {
			argv = append(argv, "-claude-arg=--chrome")
		}
		return argv, nil
	}
	return nil, fmt.Errorf("the world's @claude-app is %q: it can be %s or %s", app, appAtClaude, appClaudeCode)
}

// startClaude has the world restart this pane in dir as the Claude app @claude-app
// names, continuing sessionID when it is set.
func startClaude(dir, sessionID string, chrome bool) error {
	app, err := readClaudeApp()
	if err != nil {
		return err
	}
	argv, err := claudeArgv(app, sessionID, chrome)
	if err != nil {
		return err
	}
	return respawnAs(dir, app, argv)
}

// respawnAs starts argv in dir in this tab: the sessions role restarts the pane
// as it, so the tab is the program's and closes with it, or, typed in a shell,
// it runs as the shell's (handoff.go). name is how an error refers to it.
func respawnAs(dir, name string, argv []string) error {
	return respawnHere(dir, name, &at.Program{Argv: argv, WorkingDirectory: dir})
}

// respawnHere restarts this pane as program when this process is the pane's
// own program, and otherwise runs program's argv as the shell's.
func respawnHere(dir, name string, program *at.Program) error {
	pane, mine, err := callerPane()
	if err != nil {
		return err
	}
	if !mine {
		return runInShell(dir, name, program.GetArgv())
	}
	ctx, cancel := context.WithTimeout(context.Background(), askTimeout)
	defer cancel()
	if err := world.RespawnPane(ctx, &at.RespawnPane{Target: at.PaneTarget(pane), Kill: true, Program: program}); err != nil {
		return fmt.Errorf("the world couldn't start %s: %w", name, err)
	}
	return nil
}
