#include "framework.h"
#include "infinitesp_core.h"

using namespace infinitesp_core;

TEST(manual_pair_owner_examples) {
  int s = kSteerIdle;
  for (auto step : {std::pair{72.0f, kSteerIdle}, {70.4f, kSteerHeat}, {70.8f, kSteerIdle}}) {
    s = steer_next_state(s, step.first, 71, 76, 4, 0, 0, 67, 0.6f, 0.2f);
    CHECK_EQ(s, step.second);
    const auto pair = steer_pair(s, 71, 76, 4);
    CHECK_EQ(pair.first, s == kSteerHeat ? 71 : 67);
    CHECK_EQ(pair.second, 80);
  }
  s = kSteerIdle;
  for (auto step : {std::pair{72.0f, kSteerIdle}, {71.3f, kSteerHeat}, {71.7f, kSteerIdle}}) {
    s = steer_next_state(s, step.first, 72, 76, 4, 0, 0, 68);
    CHECK_EQ(s, step.second);
    const auto pair = steer_pair(s, 72, 76, 4);
    CHECK_EQ(pair.first, s == kSteerHeat ? 72 : 68);
    CHECK_EQ(pair.second, 80);
  }
}

TEST(manual_pair_adoption_and_unconditional_new_call) {
  CHECK_EQ(steer_next_state(kSteerIdle, 71.5f, 72, 76, 4, 0, 800, 71), kSteerHeat);
  CHECK_EQ(steer_next_state(kSteerIdle, 71.5f, 72, 76, 4, 0, 800, 68), kSteerIdle);
  CHECK_EQ(steer_next_state(kSteerIdle, 71.0f, 72, 76, 4, 0, 800, 68), kSteerHeat);
  CHECK_EQ(steer_next_state(kSteerIdle, 76.5f, 72, 76, 4, 1, -1, 68), kSteerCool);
  CHECK_EQ(steer_next_state(kSteerIdle, 76.5f, 72, 76, 4, 0, -1, 68), kSteerIdle);
}

TEST(manual_pair_cool_threshold_is_independent) {
  CHECK_EQ(steer_next_state(kSteerIdle, 73, 72, 76, 4, -1, -1, 68), kSteerIdle);
  CHECK_EQ(steer_next_state(kSteerIdle, 76.7f, 72, 76, 4, -1, -1, 68), kSteerCool);
  CHECK_EQ(steer_next_state(kSteerCool, 76.3f, 72, 76, 4, -1, -1, 68), kSteerIdle);
  CHECK(steer_pair(kSteerCool, 72, 76, 4) == std::make_pair(68, 76));
}

TEST(manual_pair_reject_invalid_gap_and_nonfinite) {
  CHECK(!steer_manual_pair_valid(74, 76));
  CHECK(steer_manual_pair_valid(73, 76));
  CHECK(!steer_manual_pair_valid(NAN, 76));
  CHECK(!steer_manual_pair_valid(72, INFINITY));
  CHECK(steer_pair(kSteerIdle, 74, 76, 4) == std::make_pair(-1, -1));
  CHECK_EQ(steer_next_state(kSteerIdle, 60, 74, 76, 4, 0, 0, 68), kSteerIdle);
  CHECK(steer_status_text(SteerSensorReason::kInvalidManualPair, 10) == "write refused: invalid manual pair");
}

TEST(manual_pair_drop_bounds_and_parking_invariant) {
  CHECK(steer_stop_drop_valid(2));
  CHECK(steer_stop_drop_valid(8));
  CHECK(!steer_stop_drop_valid(1.99f));
  CHECK(!steer_stop_drop_valid(8.01f));
  CHECK(!steer_stop_drop_valid(NAN));
  CHECK(steer_pair(kSteerIdle, 72, 76, 1) == std::make_pair(68, 80));
  CHECK(steer_pair(kSteerIdle, 72, 76, 2.5f) == std::make_pair(70, 79));
  CHECK(steer_pair(kSteerIdle, 72, 76, 8) == std::make_pair(64, 84));
  for (int h = 54; h <= 85; h++) {
    for (int c = h + 3; c <= 99; c++) {
      for (int d = 4; d <= 16; d++) {
        auto pair = steer_pair(kSteerIdle, h, c, d * 0.5f);
        CHECK(comfort_pair_ok(pair.first, pair.second));
        CHECK_EQ(steer_next_state(kSteerIdle, h - 0.5f, h, c, d * 0.5f, 0, 800, pair.first), kSteerIdle);
      }
    }
  }
}

TEST(manual_pair_reset_uses_distinct_values) {
  const auto heat = steer_off_reset(kModeHeat, 70, 79);
  const auto cool = steer_off_reset(kModeCool, 70, 79);
  CHECK(heat.write_heat && !heat.write_cool);
  CHECK_EQ(heat.heat_f, 70);
  CHECK(cool.write_cool && !cool.write_heat);
  CHECK_EQ(cool.cool_f, 79);
  for (int mode : {int(kModeAuto), int(kModeOff), int(kModeFanOnly), -1}) {
    auto both = steer_off_reset(mode, 70, 79);
    CHECK(both.write_heat && both.write_cool);
    CHECK_EQ(both.heat_f, 70);
    CHECK_EQ(both.cool_f, 79);
  }
  CHECK(!steer_off_reset(kModeAuto, 74, 76).write_heat);
}

TEST(manual_pair_clamp_preserves_the_other_limit) {
  CHECK(steer_pair(kSteerIdle, 72, 98, 4) == std::make_pair(68, 99));
  CHECK(steer_pair(kSteerIdle, 50, 76, 4) == std::make_pair(50, 80));
  CHECK(steer_pair(kSteerCool, 50, 76, 4) == std::make_pair(50, 76));
}
