package fztautomate

import (
	"os"
	"path/filepath"
	"sync/atomic"

	frontend "forgejo.romaine.life/ordos/fzt-frontend"
	"forgejo.romaine.life/ordos/logline"
)

// syncMenu brings the menu cache up to the tree fzt-frontend serves without a reader ever
// seeing half a file: the sync writes into a folder of its own beside the cache, and each
// file then replaces the cache's in one rename. A menu opening while a sync runs reads the
// old menu or the new one.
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

// syncOnOpen is the sync each menu open starts, so an edit shows by the next open
// (AHT-231). It runs in the resident, the world's own process that serves every menu and
// keeps running after one closes, so a pick that closes the menu doesn't cut it short and
// no process of its own has to outlive anything (kb ordos-container-is-lifetime). Opens
// that come while one runs start no second.
func syncOnOpen(cfgDir string) {
	if !syncing.CompareAndSwap(false, true) {
		return
	}
	go func() {
		defer syncing.Store(false)
		if _, _, err := syncOpened(cfgDir); err != nil {
			logline.OpenFile(filepath.Join(cfgDir, failureLogName)).Warn("menu sync on open failed", "error", masked(inFull(err), 64*1024))
		}
	}()
}

// syncing is set while an open's sync runs; syncOpened is the sync, which tests replace.
var (
	syncing    atomic.Bool
	syncOpened = syncMenu
)
