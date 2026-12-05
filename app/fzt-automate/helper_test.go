package fztautomate

import (
	"context"
	"errors"
	"fmt"
	"os"
	"strconv"
	"testing"
	"time"

	at "forgejo.romaine.life/ordos/language/gen/go"
)

// The test binary stands in for the programs an entry names: with
// FZT_TEST_HELPER set it runs one of these instead of the tests.
//
//	print <line>...      each line on stdout
//	env <name>...        a row per variable: its name, then its value
//	exit <code>          exit with code
//	sleep <seconds>      wait, then exit 0
//	palette <arg>...     a row per argument (a copy named strip)
//	--serve              fzt-automate --serve (serve.go)
func TestMain(m *testing.M) {
	connectWorld = func(context.Context) (*at.World, string, error) { return nil, "", errors.New("no world in tests") }
	syncOpened = func(string) (int, int, error) { return 0, 0, nil } // a menu's open never reaches fzt-frontend
	if os.Getenv("FZT_TEST_HELPER") != "" {
		os.Exit(helper(os.Args[1:]))
	}
	// A failure a test provokes is logged where the test can't reach Nelson's own
	// failure log (logFailure with no folder writes to configDir()).
	dir, err := os.MkdirTemp("", "fzt-automate-test-")
	if err != nil {
		panic(err)
	}
	os.Setenv("FZT_CONFIG_DIR", dir)
	code := m.Run()
	os.RemoveAll(dir)
	os.Exit(code)
}

func helper(args []string) int {
	if len(args) == 0 {
		return 2
	}
	switch args[0] {
	case serveArg:
		return serveMain()
	case "failure-log":
		fmt.Println(logFailure("", "test program", "test folder", failf("%s", args[1])))
		return 0
	case "print":
		for _, l := range args[1:] {
			fmt.Println(l)
		}
		return 0
	case "env":
		for _, name := range args[1:] {
			fmt.Printf("%s\t%s\n", name, os.Getenv(name))
		}
		return 0
	case "exit":
		n, _ := strconv.Atoi(args[1])
		return n
	case "sleep":
		n, _ := strconv.Atoi(args[1])
		time.Sleep(time.Duration(n) * time.Second)
		return 0
	case "palette":
		// Started as strip (a copy of this binary by that name): a row per
		// argument after palette, so a test sees what it was told.
		for _, a := range args[1:] {
			fmt.Println(a)
		}
		return 0
	}
	return 2
}

// helperLine is an action line that runs the test binary as a helper program.
func helperLine(t *testing.T, args ...string) string {
	t.Helper()
	t.Setenv("FZT_TEST_HELPER", "1")
	exe, err := os.Executable()
	if err != nil {
		t.Fatal(err)
	}
	return joinArgs(append([]string{exe}, args...)...)
}
