package fztautomate

// The roles of the build this process runs from (ordos.md 2.1). A menu action's
// tool:<name> that names one runs it from this build's own file with the role first,
// never from an install record: in the world every in-world app is a role of the one
// ordos.exe, and at-update records only the apps past the fence (fzt-picker, mGBA,
// String Lab). work-on-app reads which repo a pane's role is from the world's list of
// running roles and each one's build record.

import (
	"encoding/json"
	"fmt"
	"os"
	"path/filepath"
	"strings"

	selfrole "forgejo.romaine.life/romaine-life/at-protocol/gen/go/self"
)

// buildRecord is a build folder's roles.json, written by ordos's build beside its
// ordos.exe: each role's record, by role name.
type buildRecord struct {
	Roles map[string]struct {
		Component string `json:"component"`
	} `json:"roles"`
}

// recordFile is roles.json's name in a build's folder.
const recordFile = "roles.json"

func readBuildRecord(folder string) (buildRecord, error) {
	var r buildRecord
	data, err := os.ReadFile(filepath.Join(folder, recordFile))
	if err != nil {
		return r, err
	}
	if err := json.Unmarshal(data, &r); err != nil {
		return r, fmt.Errorf("%s in %s is unreadable: %w", recordFile, folder, err)
	}
	return r, nil
}

// thisBuild is the folder of the build this process runs from, and roleArgv the command
// line that runs a role of it; tests replace both.
var (
	thisBuild = selfrole.Folder
	roleArgv  = selfrole.Role
)

// buildRoles is the roles of the build this process runs from; none when it runs from
// no world's folder (a component's own build, a test), where no role can be started.
func buildRoles() map[string]bool {
	folder, err := thisBuild()
	if err != nil {
		return nil
	}
	r, err := readBuildRecord(folder)
	if err != nil {
		return nil
	}
	roles := make(map[string]bool, len(r.Roles))
	for name := range r.Roles {
		roles[name] = true
	}
	return roles
}

// toolRole is the role a tool: reference names in roles: the app itself (tool:tuner), or
// a program in it named for a role (tool:feed/feed.exe, tool:site-login/bw-grant.exe).
// Anything else (a data file, a program of an app past the fence) is no role.
func toolRole(ref string, roles map[string]bool) (string, bool) {
	name, file, _ := strings.Cut(ref, "/")
	if file != "" {
		if !strings.EqualFold(filepath.Ext(file), ".exe") || strings.Contains(file, "/") {
			return "", false
		}
		name = strings.TrimSuffix(file, filepath.Ext(file))
	}
	return name, roles[name]
}

// roleWords is the command line a tool: reference to a role runs as: this build's
// ordos.exe, then the role. ok is false for any other word.
func roleWords(arg string, roles map[string]bool) (words []string, ok bool, err error) {
	ref, isTool := strings.CutPrefix(arg, "tool:")
	if !isTool {
		return nil, false, nil
	}
	role, ok := toolRole(ref, roles)
	if !ok {
		return nil, false, nil
	}
	words, err = roleArgv(role)
	return words, true, err
}

// roleRepos maps the pid of each role running in the world to its owner/name repo: the
// component its build's record names for it. A role whose build can't be read is left
// out, and work-on-app then names what the tab runs.
func roleRepos(running []*runningRole) map[uint32]string {
	records := map[string]buildRecord{}
	repos := map[uint32]string{}
	for _, r := range running {
		record, ok := records[r.folder]
		if !ok {
			record, _ = readBuildRecord(r.folder)
			records[r.folder] = record
		}
		if c := record.Roles[r.role].Component; c != "" {
			repos[r.pid] = "romaine-life/" + c
		}
	}
	return repos
}

// runningRole is one role the world runs now (ListRoles).
type runningRole struct {
	role, folder string
	pid          uint32
}

// handRole is the owner/name repo of a process the world holds that is a role someone
// started by hand at a shell prompt (`ordos go-standin hold`, or a role's own name, the
// hard link to ordos.exe): the world started no role there, so ListRoles doesn't name it.
// The world's record of the process says it all: its image is the world's own file (by
// file identity, so a hard link counts), and the role is the image's name when its build
// has a role of that name, else its first argument; the repo is that build's record's
// component for the role. Empty for anything else.
func handRole(image, commandLine string) string {
	if image == "" {
		return ""
	}
	folder := filepath.Dir(image)
	file, err := os.Stat(image)
	if err != nil {
		return ""
	}
	world, err := os.Stat(selfrole.FileIn(folder))
	if err != nil || !os.SameFile(file, world) {
		return ""
	}
	record, err := readBuildRecord(folder)
	if err != nil {
		return ""
	}
	role := strings.ToLower(strings.TrimSuffix(filepath.Base(image), filepath.Ext(image)))
	if _, ok := record.Roles[role]; !ok {
		role = firstArgument(commandLine)
	}
	if c := record.Roles[role].Component; c != "" {
		return "romaine-life/" + c
	}
	return ""
}

// firstArgument is the word after the program in a recorded command line, as Windows
// splits one: the program is up to its closing quote if quoted, else up to a space. A
// role's name holds no quote, backslash or space, so a word that does names no role
// whatever its exact splitting.
func firstArgument(commandLine string) string {
	rest := strings.TrimLeft(commandLine, " \t")
	if after, quoted := strings.CutPrefix(rest, `"`); quoted {
		_, after, ok := strings.Cut(after, `"`)
		if !ok {
			return ""
		}
		rest = after
	} else if i := strings.IndexAny(rest, " \t"); i >= 0 {
		rest = rest[i:]
	} else {
		return ""
	}
	rest = strings.TrimLeft(rest, " \t")
	if i := strings.IndexAny(rest, " \t"); i >= 0 {
		rest = rest[:i]
	}
	return strings.Trim(rest, `"`)
}
