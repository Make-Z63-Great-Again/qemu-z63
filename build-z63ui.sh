#!/bin/sh
set -eu
cd "$(dirname "$0")"
localdir="$PWD/.local"
export PATH="$localdir/go/bin:$localdir/node_modules/.bin:$PATH"
export GOPATH="$localdir/gopath" GOCACHE="$localdir/go-cache"
cd z63ui
bun install --frozen-lockfile
go mod download
go mod verify
if [ ! -f resources/icon.png ]; then
    # Reuse the pinned MyGo template icon without shipping a binary asset.
    template=$(mktemp -d "${TMPDIR:-/tmp}/z63ui.XXXXXXXX")
    trap 'rm -rf "$template"' EXIT
    mygo=$(go list -m -f '{{.Dir}}' github.com/egoist/mygo)
    GOPROXY=off bun run mygo init -template native -mygo "$mygo" "$template/icon"
    mkdir -p resources
    cp "$template/icon/resources/icon.png" resources/icon.png
fi
bun run generate
bun run build
