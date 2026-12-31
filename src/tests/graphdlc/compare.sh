#!/usr/bin/env bash
# compare.sh <map.cells> <ticks> [step]: graphdlc against the real game (Linux harness), tick by tick.
# Prints "same" or the first tick where they differ. step: ticks graphdlc runs between checks (1).
# Map files: tests/map_cells.py. Big maps need several GB of memory: run them one at a time.
set -eu
here=$(cd "$(dirname "$0")" && pwd); src=$(cd "$here/../.." && pwd); map=$(realpath "$1")
LA=${LA:-$HOME/la-harness/la}
make -s -C "$src" build/linux/harness.so
(cd "$here" && cargo build -q --release --offline 2>/dev/null)
w=$(mktemp -d); trap 'rm -rf "$w"' EXIT; mkdir "$w/mods"; mkfifo "$w/pipe"
AM_SIGDUMP="$w/pipe" AM_MAPBENCH=1 AM_EXTRA=1 AM_MAP="$map" AM_TRACE="$2" AM_MODS="$w" \
    LD_LIBRARY_PATH="$(dirname "$LA")" LD_PRELOAD="$src/build/linux/harness.so" timeout "${T:-130}" "$LA" >/dev/null 2>&1 &
echo "$(basename "$map"): $(timeout "${T:-130}" "$here/target/release/graphdlc-cmp" "$map" "$w/pipe" "${3:-1}")"
wait
