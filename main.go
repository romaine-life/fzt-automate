// fzt-automate as its own program, for the repo's tests and go run; in the
// world it is ordos's fzt-automate role (app/fzt-automate's Run).
package main

import (
	"os"

	fztautomate "forgejo.romaine.life/ordos/fzt-automate/app/fzt-automate"
)

func main() { os.Exit(fztautomate.Main(os.Args)) }
