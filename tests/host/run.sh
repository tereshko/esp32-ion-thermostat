#!/usr/bin/env bash
# Build (if stale) and run the host-platform scenario tests
# (TESTING.md, stage 2). Needs the ESPHome venv used for the
# node builds and a C++ toolchain for the host build; the
# scenario itself is real-time (production poll cadences) and
# takes ~3-5 minutes. Exit code is the driver's exit code.
set -euo pipefail
cd "$(dirname "$0")"
exec python3 run_host_tests.py "$@"
