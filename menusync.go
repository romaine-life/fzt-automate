package main

import (
	"os"
	"path/filepath"

	frontend "github.com/romaine-life/fzt-frontend"
)

// syncMenu brings the menu cache up to the tree fzt-frontend serves without a reader ever
// seeing half a file: the sync writes into a folder of its own beside the cache, and each
// file then replaces the cache's in one rename. A popup opening while a background sync
// runs reads the old menu or the new one.
func syncMenu(cfgDir string) (int, int, error) {
	stage, err := os.MkdirTemp(cfgDir, ".sync-")
	if err != nil {
		return 0, 0, err
	}
	defer os.RemoveAll(stage)
	n, version, err := frontend.SyncMenu(stage)
	if err != nil {
		return 0, 0, err
	}
	for _, name := range []string{"menu-cache.yaml", ".menu-version"} {
		if err := os.Rename(filepath.Join(stage, name), filepath.Join(cfgDir, name)); err != nil {
			return 0, 0, fail("the synced menu couldn't replace the old one", err)
		}
	}
	return n, version, nil
}
