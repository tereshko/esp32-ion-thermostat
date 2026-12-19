// Pure-core fixes from the 2026-12-17 line-by-line core review: non-finite
// steering targets, the "BLE not seen yet" status text, and the log-ring
// level gate.
#include <cmath>
#include <cstdint>

#include "framework.h"
#include "infinitesp_core.h"
#include "log_ring.h"

using namespace infinitesp_core;

TEST(CR_steer_pair_nan_target_refuses) {
  for (int state : {kSteerIdle, kSteerHeat, kSteerCool}) {
    const auto nan_pair = steer_pair(state, NAN, 75.0f, 79.0f);
    CHECK(nan_pair.first < 0 && nan_pair.second < 0);
    const auto inf_pair = steer_pair(state, INFINITY, 75.0f, 79.0f);
    CHECK(inf_pair.first < 0 && inf_pair.second < 0);
  }
  CHECK(steer_pair(kSteerIdle, INFINITY, 75.0f, 79.0f).first < 0);
}

TEST(CR_steer_pair_nan_never_reaches_max_cooling) {
  auto p = steer_pair(kSteerIdle, NAN, 75.0f, 79.0f);
  CHECK_EQ(p.first, -1);
  CHECK_EQ(p.second, -1);
}

TEST(CR_steer_off_reset_nan_target_falls_back_to_72) {
  // Build 54 shape, restored in build 56: a non-finite target
  // falls back to 72 instead of refusing — the reset is a
  // deliberate user action, and 72 is the safe target.
  const auto heat = steer_off_reset(kModeHeat, NAN);
  CHECK(heat.write_heat && !heat.write_cool);
  CHECK_EQ(heat.heat_f, 72);
  const auto cool = steer_off_reset(kModeCool, NAN);
  CHECK(cool.write_cool && !cool.write_heat);
  CHECK_EQ(cool.cool_f, 72);
  const auto both = steer_off_reset(kModeAuto, NAN);
  CHECK(both.write_heat && both.write_cool);
  CHECK_EQ(both.heat_f, 72);
  CHECK_EQ(both.cool_f, 75);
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
