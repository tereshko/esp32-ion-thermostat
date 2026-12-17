// Pure-core fixes from the 2026-12-17 line-by-line core review: non-finite
// steering targets, the "BLE not seen yet" status text, and the log-ring
// level gate.
#include <cmath>
#include <cstdint>

#include "framework.h"
#include "infinitesp_core.h"
#include "log_ring.h"

using namespace infinitesp_core;

TEST(CR_steer_pair_nan_target_uses_fallback) {
  const float nan = std::nanf("");
  CHECK(steer_pair(kSteerIdle, nan) == steer_pair(kSteerIdle, kSteerFallbackTargetF));
  CHECK(steer_pair(kSteerHeat, nan) == steer_pair(kSteerHeat, kSteerFallbackTargetF));
  CHECK(steer_pair(kSteerCool, nan) == steer_pair(kSteerCool, kSteerFallbackTargetF));
  CHECK(steer_pair(kSteerIdle, INFINITY) == steer_pair(kSteerIdle, kSteerFallbackTargetF));
}

TEST(CR_steer_pair_nan_never_reaches_max_cooling) {
  // Without the guard lroundf(NaN) landed on 50/53 (maximum cooling).
  auto p = steer_pair(kSteerIdle, std::nanf(""));
  CHECK_EQ(p.first, 68);
  CHECK_EQ(p.second, 76);
}

TEST(CR_steer_off_reset_nan_target_uses_fallback) {
  const float nan = std::nanf("");
  for (int mode : {kModeHeat, kModeCool, kModeAuto}) {
    SteerOffReset a = steer_off_reset(mode, nan);
    SteerOffReset b = steer_off_reset(mode, kSteerFallbackTargetF);
    CHECK_EQ(a.write_heat, b.write_heat);
    CHECK_EQ(a.heat_f, b.heat_f);
    CHECK_EQ(a.write_cool, b.write_cool);
    CHECK_EQ(a.cool_f, b.cool_f);
  }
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
