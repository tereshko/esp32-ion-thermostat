#!/bin/sh
# Build and run the host unit-test suite (TESTING.md).
# Zero dependencies beyond a C++17 compiler: no ESP32, no
# ESPHome, no network. Exit code is the suite's exit code.
# POSIX sh on purpose (no bashisms): the suite must run under
# any shell the checkout happens to be opened with.
set -eu
cd "$(dirname "$0")"

CXX="${CXX:-g++}"
mkdir -p build
"$CXX" -std=c++17 -O1 -Wall -Wextra \
  -I../firmware/components/infinitesp \
  -I. \
  test_main.cpp \
  test_node_rx_memory.cpp \
  test_node_logger_memory.cpp \
  test_node_tx_memory.cpp \
  test_alloc_failure.cpp \
  test_frame.cpp \
  test_comfort.cpp \
  test_sysctrl.cpp \
  test_steering.cpp \
  test_steering_manual.cpp \
  test_steering2.cpp \
  test_deadman_steering.cpp \
  test_deadman_heartbeat.cpp \
  test_write_guards.cpp \
  test_core_fixes.cpp \
  test_core_review_2026_12_17.cpp \
  test_rmw_validation.cpp \
  test_log_ring.cpp \
  test_emulated_bus.cpp \
  test_modes2.cpp \
  test_regression.cpp \
  test_node_version.cpp \
  test_heat_stop.cpp \
  test_bus_jsonl_queue.cpp \
  test_furnace_state.cpp \
  test_cache.cpp \
  test_circulation.cpp \
  test_verify_repeat.cpp \
  test_verify_fixes.cpp \
  test_readback_evidence.cpp \
  test_core_round3.cpp \
  test_queue_ble_telemetry.cpp \
  test_panel_wifi.cpp \
  test_panel_clock.cpp \
  test_panel_units.cpp \
  test_panel_ble.cpp \
  test_panel_scroll.cpp \
  test_panel_touch.cpp \
  test_panel_touch_regressions.cpp \
  test_panel_reference.cpp \
  test_panel_pin.cpp \
  -o build/run_tests

./build/run_tests

# Exercise the actual TCP server with controllable client lifetimes and heap limits.
"$CXX" -std=c++17 -O1 -Wall -Wextra -Iuart_tcp_fakes \
  test_main.cpp test_uart_tcp_server.cpp ../firmware/components/uart_tcp_server/uart_tcp_server.cpp \
  -o build/run_uart_tcp_server
./build/run_uart_tcp_server

"$CXX" -std=c++17 -O1 -Wall -Wextra -Iuart_tcp_fakes \
  test_main.cpp test_s3_tcp_memory.cpp -o build/run_s3_tcp_memory
./build/run_s3_tcp_memory

# Compile the real BLE sensor service against host substitutes for the ESP32 APIs.
"$CXX" -std=c++17 -O1 -Wall -Wextra -Ipanel_ble_fakes \
  test_main.cpp test_panel_ble_service.cpp ../panel-fw/src/ble_sensors.cpp \
  -o build/run_panel_ble_service
./build/run_panel_ble_service

# Exercise the real OTA server with a fake HTTP transport and flash writer.
"$CXX" -std=c++17 -O1 -Wall -Wextra -Ipanel_ota_fakes \
  test_main.cpp test_panel_ota.cpp ../panel-fw/src/panel_update.cpp \
  -o build/run_panel_ota
./build/run_panel_ota

"$CXX" -std=c++17 -O1 -Wall -Wextra -Ipanel_reset_fakes \
  test_main.cpp test_panel_reset.cpp ../panel-fw/src/panel_reset.cpp \
  -o build/run_panel_reset
./build/run_panel_reset

# R6 (upstream #60) config guard: stdlib-only (falls back to stubs when
# the ESPHome package is absent), so it runs here with plain python3.
python3 -m unittest -v test_bus_jsonl_guard

# Optional: use the same cJSON release as the ESP32 SDK.
if [ -n "${CJSON_SOURCE_DIR:-}" ]; then
  "${CC:-cc}" -O1 -c "$CJSON_SOURCE_DIR/cJSON.c" -o build/cJSON.o
  "$CXX" -std=c++17 -O1 -Wall -Wextra -I"$CJSON_SOURCE_DIR" \
    test_main.cpp test_panel_weather.cpp build/cJSON.o -o build/run_panel_weather
  ./build/run_panel_weather
  # test_panel_logic2.cpp also needs cJSON (weather_parse.h) plus
  # the panel headers, so it runs as its own gated binary.
  "$CXX" -std=c++17 -O1 -Wall -Wextra -I../firmware/components/infinitesp \
    -I. -I../panel-fw/src -I"$CJSON_SOURCE_DIR" \
    test_main.cpp test_panel_logic2.cpp build/cJSON.o -o build/run_panel_logic2
  ./build/run_panel_logic2
fi
