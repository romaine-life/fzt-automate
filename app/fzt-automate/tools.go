package fztautomate

import (
	"encoding/json"
	"fmt"
	"os"
	"os/exec"
	"path/filepath"
	"runtime"
)

// Legacy publications remain on the NAS. On Windows,
// at-update owns executable releases under Program Files instead.
var (
	toolsNas   = `\\NelsonNAS\tools`
	toolsLocal = filepath.Join(os.Getenv("USERPROFILE"), "tools")
)

type toolCurrent struct {
	Version string `json:"version"`
	Entry   string `json:"entry"`
}

func readToolCurrent(root, name string) (toolCurrent, bool) {
	var c toolCurrent
	data, err := os.ReadFile(filepath.Join(root, name, "current.json"))
	if err != nil || json.Unmarshal(data, &c) != nil || c.Version == "" {
		return c, false
	}
	return c, true
}

// installedTools is at-update's record of the apps it installed on this PC, each
// with its repo and its program, from the app's manifest: the one place a tool's
// program is named (HOMECFG-213, AHT-231). homeSyncTools is home-sync's record of
// the same, in the same form, on a PC that hasn't handed over to at-update; it goes
// when every PC has handed over (AHT-231). Variables so tests can point them
// elsewhere.
var (
	installedTools = filepath.Join(os.Getenv("LOCALAPPDATA"), "at-update", "tools.json")
	homeSyncTools  = filepath.Join(os.Getenv("USERPROFILE"), ".home-sync", "tools.json")
)

// installedTool is one app in the record of what is installed on this PC.
type installedTool struct {
	Tool  string `json:"tool"`
	Repo  string `json:"repo"`
	Entry string `json:"entry"`
}

// readInstalled reads the record of what is installed on this PC: at-update's when
// that file exists, else home-sync's. installer names whose record was read, and
// file is where it is.
func readInstalled() (installed []installedTool, installer, file string, err error) {
	installer, file = "at-update", installedTools
	if _, err := os.Stat(file); err != nil {
		installer, file = "home-sync", homeSyncTools
	}
	data, err := os.ReadFile(file)
	if err != nil {
		return nil, installer, file, fmt.Errorf("can't read %s's record of installed apps: %v", installer, err)
	}
	if err := json.Unmarshal(data, &installed); err != nil {
		return nil, installer, file, fmt.Errorf("%s's record of installed apps (%s) is unreadable: %v", installer, file, err)
	}
	return installed, installer, file, nil
}

// installedFolder is an installed app's current release, under Program Files.
func installedFolder(name string) string {
	return filepath.Join(os.Getenv("ProgramFiles"), "at-home", name, "current")
}

// toolPath is a file in a tool's current release, its program when file is
// empty. On Windows every tool is an installed app: the record names its program, and
// the file is in the tool's current folder under Program Files, never a stale
// copy elsewhere. Elsewhere the NAS names the release (the Drive copy only when
// the NAS can't be read, since Drive can fall behind); the file comes from the
// Drive copy when it holds that release, else from the NAS.
func toolPath(name, file string) (string, error) {
	if runtime.GOOS == "windows" {
		return managedToolPath(name, file)
	}
	c, ok := readToolCurrent(toolsNas, name)
	if !ok {
		if c, ok = readToolCurrent(toolsLocal, name); !ok {
			// Not published: a machine with no NAS, such as the Linux laptop,
			// installs its tools on the PATH.
			if file == "" {
				if p, err := exec.LookPath(name); err == nil {
					return p, nil
				}
			}
			return "", fmt.Errorf("tool %s is not published in %s or on the PATH", name, toolsNas)
		}
	}
	if file == "" {
		file = c.Entry
	}
	for _, root := range []string{toolsLocal, toolsNas} {
		p := filepath.Join(root, name, c.Version, file)
		if _, err := os.Stat(p); err == nil {
			return p, nil
		}
	}
	return "", fmt.Errorf("%s %s has no %s in %s or %s", name, c.Version, file, toolsLocal, toolsNas)
}

func managedToolPath(name, file string) (string, error) {
	installed, installer, record, err := readInstalled()
	if err != nil {
		return "", err
	}
	for _, tool := range installed {
		if tool.Tool != name {
			continue
		}
		if file == "" {
			if tool.Entry == "" {
				return "", fmt.Errorf("%s's record doesn't name %s's program", installer, name)
			}
			file = tool.Entry
		}
		p := filepath.Join(installedFolder(name), file)
		if info, err := os.Stat(p); err == nil && !info.IsDir() {
			return p, nil
		}
		return "", fmt.Errorf("installed tool %s is missing %s", name, p)
	}
	return "", fmt.Errorf("%s isn't an app %s installs on this PC (not in %s)", name, installer, record)
}

// configNas holds each tool's shared settings as its own share, <name>-config, which the
// home cluster can mount too (spt-config, SPT-35).
var configNas = `\\NelsonNAS`

// toolConfigDir is a tool's shared, unversioned settings folder, from the NAS
// (the Drive copy when the NAS can't be read).
func toolConfigDir(name string) (string, error) {
	share := filepath.Join(configNas, name+"-config")
	for _, dir := range []string{share, filepath.Join(toolsLocal, name, "config")} {
		if info, err := os.Stat(dir); err == nil && info.IsDir() {
			return dir, nil
		}
	}
	return "", fmt.Errorf("tool %s has no config folder %s", name, share)
}
