package fztautomate

import (
	"os"
	"path/filepath"
	"slices"
	"testing"
)

// buildFolder is a build's folder whose roles.json names roles, each of its component.
func buildFolder(t *testing.T, roles map[string]string) string {
	t.Helper()
	dir := t.TempDir()
	text := `{"schema": 1, "build": "v0.1.1", "roles": {`
	first := true
	for role, component := range roles {
		if !first {
			text += ","
		}
		first = false
		text += `"` + role + `": {"component": "` + component + `", "kind": "pane"}`
	}
	text += "}}"
	if err := os.WriteFile(filepath.Join(dir, recordFile), []byte(text), 0o644); err != nil {
		t.Fatal(err)
	}
	return dir
}

// useBuild makes dir the build this process runs from, its ordos.exe there.
func useBuild(t *testing.T, dir string) {
	t.Helper()
	oldBuild, oldArgv := thisBuild, roleArgv
	thisBuild = func() (string, error) { return dir, nil }
	roleArgv = func(role string, args ...string) ([]string, error) {
		return append([]string{filepath.Join(dir, "ordos.exe"), role}, args...), nil
	}
	t.Cleanup(func() { thisBuild, roleArgv = oldBuild, oldArgv })
}

// A tool: reference naming a role runs it from this build's ordos.exe, the role first,
// whatever at-update's record says; an app past the fence still comes from the record.
func TestToolReferencesToRolesRunFromThisBuild(t *testing.T) {
	dir := buildFolder(t, map[string]string{"tuner": "tuner", "feed": "feed", "bw-grant": "site-login"})
	useBuild(t, dir)
	exe := filepath.Join(dir, "ordos.exe")
	for _, c := range []struct {
		line []string
		want []string
	}{
		{[]string{"system:tuner", "tool:tuner"}, []string{"system:tuner", exe, "tuner"}},
		{[]string{"tool:feed/feed.exe", "alerts", "menu"}, []string{exe, "feed", "alerts", "menu"}},
		{[]string{"tool:site-login/bw-grant.exe"}, []string{exe, "bw-grant"}},
	} {
		got, err := expandArgs(c.line)
		if err != nil || !slices.Equal(got, c.want) {
			t.Errorf("%q: got %q (%v), want %q", c.line, got, err, c.want)
		}
	}

	// Past the fence: the record (here none) answers, never the world's file.
	old := installedTools
	installedTools = filepath.Join(t.TempDir(), "tools.json")
	t.Cleanup(func() { installedTools = old })
	if err := os.WriteFile(installedTools, []byte(`[{"tool":"mgba","repo":"romaine-life/mgba","entry":"mGBA.exe"}]`), 0o644); err != nil {
		t.Fatal(err)
	}
	for _, line := range [][]string{{"tool:mgba"}, {"tool:power-lines/strings.lua"}, {"tool:fzt-picker/fzt-files.exe"}} {
		got, _ := expandArgs(line)
		if len(got) > 0 && got[0] == exe {
			t.Errorf("%q ran as a role: %q", line, got)
		}
	}
}

// Outside a world's folder no word is a role.
func TestNoRolesOutsideABuild(t *testing.T) {
	useBuild(t, t.TempDir())
	if roles := buildRoles(); len(roles) != 0 {
		t.Fatalf("roles %v from a folder with no roles.json", roles)
	}
}

// work-on-app knows a role in a tab by its process, every role's program being ordos.exe.
func TestWorkOnAppKnowsARoleByItsProcess(t *testing.T) {
	dir := buildFolder(t, map[string]string{"guitar-tabs": "guitar-tabs"})
	roles := roleRepos([]*runningRole{{role: "guitar-tabs", folder: dir, pid: 11}, {role: "gone", folder: t.TempDir(), pid: 12}})
	if roles[11] != "romaine-life/guitar-tabs" || len(roles) != 1 {
		t.Fatalf("role repos %v", roles)
	}
	procs := []process{
		{pid: 10, parent: 1, exe: "pwsh.exe", started: 1},
		{pid: 11, parent: 10, exe: "ordos.exe", started: 2},
	}
	if repo, _ := findApp(procs, 10, map[string]string{}, roles); repo != "romaine-life/guitar-tabs" {
		t.Fatalf("got %q", repo)
	}
}
