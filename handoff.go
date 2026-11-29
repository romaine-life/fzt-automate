package main

// A pick that starts a program (Claude, Codex, OpenCode, the menu's pick) runs
// it one of two ways (FZTA-24). Where this fzt-automate is the tab's own
// program (the Ctrl+T Ctrl+A tab, a takeover tab, a tab tmux restored), tmux
// restarts the tab as the program, so the tab is the program's and closes with
// it. Where it was typed in a shell (at, fzt-automate resume-claude), the
// program runs here as the shell's, like anything typed there: it inherits the
// shell's environment (an ANTHROPIC_API_KEY set there included), and the shell
// prompt comes back when it exits. Restarting the tab there would replace the
// shell, and tmux would start the program from its own environment instead.

import (
	"errors"
	"fmt"
	"os"
	"os/exec"
	"os/signal"
	"strconv"
	"strings"
)

// paneIsMine reports whether this process is pane's own program, the one tmux
// started there, rather than something run from the pane's shell.
var paneIsMine = func(pane string) bool {
	out, err := exec.Command("tmux", "display", "-p", "-t", pane, "#{pane_pid}").Output()
	if err != nil {
		return false
	}
	pid, err := strconv.Atoi(strings.TrimSpace(string(out)))
	return err == nil && pid == os.Getpid()
}

// runInShell runs argv in dir as this process's child on this terminal, with
// this process's environment, and returns once it exits. name is how an error
// refers to it.
var runInShell = func(dir, name string, argv []string) error {
	cmd := exec.Command(argv[0], argv[1:]...)
	cmd.Dir = dir
	cmd.Stdin, cmd.Stdout, cmd.Stderr = os.Stdin, os.Stdout, os.Stderr
	// Ctrl+C reaches every program on the terminal: it is the program's to
	// handle (Claude interrupts a turn), and this one waits for it.
	signal.Ignore(os.Interrupt)
	defer signal.Reset(os.Interrupt)
	err := cmd.Run()
	var exit *exec.ExitError
	if errors.As(err, &exit) {
		return nil // the program reported its own failure
	}
	if err != nil {
		return fmt.Errorf("couldn't start %s: %w", name, err)
	}
	return nil
}
