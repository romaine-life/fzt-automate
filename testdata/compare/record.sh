#!/bin/sh
# Records the last Go release's answers (v0.1.255) into tests/data/go.json: a worktree of
# that tag gets recorder_test.go.txt as a test file, and its test writes the answers.
set -e
here=$(cd "$(dirname "$0")/../.." && pwd)
tmp=$(mktemp -d)
git -C "$here" worktree add -q --detach "$tmp/go" v0.1.255
cp "$here/testdata/compare/recorder_test.go.txt" "$tmp/go/app/fzt-automate/recorder_test.go"
(cd "$tmp/go" && FZTA_RECORD="$here/tests/data/go.json" go test -p 4 -count=1 -run TestRecordForRust ./app/fzt-automate)
git -C "$here" worktree remove --force "$tmp/go"
rm -rf "$tmp"
