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
bun run generate
bun run build
