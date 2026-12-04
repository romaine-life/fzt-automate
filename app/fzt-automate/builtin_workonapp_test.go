package fztautomate

import (
	"context"
	"io"
	"os"
	"path/filepath"
	"strings"
	"testing"

	at "forgejo.romaine.life/romaine-life/at-protocol/gen/go"
)

const stateSample = `{"tools":{"gone":{"repo":"romaine-life/gone","assets":{"gone.exe":"gone.exe"}}},
 "appRepos":{"Shows-Remote.exe":"nelsong6/shows-remote"}}`

const recordSample = `[
 {"tool":"at","repo":"romaine-life/at","tag":"v1","entry":"commands.json"},
 {"tool":"guitar-tabs","repo":"romaine-life/guitar-tabs","tag":"v1","entry":"guitar-tabs.exe"},
 {"tool":"at-home-tools","repo":"romaine-life/at-home-tools","tag":"v1","entry":"homesvc-linux-amd64"}
]`

// installRecords points the readers at records under a temp folder, at-update's
// holding atUpdate and home-sync's holding homeSync, each absent when "", and at an
// at-home-tools release holding a second program.
func installRecords(t *testing.T, atUpdate, homeSync string) {
	t.Helper()
	dir := t.TempDir()
	oldInstalled, oldHomeSync := installedTools, homeSyncTools
	t.Cleanup(func() { installedTools, homeSyncTools = oldInstalled, oldHomeSync })
	installedTools, homeSyncTools = filepath.Join(dir, "at-update", "tools.json"), filepath.Join(dir, ".home-sync", "tools.json")
	t.Setenv("ProgramFiles", filepath.Join(dir, "programs"))
	files := map[string]string{filepath.Join(installedFolder("at-home-tools"), "activity.exe"): "x",
		filepath.Join(installedFolder("at-home-tools"), "homesvc-linux-amd64"): "x"}
	if atUpdate != "" {
		files[installedTools] = atUpdate
	}
	if homeSync != "" {
		files[homeSyncTools] = homeSync
	}
	for file, body := range files {
		if err := os.MkdirAll(filepath.Dir(file), 0o755); err != nil {
			t.Fatal(err)
		}
		if err := os.WriteFile(file, []byte(body), 0o644); err != nil {
			t.Fatal(err)
		}
	}
}

func sampleRepos(t *testing.T) map[string]string {
	t.Helper()
	installRecords(t, recordSample, "")
	file := filepath.Join(t.TempDir(), "state.json")
	if err := os.WriteFile(file, []byte(stateSample), 0o644); err != nil {
		t.Fatal(err)
	}
	repos, err := appRepos(file)
	if err != nil {
		t.Fatal(err)
	}
	return repos
}

// A PC that hasn't handed over to at-update has only home-sync's record, which is
// read then; at-update's is read once it exists, whatever home-sync's still says
// (AHT-231).
func TestAppReposReadsHomeSyncsRecordUntilAtUpdateHasOne(t *testing.T) {
	state := filepath.Join(t.TempDir(), "state.json")
	if err := os.WriteFile(state, []byte(stateSample), 0o644); err != nil {
		t.Fatal(err)
	}
	old := `[{"tool":"guitar-tabs","repo":"romaine-life/old-tabs","tag":"v1","entry":"guitar-tabs.exe"}]`
	installRecords(t, "", old)
	if repos, err := appRepos(state); err != nil || repos["guitar-tabs.exe"] != "romaine-life/old-tabs" {
		t.Fatalf("home-sync's record: %v %v", repos, err)
	}
	installRecords(t, recordSample, old)
	if repos, err := appRepos(state); err != nil || repos["guitar-tabs.exe"] != "romaine-life/guitar-tabs" {
		t.Fatalf("at-update's record: %v %v", repos, err)
	}
	installRecords(t, "", "")
	if _, err := appRepos(state); err == nil {
		t.Fatal("no error with no record of what is installed")
	}
}

func TestAppReposCoversInstalledAndListedPrograms(t *testing.T) {
	repos := sampleRepos(t)
	want := map[string]string{
		"guitar-tabs.exe":  "romaine-life/guitar-tabs",
		"activity.exe":     "romaine-life/at-home-tools",
		"shows-remote.exe": "nelsong6/shows-remote",
	}
	if len(repos) != len(want) {
		t.Fatalf("repos = %v", repos)
	}
	for exe, repo := range want {
		if repos[exe] != repo {
			t.Errorf("%s = %q, want %q", exe, repos[exe], repo)
		}
	}
}

func TestAppReposSaysWhenTheStateCannotBeRead(t *testing.T) {
	installRecords(t, recordSample, "")
	if _, err := appRepos(filepath.Join(t.TempDir(), "missing.json")); err == nil {
		t.Fatal("no error for a missing state file")
	}
}

func TestFindAppDirectlyInThePane(t *testing.T) {
	procs := []process{{pid: 10, parent: 1, exe: "guitar-tabs.exe", started: 100}}
	if repo, _ := findApp(procs, 10, sampleRepos(t), nil); repo != "romaine-life/guitar-tabs" {
		t.Fatalf("repo = %q", repo)
	}
}

func TestFindAppBelowAShell(t *testing.T) {
	procs := []process{
		{pid: 10, parent: 1, exe: "pwsh.exe", started: 100},
		{pid: 11, parent: 10, exe: "conhost.exe", started: 101},
		{pid: 12, parent: 10, exe: "SHOWS-REMOTE.EXE", started: 102},
	}
	if repo, _ := findApp(procs, 10, sampleRepos(t), nil); repo != "nelsong6/shows-remote" {
		t.Fatalf("repo = %q", repo)
	}
}

func TestFindAppPrefersTheNewestChild(t *testing.T) {
	procs := []process{
		{pid: 10, parent: 1, exe: "pwsh.exe", started: 100},
		{pid: 11, parent: 10, exe: "activity.exe", started: 101},
		{pid: 12, parent: 10, exe: "guitar-tabs.exe", started: 102},
	}
	if repo, _ := findApp(procs, 10, sampleRepos(t), nil); repo != "romaine-life/guitar-tabs" {
		t.Fatalf("repo = %q", repo)
	}
}

// The at menu starts an app as a child of fzt-automate, the pane's own
// process, which home-sync also installs (TMUX-171).
func TestFindAppSkipsTheLauncherItRunsUnder(t *testing.T) {
	procs := []process{
		{pid: 10, parent: 1, exe: "fzt-automate.exe", started: 100},
		{pid: 11, parent: 10, exe: "pwsh.exe", started: 101},
		{pid: 12, parent: 11, exe: "guitar-tabs.exe", started: 102},
	}
	repos := sampleRepos(t)
	repos["fzt-automate.exe"] = "romaine-life/fzt-automate"
	if repo, _ := findApp(procs, 10, repos, nil); repo != "romaine-life/guitar-tabs" {
		t.Fatalf("repo = %q", repo)
	}
}

func TestFindAppNamesTheJobBeforeTheShell(t *testing.T) {
	procs := []process{
		{pid: 10, parent: 1, exe: "pwsh.exe", started: 100},
		{pid: 11, parent: 10, exe: "vim.exe", started: 101},
	}
	repo, running := findApp(procs, 10, sampleRepos(t), nil)
	if repo != "" || running != "vim.exe" {
		t.Fatalf("repo = %q, running = %q", repo, running)
	}
}

func TestFindAppIgnoresAChildOfAReusedParentID(t *testing.T) {
	procs := []process{
		{pid: 10, parent: 1, exe: "pwsh.exe", started: 100},
		{pid: 11, parent: 10, exe: "guitar-tabs.exe", started: 50},
	}
	repo, running := findApp(procs, 10, sampleRepos(t), nil)
	if repo != "" || running != "pwsh.exe" {
		t.Fatalf("repo = %q, running = %q", repo, running)
	}
}

func TestFindAppNamesWhatRunsWhenNoAppMatches(t *testing.T) {
	procs := []process{{pid: 10, parent: 1, exe: "pwsh.exe", started: 100}}
	repo, running := findApp(procs, 10, sampleRepos(t), nil)
	if repo != "" || running != "pwsh.exe" {
		t.Fatalf("repo = %q, running = %q", repo, running)
	}
}

func TestRepoCheckoutUsesAnExistingCheckout(t *testing.T) {
	root := t.TempDir()
	want := filepath.Join(root, "guitar-tabs")
	if err := os.MkdirAll(filepath.Join(want, ".git"), 0o755); err != nil {
		t.Fatal(err)
	}
	got, err := repoCheckout(context.Background(), io.Discard, root, "romaine-life/guitar-tabs")
	if err != nil || got != want {
		t.Fatalf("got %q, %v", got, err)
	}
}

func TestRepoCheckoutRefusesAFolderThatIsNotACheckout(t *testing.T) {
	root := t.TempDir()
	if err := os.Mkdir(filepath.Join(root, "guitar-tabs"), 0o755); err != nil {
		t.Fatal(err)
	}
	_, err := repoCheckout(context.Background(), io.Discard, root, "romaine-life/guitar-tabs")
	if err == nil || !strings.Contains(err.Error(), "isn't a git checkout") {
		t.Fatalf("err = %v", err)
	}
}

func TestWorkOnAppNeedsItsOriginTab(t *testing.T) {
	_, err := runWorkOnApp(context.Background(), io.Discard, []string{"claude"})
	if err == nil || !strings.Contains(err.Error(), "which tab") {
		t.Fatalf("err = %v", err)
	}
}

func TestWorkOnAppTakesOnlyKnownAgents(t *testing.T) {
	if _, err := runWorkOnApp(context.Background(), io.Discard, []string{"gemini"}); err == nil {
		t.Fatal("no usage error")
	}
}

func TestTakeoverTellsTheNewTabWhereItCameFrom(t *testing.T) {
	req, err := takeoverRequest("@3", "/dev/pty0", step{kind: stepBuiltin, b: builtins["work-on-app"], args: []string{"claude"}})
	if err != nil {
		t.Fatal(err)
	}
	if got := req.GetOptions()[originWindowOption]; got != "@3" {
		t.Fatalf("%s = %q", originWindowOption, got)
	}
	if env := req.GetProgram().GetEnvironment(); len(env) != 0 {
		t.Fatalf("the tab's program got an environment: %v", env)
	}
}

// The tab names where it came from in a window option the world holds, read through
// the caller's pane.
func TestWorkOnAppAsksTheWorldWhereItCameFrom(t *testing.T) {
	useWorld(t, &fakeWorld{caller: &fakePane{id: 4, options: map[string]string{"at-origin-window": "@3"}}})
	if got := originWindow(); got != "@3" {
		t.Fatalf("origin window %q, want @3", got)
	}
	useWorld(t, &fakeWorld{caller: &fakePane{id: 4}})
	if got := originWindow(); got != "" {
		t.Fatalf("origin window %q from a tab with none", got)
	}
}

// work-on-app reads what runs in the tab from the world's record of the pane's processes
// (ListProcesses), asking only for the running ones, and starts from the pane's own
// program: no process-table walk.
func TestWorkOnAppReadsTheTabsProcessesFromTheWorld(t *testing.T) {
	f := useWorld(t, &fakeWorld{
		windows: map[uint32]*fakePane{3: {id: 5}},
		procs: map[uint32][]*at.ProcessRecord{5: {
			{Pid: 10, Parent: 1, Owner: 10, Image: `C:\Program Files\PowerShell\7\pwsh.exe`, Started: 100},
			{Pid: 12, Parent: 10, Owner: 10, Image: `C:\Program Files\guitar-tabs\guitar-tabs.exe`, Started: 102},
		}},
	})
	procs, root, err := paneProcesses("@3")
	if err != nil || root != 10 {
		t.Fatalf("root %d err %v", root, err)
	}
	if repo, _ := findApp(procs, root, sampleRepos(t), nil); repo != "romaine-life/guitar-tabs" {
		t.Fatalf("repo = %q", repo)
	}
	var asked *at.ListProcesses
	for _, r := range f.sent() {
		if l, ok := r.(*at.ListProcesses); ok {
			asked = l
		}
	}
	if asked == nil || asked.GetPane() != 5 || !asked.GetRunning() {
		t.Fatalf("asked %v, want pane 5's running processes", asked)
	}
}

// A pane the world holds no running program for is said, not searched for.
func TestWorkOnAppSaysWhenTheWorldRecordsNothingInTheTab(t *testing.T) {
	useWorld(t, &fakeWorld{windows: map[uint32]*fakePane{3: {id: 5}}})
	if _, _, err := paneProcesses("@3"); err == nil {
		t.Fatal("no error for a tab with nothing recorded")
	}
}

// A role typed at a shell prompt runs as ordos.exe (or a hard link to it) under the shell,
// and the world started no role there, so its list of roles doesn't name it. work-on-app
// knows it from the world's record of the pane's processes: an image that is the world's
// own file, and the role its build's record names by the image's name or the first
// argument. A copy of the file, or a word that is no role, is not a role.
func TestWorkOnAppKnowsARoleStartedByHand(t *testing.T) {
	dir := buildFolder(t, map[string]string{"go-standin": "ordos", "guitar-tabs": "guitar-tabs", "tuner": "tuner"})
	world := filepath.Join(dir, "ordos.exe")
	if err := os.WriteFile(world, []byte("the world's file"), 0o755); err != nil {
		t.Fatal(err)
	}
	link := filepath.Join(dir, "guitar-tabs.exe")
	if err := os.Link(world, link); err != nil {
		t.Fatal(err)
	}
	// A file like the world's that isn't it.
	copied := filepath.Join(dir, "tuner.exe")
	if err := os.WriteFile(copied, []byte("the world's file"), 0o755); err != nil {
		t.Fatal(err)
	}
	cmd := `C:\Windows\System32\cmd.exe`
	for _, c := range []struct {
		name, image, line, repo, running string
	}{
		{"the world's file and a role", world, `"` + world + `" go-standin hold`, "romaine-life/ordos", ""},
		{"unquoted, the role's word quoted", world, world + ` "guitar-tabs"`, "romaine-life/guitar-tabs", ""},
		{"a role's hard link", link, `guitar-tabs --demo`, "romaine-life/guitar-tabs", ""},
		{"a word that is no role", world, `"` + world + `" split-window -h`, "", "ordos.exe"},
		{"no word at all", world, `"` + world + `"`, "", "ordos.exe"},
		{"a copy of the file", copied, `tuner`, "", "tuner.exe"},
	} {
		useWorld(t, &fakeWorld{
			windows: map[uint32]*fakePane{3: {id: 5}},
			procs: map[uint32][]*at.ProcessRecord{5: {
				{Pid: 10, Parent: 1, Owner: 10, Image: cmd, CommandLine: "cmd.exe", Started: 100},
				{Pid: 12, Parent: 10, Owner: 10, Image: c.image, CommandLine: c.line, Started: 102},
			}},
		})
		procs, root, err := paneProcesses("@3")
		if err != nil {
			t.Fatalf("%s: %v", c.name, err)
		}
		// The world started no role here: its list names none.
		repo, running := findApp(procs, root, map[string]string{}, nil)
		if repo != c.repo || running != c.running {
			t.Fatalf("%s: found %q running %q, want %q running %q", c.name, repo, running, c.repo, c.running)
		}
	}
}
