#!/usr/bin/env bash
# Build and run the host unit-test suite (TESTING.md).
# Zero dependencies beyond a C++17 compiler: no ESP32, no
# ESPHome, no network. Exit code is the suite's exit code.
set -euo pipefail
cd "$(dirname "$0")"

CXX="${CXX:-g++}"
mkdir -p build
"$CXX" -std=c++17 -O1 -Wall -Wextra \
  -I../firmware/components/infinitesp \
  -I. \
  test_main.cpp \
  test_frame.cpp \
  test_comfort.cpp \
  test_sysctrl.cpp \
  test_steering.cpp \
  test_cache.cpp \
  -o build/run_tests

./build/run_tests
