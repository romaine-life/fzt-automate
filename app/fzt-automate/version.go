package fztautomate

import (
	"forgejo.romaine.life/romaine-life/buildinfo"
	"github.com/romaine-life/fzt/render"
)

// setVersion makes fzt report fzt-automate's release: buildinfo's, which the release
// suite stamps and which ordos sets to this role's own when the role starts (one Go
// archive holds every role, so a stamp in this package couldn't be told apart from the
// others'); a local build reports "dev". It runs when fzt-automate starts, never at
// package init: in ordos every Go role's process runs every role package's init, and
// render.Version is fzt's.
func setVersion() {
	render.Version = buildinfo.Tag()
	if render.Version == "" {
		render.Version = "dev"
	}
}
