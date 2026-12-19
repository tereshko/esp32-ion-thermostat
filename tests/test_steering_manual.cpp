// Nursery steering law (D12) — absolute thresholds, build 56.
// The owner sets three absolute temperatures: target 72, heat
// starts at 71.4, stops at 71.8; cool mirrors to 72.6 / 72.2.
// D = 4 is a constant: the unused pair byte parks 4 F away
// from the target.
#include <cmath>

#include "framework.h"
#include "infinitesp_core.h"

using namespace infinitesp_core;

TEST(manual_thresholds_owner_examples) {
  // Owner's numbers, target 72: heat on 71.4 / off 71.8.
  // A full cycle: idle -> heat -> idle -> cool -> idle, with
  // the pair the law writes at each step.
  const float t = 72.0f, on = 71.4f, off = 71.8f;
  int s = kSteerIdle;
  s = steer_next_state(s, 72.0f, t, on, off, 0, 0, 68);
  CHECK_EQ(s, kSteerIdle);
  CHECK(steer_pair(s, t) == std::make_pair(68, 76));
  s = steer_next_state(s, 71.4f, t, on, off, 0, 0, 68);
  CHECK_EQ(s, kSteerHeat);
  CHECK(steer_pair(s, t) == std::make_pair(73, 76));
  s = steer_next_state(s, 71.8f, t, on, off, 0, 0, 68);
  CHECK_EQ(s, kSteerIdle);
  CHECK(steer_pair(s, t) == std::make_pair(68, 76));
  s = steer_next_state(s, 72.6f, t, on, off, 0, 0, 68);
  CHECK_EQ(s, kSteerCool);
  CHECK(steer_pair(s, t) == std::make_pair(68, 71));
  s = steer_next_state(s, 72.2f, t, on, off, 0, 0, 68);
  CHECK_EQ(s, kSteerIdle);
  CHECK(steer_pair(s, t) == std::make_pair(68, 76));
}

TEST(manual_thresholds_adoption_and_unconditional_new_call) {
  const float t = 72.0f, on = 71.4f, off = 71.8f;
  // Blower tail adopts a heat call when the stored byte is
  // above target - 2 (70); at exactly 70 there is no adoption.
  // The sensor sits between the start and stop thresholds, so
  // only adoption can start the call here.
  CHECK_EQ(steer_next_state(kSteerIdle, 71.5f, t, on, off, 0, 800, 71), kSteerHeat);
  CHECK_EQ(steer_next_state(kSteerIdle, 71.5f, t, on, off, 0, 800, 70), kSteerIdle);
  // A colder sensor starts a call on its own, no adoption needed.
  CHECK_EQ(steer_next_state(kSteerIdle, 71.0f, t, on, off, 0, 800, 70), kSteerHeat);
  // Compressor adopts a cool call between the stop and start
  // thresholds (72.2..72.6); without the compressor there is
  // no call there.
  CHECK_EQ(steer_next_state(kSteerIdle, 72.4f, t, on, off, 1, -1, 68), kSteerCool);
  CHECK_EQ(steer_next_state(kSteerIdle, 72.4f, t, on, off, 0, -1, 68), kSteerIdle);
}

TEST(manual_thresholds_cool_mirror_is_independent) {
  const float t = 72.0f, on = 71.4f, off = 71.8f;
  CHECK_EQ(steer_next_state(kSteerIdle, 72.0f, t, on, off, -1, -1, 68), kSteerIdle);
  CHECK_EQ(steer_next_state(kSteerIdle, 72.7f, t, on, off, -1, -1, 68), kSteerCool);
  CHECK_EQ(steer_next_state(kSteerCool, 72.1f, t, on, off, -1, -1, 68), kSteerIdle);
  CHECK(steer_pair(kSteerCool, t) == std::make_pair(68, 71));
}

TEST(manual_thresholds_reject_invalid_triple) {
  CHECK(!steer_thresholds_valid(72, 71.8f, 71.4f));  // inverted
  CHECK(steer_thresholds_valid(72, 71.4f, 71.8f));   // owner's triple
  CHECK(!steer_thresholds_valid(72, 71.8f, 71.8f));  // equal: no hysteresis
  CHECK(!steer_thresholds_valid(72, 71.4f, 72.1f));  // off above target
  CHECK(!steer_thresholds_valid(NAN, 71.4f, 71.8f));
  CHECK(!steer_thresholds_valid(72, 71.4f, INFINITY));
  // An invalid triple freezes the state machine: no transition
  // in either direction, whatever the sensor reads.
  CHECK_EQ(steer_next_state(kSteerIdle, 60, 72, 71.8f, 71.4f, 0, 0, 68), kSteerIdle);
  CHECK_EQ(steer_next_state(kSteerHeat, 90, 72, 71.8f, 71.4f, 0, 0, 68), kSteerHeat);
  CHECK_EQ(steer_next_state(kSteerCool, 60, 72, 71.8f, 71.4f, 0, 0, 68), kSteerCool);
  CHECK(steer_status_text(SteerSensorReason::kInvalidThresholds, 10) == "invalid thresholds");
}

TEST(manual_thresholds_drop_is_four_and_parking_invariant) {
  // D is a constant 4 in build 56: the idle pair is always
  // target-4 / target+4, the call pairs park the other byte
  // 4 away from the target.
  CHECK_EQ(kSteerStopDrop, 4.0f);
  CHECK(steer_pair(kSteerIdle, 72) == std::make_pair(68, 76));
  CHECK(steer_pair(kSteerHeat, 72) == std::make_pair(73, 76));
  CHECK(steer_pair(kSteerCool, 72) == std::make_pair(68, 71));
  for (int t = 54; t <= 85; t++) {
    for (int s : {kSteerIdle, kSteerHeat, kSteerCool}) {
      auto pair = steer_pair(s, (float) t);
      CHECK(comfort_pair_ok(pair.first, pair.second));
    }
    // A heat call below its start threshold never starts from
    // the parked pair alone: the sensor sits between the start
    // and stop thresholds, and the parked (idle) heat byte is
    // target - 4, at or below the target - 2 adoption guard,
    // so adoption cannot fire either.
    auto parked = steer_pair(kSteerIdle, (float) t);
    CHECK_EQ(steer_next_state(kSteerIdle, (float) t - 0.5f, (float) t, (float) t - 0.6f,
                              (float) t - 0.2f, 0, 800, parked.first),
             kSteerIdle);
  }
}

TEST(manual_thresholds_reset_uses_target) {
  // Switch-off reset (build 54 shape): Heat writes heat alone,
  // Cool writes cool alone, anything else writes the pair
  // target / target + 3.
  const auto heat = steer_off_reset(kModeHeat, 72);
  const auto cool = steer_off_reset(kModeCool, 72);
  CHECK(heat.write_heat && !heat.write_cool);
  CHECK_EQ(heat.heat_f, 72);
  CHECK(cool.write_cool && !cool.write_heat);
  CHECK_EQ(cool.cool_f, 72);
  for (int mode : {int(kModeAuto), int(kModeOff), int(kModeFanOnly), -1}) {
    auto both = steer_off_reset(mode, 72);
    CHECK(both.write_heat && both.write_cool);
    CHECK_EQ(both.heat_f, 72);
    CHECK_EQ(both.cool_f, 75);
  }
  // A non-finite target falls back to 72 instead of refusing.
  const auto nan = steer_off_reset(kModeAuto, NAN);
  CHECK(nan.write_heat && nan.write_cool);
  CHECK_EQ(nan.heat_f, 72);
  CHECK_EQ(nan.cool_f, 75);
}

TEST(manual_thresholds_clamp_preserves_the_other_limit) {
  CHECK(steer_pair(kSteerIdle, 98) == std::make_pair(94, 99));
  CHECK(steer_pair(kSteerHeat, 98) == std::make_pair(96, 99));
  CHECK(steer_pair(kSteerCool, 98) == std::make_pair(94, 97));
  CHECK(steer_pair(kSteerIdle, 51) == std::make_pair(50, 55));
  CHECK(steer_pair(kSteerCool, 51) == std::make_pair(50, 53));
  CHECK(steer_pair(kSteerHeat, 51) == std::make_pair(52, 55));
}
