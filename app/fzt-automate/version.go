package fztautomate

import "github.com/romaine-life/fzt/render"

// version is the release the suite stamps in (pipeline-templates' release suite);
// fzt-automate reports it as render.Version, and a local build as "dev".
var version string

// setVersion makes fzt report fzt-automate's version. It runs when fzt-automate
// starts, never at package init: in ordos every Go role's process runs every
// role package's init, and render.Version is fzt's.
func setVersion() {
	render.Version = version
	if version == "" {
		render.Version = "dev"
	}
}
