package fztautomate

import (
	"context"

	at "forgejo.romaine.life/romaine-life/at-protocol/gen/go"
)

// openOutside hands a link, file, folder or program (with its arguments, started
// in dir; dir may be empty) past the fence to the PC: the world opens it outside
// every job it holds, as Explorer would, so it outlives the menu, its popup and
// pane, and is no longer the world's (kb ordos-windows-apps-handed-to-windows).
// The world refuses its own file: a role is started as a role. A program that
// would join its opener's console (mGBA) has none of the menu's to join.
func openOutside(target string, args []string, dir string) error {
	ctx, cancel := context.WithTimeout(context.Background(), askTimeout)
	defer cancel()
	return world.OpenOutside(ctx, &at.OpenOutside{Program: &at.Program{Argv: append([]string{target}, args...), WorkingDirectory: dir}})
}

// openURL hands a URL (or any registered protocol, such as spotify:) to the PC.
func openURL(target string) error {
	return openOutside(withScheme(target), nil, "")
}
