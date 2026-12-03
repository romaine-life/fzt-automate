package fztautomate

import (
	"os/exec"
	"syscall"

	"golang.org/x/sys/windows"
)

// syncInBackground starts `fzt-automate --sync` on its own, with no console, and leaves
// it: it outlives the popup, so a pick that closes the menu doesn't cut it short.
func syncInBackground() {
	argv := append(self(), "--sync")
	cmd := exec.Command(argv[0], argv[1:]...)
	cmd.SysProcAttr = &syscall.SysProcAttr{CreationFlags: windows.DETACHED_PROCESS | windows.CREATE_NO_WINDOW}
	if cmd.Start() == nil {
		cmd.Process.Release()
	}
}
