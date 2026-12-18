// Pure-core fixes from the 2026-12-17 line-by-line core review: non-finite
// steering targets, the "BLE not seen yet" status text, and the log-ring
// level gate.
#include <cmath>
#include <cstdint>

#include "framework.h"
#include "infinitesp_core.h"
#include "log_ring.h"

using namespace infinitesp_core;

TEST(CR_steer_pair_nan_target_refuses_invalid_manual_pair) {
  for (int state : {kSteerIdle, kSteerHeat, kSteerCool}) {
    const auto nan_heat = steer_pair(state, NAN, 76, 4);
    const auto nan_cool = steer_pair(state, 72, NAN, 4);
    CHECK(nan_heat.first < 0 && nan_heat.second < 0);
    CHECK(nan_cool.first < 0 && nan_cool.second < 0);
  }
  CHECK(steer_pair(kSteerIdle, INFINITY, 76, 4).first < 0);
}

TEST(CR_steer_pair_nan_never_reaches_max_cooling) {
  auto p = steer_pair(kSteerIdle, NAN, 76, 4);
  CHECK_EQ(p.first, -1);
  CHECK_EQ(p.second, -1);
}

TEST(CR_steer_off_reset_nan_target_refuses_invalid_active_value) {
  CHECK(!steer_off_reset(kModeHeat, NAN, 76).write_heat);
  CHECK(!steer_off_reset(kModeCool, 72, NAN).write_cool);
  CHECK(!steer_off_reset(kModeAuto, NAN, 76).write_heat);
  CHECK(!steer_off_reset(kModeAuto, 72, NAN).write_cool);
  CHECK(steer_off_reset(kModeHeat, 72, NAN).write_heat);
  CHECK(steer_off_reset(kModeCool, NAN, 76).write_cool);
}

TEST(CR_steer_status_text_no_ble_yet) {
  CHECK(steer_status_text(SteerSensorReason::kStale, INT32_MAX) == "BLE not seen yet");
  CHECK(steer_status_text(SteerSensorReason::kStale, 42) == "BLE stale 42 s");
}

TEST(CR_log_ring_level_gate_drops_debug_chatter) {
  CHECK(log_ring_wants_level(1));   // ERROR
  CHECK(log_ring_wants_level(2));   // WARN
  CHECK(log_ring_wants_level(3));   // INFO
  CHECK(!log_ring_wants_level(0));  // NONE
  CHECK(!log_ring_wants_level(4));  // CONFIG
  CHECK(!log_ring_wants_level(5));  // DEBUG
  CHECK(!log_ring_wants_level(6));  // VERBOSE
  CHECK(!log_ring_wants_level(7));  // VERY_VERBOSE
}
