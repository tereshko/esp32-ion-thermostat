// Nursery steering law (D12) — table-driven. The pair is a pure
// function of (state, target); the state machine starts a heat
// call at target - 0.7 and stops it at target - 0.3 (cool
// mirrored), and adopts calls the equipment is already running.
// Boundary values are computed with the same float expressions
// the law compares against, so the edges are hit exactly.
#include <cstdint>
#include <utility>

#include "framework.h"
#include "infinitesp_core.h"
#include "steer_pair_fixtures.h"

using namespace infinitesp_core;

// No equipment information: adoption can never fire. The
// stored pair is the CALL pair (75, 79): build 59's
// parked-row rule reads a parked heat byte as "the wall
// stopped the call", so a parked placeholder here would
// force Idle from Heat in every threshold test below.
static int next(int state, float sensor, float target) {
  return fixture_next(state, sensor, target, -1, -1, 75);
}

TEST(steer_start_stop_thresholds) {
  const float t = 73.0f;
  // From idle: heat starts AT target - 0.7, not above it.
  CHECK_EQ(next(kSteerIdle, t - 0.7f, t), kSteerHeat);
  CHECK_EQ(next(kSteerIdle, t - 0.69f, t), kSteerIdle);
  CHECK_EQ(next(kSteerIdle, t - 5.0f, t), kSteerHeat);
  // From idle: cool starts AT target + 0.7, not below it.
  CHECK_EQ(next(kSteerIdle, t + 0.7f, t), kSteerCool);
  CHECK_EQ(next(kSteerIdle, t + 0.69f, t), kSteerIdle);
  CHECK_EQ(next(kSteerIdle, t + 5.0f, t), kSteerCool);
  // Inside the band, idle stays idle.
  CHECK_EQ(next(kSteerIdle, t, t), kSteerIdle);
  CHECK_EQ(next(kSteerIdle, t - 0.3f, t), kSteerIdle);
  CHECK_EQ(next(kSteerIdle, t + 0.3f, t), kSteerIdle);
}

TEST(steer_stop_thresholds) {
  const float t = 73.0f;
  // A heat call stops AT target - 0.3 (the equipment's tail
  // carries the room the rest of the way).
  CHECK_EQ(next(kSteerHeat, t - 0.3f, t), kSteerIdle);
  CHECK_EQ(next(kSteerHeat, t - 0.31f, t), kSteerHeat);
  CHECK_EQ(next(kSteerHeat, t - 5.0f, t), kSteerHeat);
  // A cool call stops AT target + 0.3.
  CHECK_EQ(next(kSteerCool, t + 0.3f, t), kSteerIdle);
  CHECK_EQ(next(kSteerCool, t + 0.31f, t), kSteerCool);
  CHECK_EQ(next(kSteerCool, t + 5.0f, t), kSteerCool);
  // A heat call whose room overshoots into cool territory stops
  // to idle in one tick — it does not jump straight to a cool
  // call (the chain is else-if, in this order).
  CHECK_EQ(next(kSteerHeat, t + 5.0f, t), kSteerIdle);
  CHECK_EQ(next(kSteerCool, t - 5.0f, t), kSteerIdle);
}

TEST(steer_adoption_cool_from_compressor) {
  const float t = 73.0f;
  // Compressor running + sensor on the calling side of the stop
  // threshold: adopt the cool call from idle.
  // BUILD 59 BUG NOTE (owner, 2026-12-19 — direct Heat ->
  // Cool jump, four-agent review): the compressor branch used
  // to adopt from ANY state, so a heat call jumped straight
  // to Cool, skipping the stop and the parked-pair write.
  // The branch now requires Idle, like the blower branch:
  // from Heat the tick stops to Idle first (the sensor is
  // above heat_off), and the cool call starts on the next
  // tick. The old from-Heat case pinned the jump; the owner
  // authorized changing it ("Тест исправить", 2026-12-19).
  CHECK_EQ(fixture_next(kSteerIdle, t + 0.5f, t, 1, -1, 71), kSteerCool);
  CHECK_EQ(fixture_next(kSteerHeat, t + 0.5f, t, 1, -1, 71), kSteerIdle);
  CHECK_EQ(fixture_next(kSteerCool, t + 0.5f, t, 1, -1, 71), kSteerCool);
  // At the stop threshold itself there is nothing to adopt: the
  // call is ending (adoption requires strictly above it), and a
  // just-stopped call cannot re-adopt itself.
  CHECK_EQ(fixture_next(kSteerIdle, t + 0.3f, t, 1, -1, 71), kSteerIdle);
  // Compressor state unknown: no adoption.
  CHECK_EQ(fixture_next(kSteerIdle, t + 0.5f, t, -1, -1, 71), kSteerIdle);
  CHECK_EQ(fixture_next(kSteerIdle, t + 0.5f, t, 0, -1, 71), kSteerIdle);
}

TEST(steer_adoption_heat_from_blower) {
  const float t = 73.0f;
  // BUILD 59 BUG NOTE (owner, 2026-12-19 — false adoption,
  // four-agent review): the blower branch used to adopt a
  // heat call whenever the stored byte was above target - 2
  // (71) and above the parked heat byte — so the RESET pair
  // (72) and any hand edit above 71 adopted, and a blower
  // tail (or circulation) re-ignited the furnace with the
  // sensor in the deadband. The guard now requires the
  // stored byte to be at least the manual heat: the wall
  // must really hold the call pair. The old cases (stored
  // 74 and 72 -> Heat) pinned the buggy guard; the owner
  // authorized changing them ("Тест исправить", 2026-12-19).
  // Blower turning, compressor off, sensor below the stop
  // threshold, stored heat byte the manual heat (75):
  // adopt the heat call.
  CHECK_EQ(fixture_next(kSteerIdle, t - 0.5f, t, 0, 800, 75), kSteerHeat);
  // The reset pair (72) and any hand edit below the manual
  // heat no longer adopt.
  CHECK_EQ(fixture_next(kSteerIdle, t - 0.5f, t, 0, 800, 74), kSteerIdle);
  CHECK_EQ(fixture_next(kSteerIdle, t - 0.5f, t, 0, 800, 72), kSteerIdle);
  // Stored byte AT target - 2: below the adoption boundary,
  // so no adoption. A call the law itself just stopped parks
  // lower still (target - 4, the idle pair), so its blower
  // tail cannot re-adopt it either.
  CHECK_EQ(fixture_next(kSteerIdle, t - 0.5f, t, 0, 800, 71), kSteerIdle);
  // Blower unknown or still: no adoption.
  CHECK_EQ(fixture_next(kSteerIdle, t - 0.5f, t, 0, -1, 74), kSteerIdle);
  CHECK_EQ(fixture_next(kSteerIdle, t - 0.5f, t, 0, 0, 74), kSteerIdle);
  // Compressor running rules the cool side first: with the
  // sensor this cold the compressor branch cannot fire, and a
  // running compressor also blocks heat adoption (comp != 0).
  CHECK_EQ(fixture_next(kSteerIdle, t - 0.5f, t, 1, 800, 74), kSteerIdle);
  // Adoption only happens from idle.
  CHECK_EQ(fixture_next(kSteerCool, t - 0.5f, t, 0, 800, 74), kSteerIdle);
}

TEST(steer_pair_table) {
  std::pair<int, int> p;
  // Build 58: the idle pair is the parked pair (H-4, C+4) =
  // (71, 83) — built from the manual numbers, not the target.
  // The target plays no part in any pair anymore.
  p = fixture_pair(kSteerIdle, 73.0f);
  CHECK_EQ(p.first, 71);
  CHECK_EQ(p.second, 83);
  // Build 57: the call pair is the owner's manual pair
  // (75, 79), not a computed (target+1, target+4) / (target-4,
  // target-1) — the fixture defaults are the owner's numbers.
  p = fixture_pair(kSteerHeat, 73.0f);
  CHECK_EQ(p.first, 75);
  CHECK_EQ(p.second, 79);
  p = fixture_pair(kSteerCool, 73.0f);
  CHECK_EQ(p.first, 75);
  CHECK_EQ(p.second, 79);
}

TEST(steer_pair_manual_rounding) {
  // Build 58: the pair works on lroundf(manual_heat) and
  // lroundf(manual_cool) — halves round away from zero. The
  // target plays no part: the idle pair is (71, 83) at 73.5,
  // 73.4 and 72.5 alike.
  std::pair<int, int> p = fixture_pair(kSteerIdle, 73.5f);
  CHECK_EQ(p.first, 71);
  CHECK_EQ(p.second, 83);
  p = fixture_pair(kSteerIdle, 73.4f);
  CHECK_EQ(p.first, 71);
  CHECK_EQ(p.second, 83);
  p = fixture_pair(kSteerIdle, 72.5f);
  CHECK_EQ(p.first, 71);
  CHECK_EQ(p.second, 83);
  // Half-degree manual numbers round: 75.5 -> 76, 79.5 -> 80.
  p = fixture_pair(kSteerIdle, 72.0f, 75.5f, 79.5f);
  CHECK_EQ(p.first, 72);
  CHECK_EQ(p.second, 84);
  p = fixture_pair(kSteerIdle, 72.0f, 75.4f, 79.4f);
  CHECK_EQ(p.first, 71);
  CHECK_EQ(p.second, 83);
}

TEST(steer_pair_idle_drops_below_corridor) {
  // Owner, 2026-12-17 night: at target 72 the old idle pair
  // (70, 74) did not stop the gas — the wall keeps calling
  // heat while its corridor sensor sits below the heat byte,
  // and the corridor was below 70. The idle pair must park
  // the heat byte below the corridor temperature, so a stop
  // ends the wall's call for sure. Build 58: the parked pair
  // is (H-4, C+4) = (71, 83) with the owner's H=75 — heat 71
  // sits below the corridor 73, so the stop lands.
  std::pair<int, int> p = fixture_pair(kSteerIdle, 72.0f);
  CHECK_EQ(p.first, 71);
  CHECK_EQ(p.second, 83);
}

TEST(steer_pair_edge_clamps) {
  std::pair<int, int> p;
  // Low edge: the parked heat below 50 pins heat = 50, cool
  // = heat + 3. (H-4 with H=40 is 36, so the clamp fires.)
  p = fixture_pair(kSteerIdle, 72.0f, 40.0f, 60.0f);
  CHECK_EQ(p.first, 50);
  CHECK_EQ(p.second, 64);
  // High edge: the parked cool above 99 pins cool = 99, heat
  // = cool - 3. (C+4 with C=99 is 103, so the clamp fires.)
  p = fixture_pair(kSteerIdle, 72.0f, 85.0f, 99.0f);
  CHECK_EQ(p.first, 81);
  CHECK_EQ(p.second, 99);
  // Build 57: a call pair is the owner's manual pair (75, 79)
  // at any target — the target clamps do not touch it.
  p = fixture_pair(kSteerCool, 51.0f);
  CHECK_EQ(p.first, 75);
  CHECK_EQ(p.second, 79);
  p = fixture_pair(kSteerHeat, 51.0f);
  CHECK_EQ(p.first, 75);
  CHECK_EQ(p.second, 79);
  p = fixture_pair(kSteerHeat, 98.0f);
  CHECK_EQ(p.first, 75);
  CHECK_EQ(p.second, 79);
  p = fixture_pair(kSteerCool, 98.0f);
  CHECK_EQ(p.first, 75);
  CHECK_EQ(p.second, 79);
}

TEST(steer_pair_always_respects_deadband) {
  // Whatever the state and target, the pair the law emits must
  // pass the write-core's deadband (cool >= heat + 3) and stay
  // inside the writable 50..99 band the clamps promise.
  const float targets[] = {50.0f, 55.0f, 60.0f, 68.0f, 73.0f, 80.0f, 90.0f, 98.0f, 99.0f};
  const int states[] = {kSteerIdle, kSteerHeat, kSteerCool};
  for (float t : targets) {
    for (int s : states) {
      std::pair<int, int> p = fixture_pair(s, t);
      CHECK(comfort_pair_ok(p.first, p.second));
      CHECK(p.first >= 50);
      CHECK(p.second <= 99);
    }
  }
}

TEST(steer_off_reset_is_mode_aware) {
  // Owner's rule (2026-12-10): the pair gap is an Auto-mode
  // concept. Heat writes heat only, Cool writes cool only,
  // Auto/Off/Fan Only write the pair target / target + 3, and
  // an unknown mode (-1, incl. the caller's stale-mode mapping)
  // falls back to the same pair.
  SteerOffReset r = fixture_reset(kModeHeat, 72.0f);
  CHECK(r.write_heat);
  CHECK_EQ(r.heat_f, 72);
  CHECK(!r.write_cool);
  r = fixture_reset(kModeCool, 72.0f);
  CHECK(!r.write_heat);
  CHECK(r.write_cool);
  CHECK_EQ(r.cool_f, 72);
  const int pair_modes[] = {kModeAuto, kModeOff, kModeFanOnly, -1};
  for (int m : pair_modes) {
    r = fixture_reset(m, 72.0f);
    CHECK(r.write_heat);
    CHECK_EQ(r.heat_f, 72);
    CHECK(r.write_cool);
    CHECK_EQ(r.cool_f, 75);
  }
}

TEST(steer_thresholds_owner_example_72) {
  // Owner's numbers (2026-12-18, build 56): target 72, heat
  // starts at 71.4 and stops at 71.8; cool mirrors to 72.6 / 72.2.
  // Boundaries computed with the same float expressions the law
  // compares against, so the edges are hit exactly.
  const float t = 72.0f;
  const float on = t - 0.6f;   // 71.4, as the law sees it
  const float off = t - 0.2f;  // 71.8
  const float cool_on = t + (t - on);
  const float cool_off = t + (t - off);
  auto next_p = [](int state, float sensor, float target) {
    return fixture_next(state, sensor, target, -1, -1, 75, 0.6f, 0.2f);
  };
  CHECK_EQ(next_p(kSteerIdle, on, t), kSteerHeat);
  CHECK_EQ(next_p(kSteerIdle, on + 0.01f, t), kSteerIdle);
  CHECK_EQ(next_p(kSteerHeat, off, t), kSteerIdle);
  CHECK_EQ(next_p(kSteerHeat, off - 0.01f, t), kSteerHeat);
  CHECK_EQ(next_p(kSteerIdle, cool_on, t), kSteerCool);
  CHECK_EQ(next_p(kSteerIdle, cool_on - 0.01f, t), kSteerIdle);
  CHECK_EQ(next_p(kSteerCool, cool_off, t), kSteerIdle);
  CHECK_EQ(next_p(kSteerCool, cool_off + 0.01f, t), kSteerCool);
}

TEST(steer_thresholds_absolute_73) {
  // Same shape at another target: 73, heat starts at 72.0 and
  // stops at 72.5; cool mirrors to 74.0 / 73.5.
  const float t = 73.0f;
  const float on = t - 1.0f;   // 72.0
  const float off = t - 0.5f;  // 72.5
  const float cool_on = t + (t - on);
  const float cool_off = t + (t - off);
  auto next_p = [](int state, float sensor, float target) {
    return fixture_next(state, sensor, target, -1, -1, 75, 1.0f, 0.5f);
  };
  CHECK_EQ(next_p(kSteerIdle, on, t), kSteerHeat);
  CHECK_EQ(next_p(kSteerIdle, on + 0.01f, t), kSteerIdle);
  CHECK_EQ(next_p(kSteerHeat, off, t), kSteerIdle);
  CHECK_EQ(next_p(kSteerHeat, off - 0.01f, t), kSteerHeat);
  CHECK_EQ(next_p(kSteerIdle, cool_on, t), kSteerCool);
  CHECK_EQ(next_p(kSteerIdle, cool_on - 0.01f, t), kSteerIdle);
  CHECK_EQ(next_p(kSteerCool, cool_off, t), kSteerIdle);
  CHECK_EQ(next_p(kSteerCool, cool_off + 0.01f, t), kSteerCool);
}

TEST(steer_thresholds_valid) {
  CHECK(steer_thresholds_valid(72.0f, 71.4f, 71.8f));   // owner's triple
  CHECK(steer_thresholds_valid(72.0f, 71.4f, 72.0f));   // off == target: allowed
  CHECK(steer_thresholds_valid(72.0f, 50.0f, 72.0f));   // widest in-range triple
  CHECK(steer_thresholds_valid(72.0f, 71.8f, 71.4f) == false);  // inverted
  CHECK(steer_thresholds_valid(72.0f, 71.8f, 71.8f) == false);  // equal: no hysteresis
  CHECK(steer_thresholds_valid(72.0f, 71.4f, 72.1f) == false);  // off above target
  CHECK(steer_thresholds_valid(72.0f, 39.9f, 71.8f) == false);  // on below the band
  CHECK(steer_thresholds_valid(72.0f, 71.4f, 99.1f) == false);  // off above the band
  CHECK(steer_thresholds_valid(39.9f, 38.0f, 39.0f) == false);  // target below the band
  CHECK(steer_thresholds_valid(99.1f, 71.4f, 71.8f) == false);  // target above the band
  CHECK(steer_thresholds_valid(NAN, 71.4f, 71.8f) == false);
  CHECK(steer_thresholds_valid(72.0f, NAN, 71.8f) == false);
  CHECK(steer_thresholds_valid(72.0f, 71.4f, INFINITY) == false);
}

TEST(steer_thresholds_invalid_freezes_state) {
  // An invalid triple never moves the state machine: no
  // transition in either direction, whatever the sensor reads.
  // The yaml rejects bad sets and records kInvalidThresholds;
  // the core is the second layer, so a triple that somehow
  // reaches the law cannot start or stop a call.
  const float t = 72.0f;
  auto next_bad = [t](int state, float sensor) {
    return steer_next_state(state, sensor, t, 71.8f, 71.4f, -1, -1, 71, 79, 75.0f, 79.0f, -1, 0, -1, -1, true);
  };
  CHECK_EQ(next_bad(kSteerIdle, 60.0f), kSteerIdle);
  CHECK_EQ(next_bad(kSteerIdle, 90.0f), kSteerIdle);
  CHECK_EQ(next_bad(kSteerHeat, 90.0f), kSteerHeat);
  CHECK_EQ(next_bad(kSteerCool, 60.0f), kSteerCool);
  // Same for a non-finite triple.
  CHECK_EQ(steer_next_state(kSteerIdle, 60.0f, NAN, 71.4f, 71.8f, -1, -1, 71, 79, 75.0f, 79.0f, -1, 0, -1, -1, true), kSteerIdle);
  CHECK_EQ(steer_next_state(kSteerHeat, 90.0f, 72.0f, 71.4f, INFINITY, -1, -1, 71, 79, 75.0f, 79.0f, -1, 0, -1, -1, true), kSteerHeat);
}

TEST(steer_off_reset_pair_always_respects_deadband) {
  const float targets[] = {50.0f, 60.0f, 68.0f, 72.0f, 80.0f, 90.0f, 98.0f, 99.0f};
  for (float t : targets) {
    SteerOffReset r = fixture_reset(kModeAuto, t);
    CHECK(comfort_pair_ok(r.heat_f, r.cool_f));
    CHECK(r.heat_f >= 50);
    CHECK(r.cool_f <= 99);
    CHECK_EQ(r.cool_f, r.heat_f + 3);
    // Single-side writes land exactly on the target.
    CHECK_EQ(fixture_reset(kModeHeat, t).heat_f, (int) t);
    CHECK_EQ(fixture_reset(kModeCool, t).cool_f, (int) t);
  }
}
