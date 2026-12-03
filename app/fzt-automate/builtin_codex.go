package fztautomate

import (
	"context"
	"errors"
	"io"
	"os"
	"os/exec"
	"path/filepath"
	"runtime"
	"strings"

	at "forgejo.romaine.life/romaine-life/at-protocol/gen/go"
)

func init() {
	register(&builtin{name: "launch-codex", usage: "[start-folder]", terminal: true,
		about: "pick a repo from Forgejo (or a folder), then start Codex in this window", run: runLaunchCodex})
	register(&builtin{name: "resume-codex", terminal: true,
		about: "find and resume a past Codex session, across all folders", run: runResumeCodex})
}

func codexProgram() (string, error) {
	p, err := exec.LookPath("codex")
	if err != nil {
		return "", errors.New("Codex isn't installed here; run sync-home")
	}
	if runtime.GOOS != "windows" || strings.EqualFold(filepath.Ext(p), ".exe") {
		return p, nil
	}
	return nativeCodexProgram(filepath.Dir(p))
}

func nativeCodexProgram(shims string) (string, error) {
	base := filepath.Join(shims, "node_modules", "@openai", "codex")
	for _, pattern := range []string{
		filepath.Join(base, "node_modules", "@openai", "codex-win32-*", "vendor", "*", "bin", "codex.exe"),
		filepath.Join(base, "vendor", "*", "codex", "codex.exe"),
	} {
		matches, _ := filepath.Glob(pattern)
		if len(matches) == 1 {
			return matches[0], nil
		}
	}
	return "", errors.New("Codex's native npm executable is missing; run sync-home")
}

func runLaunchCodex(ctx context.Context, out io.Writer, args []string) (string, error) {
	if len(args) > 1 {
		return "", usageError(builtins["launch-codex"])
	}
	if _, _, err := callerPane(); err != nil {
		return "", err
	}
	program, err := codexProgram()
	if err != nil {
		return "", err
	}
	start := pickDir(ctx)
	if start == "" {
		start = reposRoot
	}
	dir, err := launchFolder(ctx, out, "Codex", start, args)
	if err != nil || dir == "" {
		return "", err
	}
	return "", startCodex(ctx, program, dir)
}

func runResumeCodex(ctx context.Context, out io.Writer, args []string) (string, error) {
	if len(args) != 0 {
		return "", usageError(builtins["resume-codex"])
	}
	program, err := codexProgram()
	if err != nil {
		return "", err
	}
	dir := pickDir(ctx)
	if dir == "" {
		dir, err = os.Getwd()
		if err != nil {
			return "", err
		}
	}
	// Codex's own picker includes named sessions, previews, and all projects;
	// its recorded cwd is restored when the selected session resumes.
	return "", startCodex(ctx, program, dir, "resume", "--all")
}

func startCodex(ctx context.Context, program, dir string, args ...string) error {
	// The shared Codex daemon keeps the environment of its first terminal, so
	// this runtime stays in its pane (--no-daemon). In its own tab the pane
	// restarts as Codex and stays when Codex fails, showing why; typed in a
	// shell, Codex runs as the shell's (handoff.go).
	argv := append([]string{program, "--no-daemon"}, args...)
	return respawnHere(dir, "Codex", &at.Program{Argv: argv, WorkingDirectory: dir, Keep: at.Keep_KEEP_FAILED})
}
