//go:build !windows

package main

func listProcesses() ([]process, error) {
	return nil, failf("work-on-app works on Windows only")
}
