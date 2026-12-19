#!/usr/bin/env bash
# Run the R8 host-platform scenario tests (loop()/queue behaviour,
# tests/host/run_host_tests_r8.py). Same build as run.sh; the
# scenario itself is real-time and takes ~6 minutes. Exit code is
# the driver's exit code.
# TMPDIR: gcc/PlatformIO spill temp files into /tmp, which on this
# VM is a small tmpfs shared with other workers — point them at a
# persistent cache dir instead so a full /tmp cannot fail the build.
set -euo pipefail
cd "$(dirname "$0")"
export TMPDIR="${TMPDIR:-$HOME/.cache/esphome-tmp}"
mkdir -p "$TMPDIR"
exec python3 run_host_tests_r8.py "$@"
