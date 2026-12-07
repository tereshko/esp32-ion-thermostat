#!/bin/sh
set -eu

here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
cmake -S "$here" -B "$here/build" -DCMAKE_BUILD_TYPE=Release
cmake --build "$here/build" --parallel 2
mkdir -p "$here/out"
"$here/build/panel_host_render" "$here/out"
printf '%s\n' "$here/out/main.png" "$here/out/temperature.png" "$here/out/about.png"
