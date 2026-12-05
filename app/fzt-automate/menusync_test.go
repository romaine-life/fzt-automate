package fztautomate

import (
	"errors"
	"os"
	"path/filepath"
	"strings"
	"testing"
	"time"
)

// Each open starts a sync in the resident; opens while one runs start no second, and a
// failed sync is written to the failure log.
func TestSyncOnOpenRunsOneAtATimeAndLogsFailure(t *testing.T) {
	dir := t.TempDir()
	release := make(chan struct{})
	started := make(chan struct{}, 4)
	before := syncOpened
	syncOpened = func(string) (int, int, error) {
		started <- struct{}{}
		<-release
		return 0, 0, errors.New("fzt-frontend didn't answer")
	}
	t.Cleanup(func() { syncOpened = before })

	syncOnOpen(dir)
	<-started
	syncOnOpen(dir)
	syncOnOpen(dir)
	close(release)
	for syncing.Load() {
		time.Sleep(time.Millisecond)
	}
	if n := len(started); n != 0 {
		t.Fatalf("%d more syncs started while one ran", n)
	}
	log, err := os.ReadFile(filepath.Join(dir, failureLogName))
	if err != nil || !strings.Contains(string(log), "fzt-frontend didn't answer") {
		t.Fatalf("failure log %q (%v)", log, err)
	}
}
