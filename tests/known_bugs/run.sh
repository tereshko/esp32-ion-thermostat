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
"$CXX" -std=c++17 -O1 -Wall -Wextra \
  -I../../firmware/components/infinitesp \
  -I.. \
  xfail_main.cpp \
  test_node_known_bugs.cpp \
  -o build/run_known_bugs

./build/run_known_bugs
"$PYTHON" -m unittest -v test_tools_known_bugs
