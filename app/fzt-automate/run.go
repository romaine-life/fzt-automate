package fztautomate

import (
	"os"
	"os/exec"
	"path/filepath"
	"runtime"
	"strings"
)

// stepKind is what an entry's action line names.
type stepKind int

const (
	stepBuiltin stepKind = iota // run inside fzt-automate
	stepProgram                 // a program and its arguments, started directly
	stepScript                  // an at command not yet moved off PowerShell (FZT-71)
)

// step is an action line resolved to what runs.
type step struct {
	kind stepKind
	b    *builtin
	args []string // the built-in's arguments, or the program and its arguments
	line string   // the line itself, for a script
	dir  string   // the folder it runs in, when known (tabdir.go)
	app  string   // a system app's name (system:<name>), else empty
}

// systemPrefix starts a system app's line: system:<name> and its program. The
// app has one tab, in the system session (TMUX-167).
const systemPrefix = "system:"

// resolve reads an action line. Its first word is a built-in, else an at
// command still in the at release (a .ps1 in AT_SCRIPTS, run as before until
// it moves), else a program: tool:, tool-config: and ${NAME} words are
// resolved, and the program is found on PATH. A line starting system:<name>
// is a system app, which runs a program.
func resolve(line string) (step, error) {
	args, err := splitArgs(line)
	if err != nil {
		return step{}, err
	}
	app, isApp := "", false
	if len(args) > 0 && strings.HasPrefix(args[0], systemPrefix) {
		app, isApp = strings.TrimPrefix(args[0], systemPrefix), true
		args = args[1:]
	}
	if len(args) == 0 {
		return step{}, failf("the entry has no action")
	}
	if b, ok := builtins[args[0]]; ok {
		if isApp {
			return step{}, failf("the %s app runs %s, a built-in; a system app runs a program", app, args[0])
		}
		rest, err := expandArgs(args[1:])
		if err != nil {
			return step{}, err
		}
		return step{kind: stepBuiltin, b: b, args: rest}, nil
	}
	if isScript(args[0]) {
		if isApp {
			return step{}, failf("the %s app runs %s, an at command not yet moved off PowerShell; a system app runs a program", app, args[0])
		}
		return step{kind: stepScript, line: line}, nil
	}
	args, err = expandArgs(args)
	if err != nil {
		return step{}, err
	}
	return step{kind: stepProgram, args: args, app: app}, nil
}

// isScript says whether name is a command in the at release on AT_SCRIPTS.
func isScript(name string) bool {
	dir := os.Getenv("AT_SCRIPTS")
	if dir == "" || filepath.Base(name) != name {
		return false
	}
	_, err := os.Stat(filepath.Join(dir, name+".ps1"))
	return err == nil
}

// programCommand starts a program with no shell. Its name is looked up on PATH
// when it isn't a path.
func programCommand(args []string) (*exec.Cmd, error) {
	path, err := exec.LookPath(args[0])
	if err != nil {
		return nil, failf("%s isn't installed here (not on PATH)", args[0])
	}
	return exec.Command(path, args[1:]...), nil
}

// scriptCommand runs an at command not yet moved off PowerShell, as before.
func scriptCommand(line string) *exec.Cmd {
	if runtime.GOOS != "windows" {
		return exec.Command("sh", "-c", line)
	}
	return exec.Command(powershell(), "-NoProfile", "-NonInteractive", "-Command", line)
}

// powershell is pwsh where installed, else Windows PowerShell.
func powershell() string {
	if _, err := exec.LookPath("pwsh"); err == nil {
		return "pwsh"
	}
	return "powershell"
}

// label is how a message names what runs: a system app by its name, a built-in by
// its, a program by its file's name, an at command by its first word.
func (s step) label() string {
	switch {
	case s.app != "":
		return s.app
	case s.kind == stepBuiltin:
		return s.b.name
	case s.kind == stepProgram && len(s.args) > 0:
		return strings.TrimSuffix(filepath.Base(s.args[0]), ".exe")
	}
	if f := strings.Fields(s.line); len(f) > 0 {
		return f[0]
	}
	return "it"
}

// selfProgram is this fzt-automate, which a takeover of a terminal built-in runs.
func selfProgram() string {
	if exe, err := os.Executable(); err == nil {
		return exe
	}
	return "fzt-automate"
}
