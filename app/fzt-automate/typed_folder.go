package fztautomate

// A folder built-in typed at a prompt (windows, programs, reboot) opens its
// folder as the menu shows it, and runs the row picked, as the menu would
// (FZTA-24: nothing is reachable only through the menu).

import (
	"fmt"
	"os"

	"forgejo.romaine.life/ordos/fzt-terminal/tui"
)

// runFolder shows command's folder and runs the pick; its result is the exit code.
func runFolder(command string) int {
	p := &commandFolders{commands: map[string]string{"": command}}
	items := p.LoadChildren("")
	for i := range items {
		items[i].ParentIdx = -1
	}
	if len(items) == 0 {
		fmt.Fprintln(os.Stderr, command+": nothing to list")
		return 1
	}
	pick, err := tui.Run(items, tui.Config{
		Layout: "reverse", Border: true, TreeMode: true, HidePalette: true,
		Title: command, Provider: p,
	})
	if err != nil {
		fmt.Fprintln(os.Stderr, logFailure("", command, "", fail(command+": the picker couldn't draw in this terminal", err)))
		return 1
	}
	if pick.Kind != "select" || pick.Item.Action == nil {
		return 130
	}
	code, _ := runHere(pick.Item.Action.Target, true)
	return code
}
