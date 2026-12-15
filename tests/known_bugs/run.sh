#!/bin/sh
# Known-bug suite (docs/FIRMWARE-REVIEW-2026-12-10.md). Not part of
# tests/run.sh or CI on purpose: every test here describes the fixed
# behavior and is EXPECTED to fail until its finding is fixed.
# Exit 0 = every finding still reproduces; non-zero = something
# changed (a fix landed -> promote that test, or the harness broke).
set -eu
cd "$(dirname "$0")"

CXX="${CXX:-g++}"
PYTHON="${PYTHON:-python3}"
mkdir -p build
# The node (C++) known-bugs N1/N6 are fixed and promoted to
# tests/test_core_fixes.cpp; add new XFAIL files here and to this
# compile line when a new open node finding needs one.
"$PYTHON" -m unittest -v test_tools_known_bugs
