package fztautomate

// work-on-app opens an agent in the repo of the app running in the tab it was
// started from (TMUX-102). The running program is the only thing Nelson needs to
// know: which repo holds it comes from the record of what is installed here, and
// home-sync's machine/state.json for what isn't installed.

import (
	"context"
	"encoding/json"
	"errors"
	"fmt"
	"io"
	"os"
	"os/exec"
	"path"
	"path/filepath"
	"runtime"
	"sort"
	"strings"

	at "forgejo.romaine.life/romaine-life/at-protocol/gen/go"
)

const (
	// originWindowOption is the window option a work-on-app tab is opened with, naming
	// the window it came from (@3): the world holds it, so the built-in asks the world
	// for it rather than reading its environment (language-and-tools 3).
	originWindowOption = "@at-origin-window"
	forgejoBase        = "https://forgejo.romaine.life/"
)

// reposRoot is where repos are checked out: D:\repos on the PCs, /d/repos on the
// Linux laptop.
var reposRoot = map[bool]string{true: `D:\repos`, false: "/d/repos"}[runtime.GOOS == "windows"]

// homeState is home-sync's machine/state.json, read live from the NAS.
var homeState = `\\NelsonNAS\files\shell-config-profile-home\machine\state.json`

func init() {
	register(&builtin{name: "work-on-app", usage: "claude|codex", terminal: true,
		about: "start an agent in the repo of the app running in the tab you came from", run: runWorkOnApp})
}

// process is one running program. started orders children, and rules out a
// child whose parent id was reused. repo is set for a role started by hand
// (handRole), which the world's list of the roles it started doesn't name.
type process struct {
	pid, parent uint32
	exe         string
	started     uint64
	repo        string
}

// appRepos maps a program's file name, lower case, to its owner/name repo:
// every installed app's programs, from the record of what is installed on this PC
// (readInstalled: at-update's, else home-sync's) and its current release's
// folder, and what isn't installed, from the appRepos block of home-sync's
// state.json at file.
func appRepos(file string) (map[string]string, error) {
	installed, _, _, err := readInstalled()
	if err != nil {
		return nil, fmt.Errorf("can't read which repo each app is in: %w", err)
	}
	data, err := os.ReadFile(file)
	if err != nil {
		return nil, fmt.Errorf("can't read which repo each app is in: %w", err)
	}
	var state struct {
		AppRepos map[string]string `json:"appRepos"`
	}
	if err := json.Unmarshal(data, &state); err != nil {
		return nil, fmt.Errorf("can't read %s: %w", file, err)
	}
	repos := map[string]string{}
	for _, tool := range installed {
		if tool.Repo == "" {
			continue
		}
		// The record names one program; a release can hold more (at-home-tools).
		programs := []string{tool.Entry}
		if entries, err := os.ReadDir(installedFolder(tool.Tool)); err == nil {
			for _, e := range entries {
				if !e.IsDir() {
					programs = append(programs, e.Name())
				}
			}
		}
		for _, program := range programs {
			if strings.EqualFold(filepath.Ext(program), ".exe") {
				repos[strings.ToLower(filepath.Base(program))] = tool.Repo
			}
		}
	}
	for exe, repo := range state.AppRepos {
		repos[strings.ToLower(exe)] = repo
	}
	return repos, nil
}

// findApp walks down from the pane's own process, newest child first, and
// gives the first known program. As in at-tmux's pane_current_command, the
// pane's own process counts only when nothing below it does: it is the shell
// or launcher the app runs in, and an app the at menu starts runs under
// fzt-automate. A role of the world is known by its process (roles: pid to repo,
// for the roles the world started; p.repo, for one started by hand), since every
// role's program is ordos.exe; any other program by its file's name (repos). The
// second result names what the pane is running when no app was recognized.
func findApp(procs []process, root uint32, repos map[string]string, roles map[uint32]string) (repo, running string) {
	known := func(p process) (string, bool) {
		if repo, ok := roles[p.pid]; ok {
			return repo, true
		}
		if p.repo != "" {
			return p.repo, true
		}
		repo, ok := repos[strings.ToLower(p.exe)]
		return repo, ok
	}
	children := map[uint32][]process{}
	var top *process
	for i, p := range procs {
		if p.pid == root {
			top = &procs[i]
		} else {
			children[p.parent] = append(children[p.parent], p)
		}
	}
	if top == nil {
		return "", ""
	}
	jobs := func(p process) []process {
		var kids []process
		for _, k := range children[p.pid] {
			if k.started >= p.started && !strings.EqualFold(k.exe, "conhost.exe") {
				kids = append(kids, k)
			}
		}
		sort.SliceStable(kids, func(i, j int) bool { return kids[i].started > kids[j].started })
		return kids
	}
	for queue := jobs(*top); len(queue) > 0; queue = queue[1:] {
		p := queue[0]
		if repo, ok := known(p); ok {
			return repo, ""
		}
		if running == "" {
			running = p.exe
		}
		queue = append(queue, jobs(p)...)
	}
	if repo, ok := known(*top); ok {
		return repo, ""
	}
	if running == "" {
		running = top.exe
	}
	return "", running
}

// paneProcesses asks the world what runs in the active pane of window: every process
// its record holds under that pane, still running (ListProcesses, kb
// ordos-records-processes-per-role), and the pane's own program among them. Nothing
// here walks the process table. The world keeps that record from its jobs, on
// Windows only so far: elsewhere the world answers that it can't, and work-on-app
// says so.
func paneProcesses(window string) (procs []process, root uint32, err error) {
	target, err := parseWindow(window)
	if err != nil {
		return nil, 0, err
	}
	ctx, cancel := context.WithTimeout(context.Background(), askTimeout)
	defer cancel()
	id := at.Known(at.Field_FIELD_PANE_ID)
	r, err := world.Query(ctx, &at.Query{Target: target, Fields: []*at.FieldRef{id}})
	if err != nil {
		return nil, 0, fmt.Errorf("the world can't say what tab %s is running: %w", window, err)
	}
	pane := r.Lookup(id).GetPane()
	if pane == nil {
		return nil, 0, fmt.Errorf("the world gave no pane for tab %s", window)
	}
	n := pane.GetId()
	recorded, err := world.ListProcesses(ctx, &at.ListProcesses{Pane: &n, Running: true})
	if err != nil {
		return nil, 0, fmt.Errorf("the world can't say what tab %s is running: %w", window, err)
	}
	return panesProcesses(recorded.GetProcesses())
}

// panesProcesses reads one pane's records: each process, and the pane's own program
// (the owner its records name, which its job holds too). A role started by hand is
// known from its record's image and command line (handRole).
func panesProcesses(records []*at.ProcessRecord) (procs []process, root uint32, err error) {
	for _, r := range records {
		procs = append(procs, process{
			pid: r.GetPid(), parent: r.GetParent(),
			exe:     imageName(r.GetImage()),
			started: uint64(r.GetStarted()),
			repo:    handRole(r.GetImage(), r.GetCommandLine()),
		})
		if r.GetPid() == r.GetOwner() {
			root = r.GetPid()
		}
	}
	if root == 0 {
		return nil, 0, errors.New("the world recorded no program running in that tab")
	}
	return procs, root, nil
}

// imageName is a recorded image's file name: the record has the full path
// (C:\...\pwsh.exe), the repos are known by the name alone.
func imageName(image string) string {
	if i := strings.LastIndexAny(image, `\/`); i >= 0 {
		return image[i+1:]
	}
	return image
}

// originWindow is the window the tab this runs in was opened from: its
// originWindowOption, empty when it has none or the world can't say.
func originWindow() string {
	ctx, cancel := context.WithTimeout(context.Background(), askTimeout)
	defer cancel()
	field := at.User(originWindowOption)
	r, err := world.Query(ctx, &at.Query{Target: at.CallerTarget(), Fields: []*at.FieldRef{field}})
	if err != nil {
		return ""
	}
	return r.Lookup(field).GetText()
}

// worldRoleRepos is the repo of each role the world runs now, by its pid (roleRepos);
// none when the world can't say, and the tab's programs are then known by name alone.
func worldRoleRepos() map[uint32]string {
	ctx, cancel := context.WithTimeout(context.Background(), askTimeout)
	defer cancel()
	r, err := world.ListRoles(ctx, &at.ListRoles{})
	if err != nil {
		return nil
	}
	running := make([]*runningRole, 0, len(r.GetRoles()))
	for _, role := range r.GetRoles() {
		running = append(running, &runningRole{role: role.GetRole(), folder: role.GetFolder(), pid: role.GetPid()})
	}
	return roleRepos(running)
}

// repoCheckout gives the local checkout of an owner/name repo, cloning it when
// this PC doesn't have one, so the key works the same on every home PC.
func repoCheckout(ctx context.Context, out io.Writer, root, repo string) (string, error) {
	dir := filepath.Join(root, path.Base(repo))
	if _, err := os.Stat(filepath.Join(dir, ".git")); err == nil {
		return dir, nil
	}
	if _, err := os.Stat(dir); err == nil {
		return "", fmt.Errorf("%s exists but isn't a git checkout", dir)
	}
	fmt.Fprintf(out, "Cloning %s into %s\n", repo, dir)
	cmd := exec.CommandContext(ctx, "git", "clone", forgejoBase+repo+".git", dir)
	cmd.Stdout, cmd.Stderr = out, out
	if err := cmd.Run(); err != nil {
		return "", fmt.Errorf("couldn't clone %s: %w", repo, err)
	}
	return dir, nil
}

func agentName(agent string) string {
	if agent == "codex" {
		return "Codex"
	}
	return "Claude"
}

// workFolder is the folder the agent starts in: the app's repo, else one the
// person picks, with the picker saying why it appeared.
func workFolder(ctx context.Context, out io.Writer, agent, window string) (string, error) {
	repos, err := appRepos(homeState)
	if err != nil {
		return "", err
	}
	procs, pid, err := paneProcesses(window)
	if err != nil {
		return "", err
	}
	repo, running := findApp(procs, pid, repos, worldRoleRepos())
	if repo != "" {
		return repoCheckout(ctx, out, reposRoot, repo)
	}
	start := tabFolder(window)
	if start == "" {
		start = reposRoot
	}
	if running == "" {
		running = "nothing"
	}
	title := fmt.Sprintf("No app recognized (that tab is running %s). Start %s in", running, agentName(agent))
	return pickFolder(ctx, "--title", title, "--start-dir", start)
}

func runWorkOnApp(ctx context.Context, out io.Writer, args []string) (string, error) {
	if len(args) != 1 || (args[0] != "claude" && args[0] != "codex") {
		return "", usageError(builtins["work-on-app"])
	}
	agent := args[0]
	window := originWindow()
	if window == "" {
		return "", errors.New("the world didn't say which tab this was started from: use the at menu or the Ctrl+T chord")
	}
	dir, err := workFolder(ctx, out, agent, window)
	if err != nil || dir == "" {
		return "", err
	}
	if agent == "claude" {
		return "", startClaude(dir, "", false)
	}
	program, err := codexProgram()
	if err != nil {
		return "", err
	}
	return "", startCodex(ctx, program, dir)
}
