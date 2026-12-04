#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Juan Sánchez Jurado
#
# Builds vcsprobe against a Gopher2600 source checkout (https://github.com/JetSetIlly/Gopher2600, GPL-3.0-or-later):
#   sh tools/assistant_eval/probe/build.sh <Gopher2600 checkout> [output]
# The program is compiled as if it were a package of Gopher2600's own module (go build -overlay), so it uses the
# checkout's go.mod and go.sum as they are and nothing is written into the checkout. Needs Go (the version Gopher2600's
# go.mod asks for). Output: tools/assistant_eval/probe/vcsprobe unless given.
set -e
here=$(cd "$(dirname "$0")" && pwd)
gopher=$1
output=${2:-$here/vcsprobe}
if [ -z "$gopher" ] || [ ! -f "$gopher/go.mod" ] || ! grep -q "module github.com/jetsetilly/gopher2600" "$gopher/go.mod"; then
  echo "usage: build.sh <Gopher2600 source checkout> [output]" >&2
  exit 2
fi
gopher=$(cd "$gopher" && pwd)
case $output in /*) ;; *) output=$(pwd)/$output ;; esac
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
printf '{"Replace":{"%s/vcsideprobe/main.go":"%s"}}\n' "$gopher" "$here/main.go" > "$work/overlay.json"
cd "$gopher"
go build -overlay "$work/overlay.json" -o "$output" ./vcsideprobe
echo "built $output"
