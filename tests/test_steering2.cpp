// Nursery steering law (D12) — deep coverage, part 2.
//
// test_steering.cpp pins the default law, the owner's 72 /
// 71.4 / 71.8 example, the triple-validity predicate and the
// invalid-triple freeze. This file covers what is left:
// off-by-one float edges, the threshold range edges,
// parameterized adoption, switch-off reset at the target
// clamps and for unknown modes, the deadband-exemption
// contract, NaN/inf sensor behavior of the pure core, and
// multi-tick sequences (full cycles, overshoot, rapid target
// changes).
//
// What is NOT here, and why: the stale-sensor guard (> 900 s),
// the unsynced-clock guard (now < 1700000000) and the > 120 s
// stale-mode mapping to -1 live in the thermostat.yaml steering
// lambda, not in the pure core — there is no host-testable
// function for them. The core behavior they guard is pinned
// below (NaN stickiness; fixture_reset(-1) pair fallback).
#include <cmath>
#include <cstdint>
#include <limits>
#include <string>
#include <utility>
#include <vector>

#include "framework.h"
#include "infinitesp_core.h"
#include "steer_pair_fixtures.h"

using namespace infinitesp_core;

// No equipment information: adoption can never fire. The
// stored pair is the CALL pair (75, 79): build 59's
// parked-row rule reads a parked heat byte as "the wall
// stopped the call", so a parked placeholder here would
// force Idle from Heat in every threshold test below.
static int next2(int state, float sensor, float target) {
  return fixture_next(state, sensor, target, -1, -1, 75);
}

// Same, with explicit thresholds.
static int next2p(int state, float sensor, float target, float on_off, float off_off) {
  return fixture_next(state, sensor, target, -1, -1, 75, on_off, off_off);
}

TEST(steer2_start_stop_off_by_one) {
  // test_steering.cpp pins 0.69/0.70 (start) and 0.30/0.31
  // (stop). The step just past each edge in the other
  // direction: 0.71 is already a call, 0.29 is already stopped.
  const float t = 73.0f;
  CHECK_EQ(next2(kSteerIdle, t - 0.71f, t), kSteerHeat);
  CHECK_EQ(next2(kSteerIdle, t + 0.71f, t), kSteerCool);
  CHECK_EQ(next2(kSteerHeat, t - 0.29f, t), kSteerIdle);
  CHECK_EQ(next2(kSteerCool, t + 0.29f, t), kSteerIdle);
  // And the edges themselves, computed the way the law does.
  CHECK_EQ(next2(kSteerIdle, t - 0.7f, t), kSteerHeat);
  CHECK_EQ(next2(kSteerIdle, t + 0.7f, t), kSteerCool);
  CHECK_EQ(next2(kSteerHeat, t - 0.3f, t), kSteerIdle);
  CHECK_EQ(next2(kSteerCool, t + 0.3f, t), kSteerIdle);
}

TEST(steer2_threshold_range_edges) {
  // steer_thresholds_valid at the exact range ends: the
  // triple is valid iff every value is finite and in the
  // 40..99 band and heat_on < heat_off <= target.
  CHECK(steer_thresholds_valid(72.0f, 50.0f, 72.0f));   // widest in-range triple
  CHECK(steer_thresholds_valid(72.0f, 71.9f, 72.0f));   // off == target, smallest gap
  CHECK(steer_thresholds_valid(60.0f, 50.0f, 60.0f));   // low target, off == target
  CHECK(steer_thresholds_valid(80.0f, 50.0f, 80.0f));   // high target, off == target
  CHECK(steer_thresholds_valid(72.0f, 71.9f, 71.9f) == false);  // equal: no hysteresis
  CHECK(steer_thresholds_valid(72.0f, 71.9f, 72.1f) == false);  // off above target
  CHECK(steer_thresholds_valid(72.0f, 39.9f, 71.8f) == false);  // on below the band
  CHECK(steer_thresholds_valid(72.0f, 71.4f, 99.1f) == false);  // off above the band
  CHECK(steer_thresholds_valid(39.9f, 38.0f, 39.0f) == false);  // target below the band
  CHECK(steer_thresholds_valid(99.1f, 71.4f, 71.8f) == false);  // target above the band
  // Non-finite values are never valid.
  const float nan = std::numeric_limits<float>::quiet_NaN();
  const float inf = std::numeric_limits<float>::infinity();
  CHECK(steer_thresholds_valid(nan, 71.4f, 71.8f) == false);
  CHECK(steer_thresholds_valid(72.0f, nan, 71.8f) == false);
  CHECK(steer_thresholds_valid(72.0f, 71.4f, nan) == false);
  CHECK(steer_thresholds_valid(inf, 71.4f, 71.8f) == false);
  CHECK(steer_thresholds_valid(72.0f, inf, 71.8f) == false);
  CHECK(steer_thresholds_valid(72.0f, 71.4f, inf) == false);
  CHECK(steer_thresholds_valid(-inf, 71.4f, 71.8f) == false);
}

TEST(steer2_invalid_triple_freezes_state_everywhere) {
  // The freeze (test_steering.cpp pins it for one triple)
  // holds for every kind of invalid triple and every state:
  // the law returns the input state, it never starts, stops,
  // or adopts.
  const float t = 72.0f;
  const float bad[][3] = {{t, 71.8f, 71.4f},   // inverted
                          {t, 71.8f, 71.8f},   // equal
                          {t, 71.4f, 72.1f},   // off above target
                          {t, 39.9f, 71.8f},   // on below the band
                          {t, 71.4f, 99.1f}};  // off above the band
  for (const auto &b : bad) {
    for (int s : {kSteerIdle, kSteerHeat, kSteerCool}) {
      CHECK_EQ(steer_next_state(s, 60.0f, b[0], b[1], b[2], 1, 800, 74, 79, 75.0f, 79.0f, -1, 0, -1, -1, true), s);
      CHECK_EQ(steer_next_state(s, 90.0f, b[0], b[1], b[2], 1, 800, 74, 79, 75.0f, 79.0f, -1, 0, -1, -1, true), s);
    }
  }
}

TEST(steer2_narrow_hysteresis_law) {
  // Smallest useful hysteresis: on 0.2 / off 0.1. The law must
  // follow the parameters, not the defaults.
  const float t = 73.0f;
  CHECK_EQ(next2p(kSteerIdle, t - 0.2f, t, 0.2f, 0.1f), kSteerHeat);
  CHECK_EQ(next2p(kSteerIdle, t - 0.2f + 0.01f, t, 0.2f, 0.1f), kSteerIdle);
  CHECK_EQ(next2p(kSteerHeat, t - 0.1f, t, 0.2f, 0.1f), kSteerIdle);
  CHECK_EQ(next2p(kSteerHeat, t - 0.1f - 0.01f, t, 0.2f, 0.1f), kSteerHeat);
  CHECK_EQ(next2p(kSteerIdle, t + 0.2f, t, 0.2f, 0.1f), kSteerCool);
  CHECK_EQ(next2p(kSteerIdle, t + 0.2f - 0.01f, t, 0.2f, 0.1f), kSteerIdle);
  CHECK_EQ(next2p(kSteerCool, t + 0.1f, t, 0.2f, 0.1f), kSteerIdle);
  CHECK_EQ(next2p(kSteerCool, t + 0.1f + 0.01f, t, 0.2f, 0.1f), kSteerCool);
  // With these thresholds the default edges are NOT edges: at
  // 0.7 below target the call is long started, and at 0.3 below
  // it a heat call is still running (its stop sits at 0.1).
  CHECK_EQ(next2p(kSteerIdle, t - 0.7f, t, 0.2f, 0.1f), kSteerHeat);
  CHECK_EQ(next2p(kSteerHeat, t - 0.3f, t, 0.2f, 0.1f), kSteerHeat);
}

TEST(steer2_wide_hysteresis_law) {
  // Widest allowed hysteresis: on 1.5 / off 1.0.
  const float t = 72.0f;
  CHECK_EQ(next2p(kSteerIdle, t - 1.5f, t, 1.5f, 1.0f), kSteerHeat);
  CHECK_EQ(next2p(kSteerIdle, t - 1.5f + 0.01f, t, 1.5f, 1.0f), kSteerIdle);
  CHECK_EQ(next2p(kSteerHeat, t - 1.0f, t, 1.5f, 1.0f), kSteerIdle);
  CHECK_EQ(next2p(kSteerHeat, t - 1.0f - 0.01f, t, 1.5f, 1.0f), kSteerHeat);
  CHECK_EQ(next2p(kSteerIdle, t + 1.5f, t, 1.5f, 1.0f), kSteerCool);
  CHECK_EQ(next2p(kSteerIdle, t + 1.5f - 0.01f, t, 1.5f, 1.0f), kSteerIdle);
  CHECK_EQ(next2p(kSteerCool, t + 1.0f, t, 1.5f, 1.0f), kSteerIdle);
  CHECK_EQ(next2p(kSteerCool, t + 1.0f + 0.01f, t, 1.5f, 1.0f), kSteerCool);
  // The default 0.7 edge is inside the idle dead zone for
  // starting (no new call), but it sits ABOVE the wide stop
  // threshold (target - 1.0), so a running heat call stops
  // there instead of riding on.
  CHECK_EQ(next2p(kSteerIdle, t - 0.7f, t, 1.5f, 1.0f), kSteerIdle);
  CHECK_EQ(next2p(kSteerHeat, t - 0.7f, t, 1.5f, 1.0f), kSteerIdle);
}

TEST(steer2_hysteresis_wobble_no_chatter) {
  // With on 0.8 / off 0.2 the sensor can wobble around the stop
  // threshold without re-triggering: once stopped, the room
  // must fall all the way to the start threshold to call again.
  const float t = 72.0f;
  int state = kSteerIdle;
  state = next2p(state, t - 0.8f, t, 0.8f, 0.2f);
  CHECK_EQ(state, kSteerHeat);
  state = next2p(state, t - 0.2f - 0.3f, t, 0.8f, 0.2f);  // 71.5: still calling
  CHECK_EQ(state, kSteerHeat);
  state = next2p(state, t - 0.2f + 0.1f, t, 0.8f, 0.2f);  // 71.9: stopped
  CHECK_EQ(state, kSteerIdle);
  state = next2p(state, t - 0.2f - 0.3f, t, 0.8f, 0.2f);  // 71.5 again: no re-call
  CHECK_EQ(state, kSteerIdle);
  state = next2p(state, t - 0.8f, t, 0.8f, 0.2f);         // 71.2: call again
  CHECK_EQ(state, kSteerHeat);
}

TEST(steer2_full_cycle_walk) {
  // Idle -> heat -> idle -> cool -> idle, one sensor reading
  // per 30 s tick, state carried between ticks.
  const float t = 73.0f;
  int state = kSteerIdle;
  state = next2(state, 73.0f, t);
  CHECK_EQ(state, kSteerIdle);
  state = next2(state, t - 0.7f, t);  // 72.3: heat starts
  CHECK_EQ(state, kSteerHeat);
  state = next2(state, 72.5f, t);     // warming, still calling
  CHECK_EQ(state, kSteerHeat);
  state = next2(state, t - 0.3f, t);  // 72.7: heat stops
  CHECK_EQ(state, kSteerIdle);
  state = next2(state, 73.0f, t);
  CHECK_EQ(state, kSteerIdle);
  state = next2(state, t + 0.7f, t);  // 73.7: cool starts
  CHECK_EQ(state, kSteerCool);
  state = next2(state, 73.5f, t);     // cooling, still calling
  CHECK_EQ(state, kSteerCool);
  state = next2(state, t + 0.3f, t);  // 73.3: cool stops
  CHECK_EQ(state, kSteerIdle);
  state = next2(state, 73.0f, t);
  CHECK_EQ(state, kSteerIdle);
}

TEST(steer2_overshoot_never_jumps_side) {
  // A heat call whose room overshoots far into cool territory
  // stops to idle in one tick and only starts cooling on the
  // NEXT tick; the mirror image for a cool call.
  const float t = 73.0f;
  int state = kSteerHeat;
  state = next2(state, 78.0f, t);
  CHECK_EQ(state, kSteerIdle);
  state = next2(state, 78.0f, t);
  CHECK_EQ(state, kSteerCool);
  state = kSteerCool;
  state = next2(state, 68.0f, t);
  CHECK_EQ(state, kSteerIdle);
  state = next2(state, 68.0f, t);
  CHECK_EQ(state, kSteerHeat);
}

TEST(steer2_rapid_target_changes) {
  // The target moves while a call is running. A call stops
  // only when the sensor crosses the NEW stop threshold; the
  // opposite side starts only on the tick after the stop.
  const float t0 = 72.0f;
  int state = kSteerIdle;
  state = next2(state, 71.0f, t0);  // heat call at target 72
  CHECK_EQ(state, kSteerHeat);
  state = next2(state, 71.0f, 78.0f);  // target jumps up: still heating
  CHECK_EQ(state, kSteerHeat);
  state = next2(state, 77.7f, 78.0f);  // sensor reaches new stop: idle
  CHECK_EQ(state, kSteerIdle);
  state = next2(state, 77.7f, 65.0f);  // target drops below the room: cool
  CHECK_EQ(state, kSteerCool);
  state = next2(state, 77.7f, 72.0f);  // target back up: still cooling
  CHECK_EQ(state, kSteerCool);
  state = next2(state, 72.3f, 72.0f);  // sensor reaches cool stop: idle
  CHECK_EQ(state, kSteerIdle);
  state = next2(state, 71.0f, 72.0f);  // and the heat side starts again
  CHECK_EQ(state, kSteerHeat);
  // Target drop while heating stops the call in one tick, and
  // the cool side picks it up on the next tick.
  state = kSteerHeat;
  state = next2(state, 71.0f, 70.0f);  // 71.0 >= 70 - 0.3: stop
  CHECK_EQ(state, kSteerIdle);
  state = next2(state, 71.0f, 70.0f);  // 71.0 >= 70 + 0.7: cool
  CHECK_EQ(state, kSteerCool);
}

TEST(steer2_pair_target_extremes) {
  std::pair<int, int> p;
  // Absolute low edge: target 50. Build 57: a call pair is
  // the owner's manual pair (75, 79) at any target. Build 58:
  // the idle pair is (H-4, C+4) = (71, 83) at any target too
  // — the target plays no part in any pair anymore.
  p = fixture_pair(kSteerIdle, 50.0f);
  CHECK_EQ(p.first, 71);
  CHECK_EQ(p.second, 83);
  p = fixture_pair(kSteerHeat, 50.0f);
  CHECK_EQ(p.first, 75);
  CHECK_EQ(p.second, 79);
  p = fixture_pair(kSteerCool, 50.0f);
  CHECK_EQ(p.first, 75);
  CHECK_EQ(p.second, 79);
  // Absolute high edge: target 99.
  p = fixture_pair(kSteerIdle, 99.0f);
  CHECK_EQ(p.first, 71);
  CHECK_EQ(p.second, 83);
  p = fixture_pair(kSteerHeat, 99.0f);
  CHECK_EQ(p.first, 75);
  CHECK_EQ(p.second, 79);
  p = fixture_pair(kSteerCool, 99.0f);
  CHECK_EQ(p.first, 75);
  CHECK_EQ(p.second, 79);
  // Mid-range spot check.
  p = fixture_pair(kSteerIdle, 85.0f);
  CHECK_EQ(p.first, 71);
  CHECK_EQ(p.second, 83);
  p = fixture_pair(kSteerHeat, 85.0f);
  CHECK_EQ(p.first, 75);
  CHECK_EQ(p.second, 79);
  p = fixture_pair(kSteerCool, 85.0f);
  CHECK_EQ(p.first, 75);
  CHECK_EQ(p.second, 79);
  // Half-degree targets change nothing for the pair.
  p = fixture_pair(kSteerIdle, 50.5f);
  CHECK_EQ(p.first, 71);
  CHECK_EQ(p.second, 83);
  p = fixture_pair(kSteerIdle, 98.5f);
  CHECK_EQ(p.first, 71);
  CHECK_EQ(p.second, 83);
  // Every integer target in range: the pair always passes the
  // deadband and stays inside 50..99, in every state.
  for (int ti = 50; ti <= 99; ti++) {
    for (int s : {kSteerIdle, kSteerHeat, kSteerCool}) {
      p = fixture_pair(s, (float) ti);
      CHECK(comfort_pair_ok(p.first, p.second));
      CHECK(p.first >= 50);
      CHECK(p.second <= 99);
    }
  }
}

TEST(steer2_law_at_target_extremes) {
  // The thresholds work at the clamped ends of the target range.
  CHECK_EQ(next2(kSteerIdle, 49.3f, 50.0f), kSteerHeat);
  CHECK_EQ(next2(kSteerIdle, 49.7f, 50.0f), kSteerIdle);
  CHECK_EQ(next2(kSteerHeat, 49.7f, 50.0f), kSteerIdle);
  CHECK_EQ(next2(kSteerIdle, 99.7f, 99.0f), kSteerCool);
  CHECK_EQ(next2(kSteerIdle, 99.3f, 99.0f), kSteerIdle);
  CHECK_EQ(next2(kSteerCool, 99.3f, 99.0f), kSteerIdle);
}

TEST(steer2_fractional_target_thresholds_vs_pair) {
  // Thresholds compare against the RAW float target; the pair
  // no longer uses the target at all (build 58: idle is
  // (H-4, C+4) = (71, 83) at 72.5 and at 72.4 alike), while
  // the call pair is the owner's manual pair (75, 79).
  const float t = 72.5f;
  CHECK_EQ(next2(kSteerIdle, t - 0.7f, t), kSteerHeat);
  CHECK_EQ(next2(kSteerIdle, t - 0.7f + 0.01f, t), kSteerIdle);
  std::pair<int, int> p = fixture_pair(kSteerHeat, t);
  CHECK_EQ(p.first, 75);
  CHECK_EQ(p.second, 79);
  p = fixture_pair(kSteerIdle, t);
  CHECK_EQ(p.first, 71);
  CHECK_EQ(p.second, 83);
  // At 72.4 the start is at 71.7; the idle pair is the same.
  const float t2 = 72.4f;
  CHECK_EQ(next2(kSteerIdle, t2 - 0.7f, t2), kSteerHeat);
  p = fixture_pair(kSteerHeat, t2);
  CHECK_EQ(p.first, 75);
  CHECK_EQ(p.second, 79);
  p = fixture_pair(kSteerIdle, t2);
  CHECK_EQ(p.first, 71);
  CHECK_EQ(p.second, 83);
}

TEST(steer2_adoption_parameterized_thresholds) {
  // Adoption uses the OFF offset, not the on offset: with
  // on 0.8 / off 0.2 a compressor adopts a cool call just above
  // target + 0.2, and a blower adopts a heat call just below
  // target - 0.2.
  const float t = 72.0f;
  auto np = [](int state, float sensor, float target, int comp, int rpm, int stored) {
    return fixture_next(state, sensor, target, comp, rpm, stored, 0.8f, 0.2f);
  };
  CHECK_EQ(np(kSteerIdle, t + 0.2f, t, 1, -1, 71), kSteerIdle);  // at the stop line: no adopt
  CHECK_EQ(np(kSteerIdle, t + 0.2f + 0.01f, t, 1, -1, 71), kSteerCool);
  // BUILD 59: the compressor branch requires Idle — from
  // Heat the tick stops to Idle first, it does not jump
  // straight to Cool (see steer_adoption_cool_from_compressor).
  CHECK_EQ(np(kSteerHeat, t + 0.2f + 0.01f, t, 1, -1, 71), kSteerIdle);
  CHECK_EQ(np(kSteerIdle, t - 0.2f, t, 0, 800, 74), kSteerIdle);  // at the stop line: no adopt
  // BUILD 59: the blower guard now requires the stored byte
  // to be at least the manual heat (75) — 74 no longer
  // adopts (see steer_adoption_heat_from_blower).
  CHECK_EQ(np(kSteerIdle, t - 0.2f - 0.01f, t, 0, 800, 74), kSteerIdle);
  CHECK_EQ(np(kSteerIdle, t - 0.2f - 0.01f, t, 0, 800, 75), kSteerHeat);
  // The stored-byte adoption guard is the manual heat: at
  // target 72.5 the wall must hold 75 (the manual heat) to
  // adopt — 72 and 71 do not, and the parked byte itself
  // never re-adopts a stop.
  CHECK_EQ(np(kSteerIdle, 72.0f, 72.5f, 0, 800, 75), kSteerHeat);
  CHECK_EQ(np(kSteerIdle, 72.0f, 72.5f, 0, 800, 72), kSteerIdle);
  CHECK_EQ(np(kSteerIdle, 72.0f, 72.5f, 0, 800, 71), kSteerIdle);
}

TEST(steer2_adoption_unknown_and_garbage_inputs) {
  const float t = 73.0f;
  // Heat adoption needs compressor EXACTLY 0: unknown (-1)
  // with a turning blower adopts nothing.
  CHECK_EQ(fixture_next(kSteerIdle, t - 0.5f, t, -1, 800, 74), kSteerIdle);
  // A negative rpm other than -1 is still "not turning".
  CHECK_EQ(fixture_next(kSteerIdle, t - 0.5f, t, 0, -2, 74), kSteerIdle);
  // A negative stored byte (row not cached) is below any park.
  CHECK_EQ(fixture_next(kSteerIdle, t - 0.5f, t, 0, 800, -1), kSteerIdle);
  // Compressor running but the sensor on the cold side: the
  // cool branch cannot fire, and comp != 0 blocks heat too.
  CHECK_EQ(fixture_next(kSteerIdle, t - 0.5f, t, 1, 800, 74), kSteerIdle);
  // An out-of-range compressor value adopts neither side.
  CHECK_EQ(fixture_next(kSteerIdle, t + 0.5f, t, 2, -1, 71), kSteerIdle);
  CHECK_EQ(fixture_next(kSteerIdle, t - 0.5f, t, 2, 800, 74), kSteerIdle);
  // Adoption is idle-only: from heat, a turning blower with a
  // high stored byte leaves the heat call running (it is below
  // its stop threshold), it does not re-adopt it.
  CHECK_EQ(fixture_next(kSteerHeat, t - 0.5f, t, 0, 800, 74), kSteerHeat);
}

TEST(steer2_nan_and_inf_sensor_core_behavior) {
  // The pure core has no sensor-validity guard: the yaml
  // steering tick rejects NaN / stale / unsynced-clock readings
  // BEFORE calling the law (thermostat.yaml, sensor validity
  // step). Pinned here so a future core change cannot silently
  // alter what happens if a NaN ever reaches the law: every
  // comparison with NaN is false, so the state is sticky — a
  // call in progress never stops, idle never starts one.
  const float t = 73.0f;
  const float nan = std::numeric_limits<float>::quiet_NaN();
  CHECK_EQ(next2(kSteerIdle, nan, t), kSteerIdle);
  CHECK_EQ(next2(kSteerHeat, nan, t), kSteerHeat);
  CHECK_EQ(next2(kSteerCool, nan, t), kSteerCool);
  CHECK_EQ(fixture_next(kSteerIdle, nan, t, 1, 800, 74), kSteerIdle);
  CHECK_EQ(fixture_next(kSteerHeat, nan, t, 1, 800, 74), kSteerHeat);
  // Infinities behave like readings far past the thresholds.
  const float inf = std::numeric_limits<float>::infinity();
  CHECK_EQ(next2(kSteerIdle, inf, t), kSteerCool);
  CHECK_EQ(next2(kSteerIdle, -inf, t), kSteerHeat);
  CHECK_EQ(next2(kSteerHeat, inf, t), kSteerIdle);
  CHECK_EQ(next2(kSteerCool, -inf, t), kSteerIdle);
}

TEST(steer2_off_reset_unknown_modes) {
  // Anything that is not Heat or Cool falls back to the pair —
  // including mode values the 4605 encoding never produces
  // (the caller maps a > 120 s stale polled mode to -1, and
  // the wall can in principle report a value outside 0..4).
  const int modes[] = {-1, -2, -120, 5, 6, 99, 255};
  for (int m : modes) {
    SteerOffReset r = fixture_reset(m, 72.0f);
    CHECK(r.write_heat);
    CHECK_EQ(r.heat_f, 72);
    CHECK(r.write_cool);
    CHECK_EQ(r.cool_f, 75);
  }
}

TEST(steer2_off_reset_target_clamps) {
  // Targets outside 50..99 clamp before the reset is built;
  // the pair clamp then keeps cool <= 99 by pulling heat down.
  SteerOffReset r;
  r = fixture_reset(kModeAuto, 49.0f);
  CHECK_EQ(r.heat_f, 50);
  CHECK_EQ(r.cool_f, 53);
  r = fixture_reset(kModeAuto, 0.0f);
  CHECK_EQ(r.heat_f, 50);
  CHECK_EQ(r.cool_f, 53);
  r = fixture_reset(kModeAuto, -5.0f);
  CHECK_EQ(r.heat_f, 50);
  CHECK_EQ(r.cool_f, 53);
  r = fixture_reset(kModeAuto, 100.0f);
  CHECK_EQ(r.heat_f, 96);
  CHECK_EQ(r.cool_f, 99);
  r = fixture_reset(kModeAuto, 120.0f);
  CHECK_EQ(r.heat_f, 96);
  CHECK_EQ(r.cool_f, 99);
  r = fixture_reset(kModeAuto, 98.0f);
  CHECK_EQ(r.heat_f, 96);
  CHECK_EQ(r.cool_f, 99);
  r = fixture_reset(kModeAuto, 97.0f);
  CHECK_EQ(r.heat_f, 96);
  CHECK_EQ(r.cool_f, 99);
  r = fixture_reset(kModeAuto, 96.0f);
  CHECK_EQ(r.heat_f, 96);
  CHECK_EQ(r.cool_f, 99);
  r = fixture_reset(kModeAuto, 95.0f);
  CHECK_EQ(r.heat_f, 95);
  CHECK_EQ(r.cool_f, 98);
  // Single-side writes clamp the same way, and never touch the
  // other byte.
  r = fixture_reset(kModeHeat, 100.0f);
  CHECK(r.write_heat);
  CHECK_EQ(r.heat_f, 99);
  CHECK(!r.write_cool);
  CHECK_EQ(r.cool_f, -1);
  r = fixture_reset(kModeCool, 49.0f);
  CHECK(!r.write_heat);
  CHECK_EQ(r.heat_f, -1);
  CHECK(r.write_cool);
  CHECK_EQ(r.cool_f, 50);
  // Fractional targets round (lroundf, halves away from zero).
  r = fixture_reset(kModeAuto, 72.4f);
  CHECK_EQ(r.heat_f, 72);
  CHECK_EQ(r.cool_f, 75);
  r = fixture_reset(kModeAuto, 72.5f);
  CHECK_EQ(r.heat_f, 73);
  CHECK_EQ(r.cool_f, 76);
  r = fixture_reset(kModeHeat, 72.5f);
  CHECK_EQ(r.heat_f, 73);
  r = fixture_reset(kModeCool, 72.5f);
  CHECK_EQ(r.cool_f, 73);
}

TEST(steer2_off_reset_pair_all_targets) {
  // Every integer target in range, every pair mode: the reset
  // pair always passes the deadband with exactly a 3 F gap and
  // stays inside 50..99.
  const int modes[] = {kModeAuto, kModeOff, kModeFanOnly, -1, 5};
  for (int ti = 50; ti <= 99; ti++) {
    for (int m : modes) {
      SteerOffReset r = fixture_reset(m, (float) ti);
      CHECK(r.write_heat);
      CHECK(r.write_cool);
      CHECK(comfort_pair_ok(r.heat_f, r.cool_f));
      CHECK_EQ(r.cool_f, r.heat_f + 3);
      CHECK(r.heat_f >= 50);
      CHECK(r.cool_f <= 99);
    }
  }
}

TEST(steer2_off_reset_single_side_needs_deadband_exemption) {
  // The Heat/Cool reset writes ONE byte; the byte it does not
  // touch may legitimately sit inside the 3 F gap — so the
  // resulting pair FAILS comfort_pair_ok. That is exactly why
  // the yaml reset passes deadband_exempt=true on the
  // single-side writes: the pair guard must not be applied to
  // a write the reset deliberately leaves one-sided.
  std::vector<uint8_t> row(35, 0);
  row[28] = 70;  // manual heat standing
  row[29] = 73;  // manual cool standing
  SteerOffReset r = fixture_reset(kModeHeat, 72.0f);
  CHECK(r.write_heat);
  CHECK(!r.write_cool);
  ComfortApplyResult applied = comfort_apply(row, kActivityManual, r.heat_f, -1, -1);
  CHECK(applied.changed);
  CHECK_EQ(comfort_heat_f(row, kActivityManual), 72);
  CHECK_EQ(comfort_cool_f(row, kActivityManual), 73);
  CHECK(comfort_pair_ok(comfort_heat_f(row, kActivityManual),
                        comfort_cool_f(row, kActivityManual)) == false);
  // Mirror image on the cool side.
  row[28] = 71;
  row[29] = 75;
  r = fixture_reset(kModeCool, 72.0f);
  CHECK(!r.write_heat);
  CHECK(r.write_cool);
  applied = comfort_apply(row, kActivityManual, -1, r.cool_f, -1);
  CHECK(applied.changed);
  CHECK_EQ(comfort_heat_f(row, kActivityManual), 71);
  CHECK_EQ(comfort_cool_f(row, kActivityManual), 72);
  CHECK(comfort_pair_ok(comfort_heat_f(row, kActivityManual),
                        comfort_cool_f(row, kActivityManual)) == false);
  // The pair-mode reset on the same standing row lands a legal
  // pair, so it needs no exemption.
  row[28] = 70;
  row[29] = 73;
  r = fixture_reset(kModeAuto, 72.0f);
  applied = comfort_apply(row, kActivityManual, r.heat_f, r.cool_f, -1);
  CHECK(applied.changed);
  CHECK(comfort_pair_ok(comfort_heat_f(row, kActivityManual),
                        comfort_cool_f(row, kActivityManual)));
}

// B7 (owner, 2026-12-15): BLE plausibility bounds -10..50 C.
// A reading outside the range is DISCARDED — the steering law
// stays silent exactly as if there were no temperature at all
// (same as stale/NaN input). The gate lives in the pure core
// (steer_sensor_reason), applied by the thermostat.yaml steering
// lambda before steer_next_state is ever called; the lambda
// records the reason in the steer_sensor_reason global for the
// R1 steering-status text sensor. The 900 s staleness gate and
// the unsynced-clock guard are unchanged (pinned below).

// Fresh reading, synced clock: only plausibility can fail.
static SteerSensorReason reason_b7(float t_c) {
  return steer_sensor_reason(t_c, 0, 1750000000);
}

TEST(steer_b7_bounds_accepted) {
  // Inclusive bounds: -10 and 50 are accepted.
  CHECK(steer_sensor_plausible_c(-10.0f));
  CHECK(steer_sensor_plausible_c(50.0f));
  CHECK(steer_sensor_plausible_c(22.5f));
  CHECK(steer_sensor_plausible_c(0.0f));
  CHECK_EQ(reason_b7(-10.0f), SteerSensorReason::kOk);
  CHECK_EQ(reason_b7(50.0f), SteerSensorReason::kOk);
  CHECK_EQ(reason_b7(22.5f), SteerSensorReason::kOk);
}

TEST(steer_b7_bounds_rejected) {
  // Just outside the bounds, and the B7 report's examples.
  CHECK(!steer_sensor_plausible_c(-10.1f));
  CHECK(!steer_sensor_plausible_c(50.1f));
  CHECK(!steer_sensor_plausible_c(-15.0f));
  CHECK(!steer_sensor_plausible_c(-40.0f));
  CHECK(!steer_sensor_plausible_c(55.0f));
  CHECK_EQ(reason_b7(-10.1f), SteerSensorReason::kOutOfRange);
  CHECK_EQ(reason_b7(50.1f), SteerSensorReason::kOutOfRange);
  CHECK_EQ(reason_b7(-15.0f), SteerSensorReason::kOutOfRange);
  CHECK_EQ(reason_b7(-40.0f), SteerSensorReason::kOutOfRange);
  CHECK_EQ(reason_b7(55.0f), SteerSensorReason::kOutOfRange);
  // Why the gate exists: without it the law would act on the
  // garbage — a -40 C reading is -40 F, far below any target,
  // so the ungated law calls heat. The gate keeps the lambda
  // from ever handing it to the law.
  CHECK_EQ(next2(kSteerIdle, -40.0f, 72.0f), kSteerHeat);
}

TEST(steer_b7_nonfinite_inputs) {
  const float nan = std::numeric_limits<float>::quiet_NaN();
  const float inf = std::numeric_limits<float>::infinity();
  CHECK(!steer_sensor_plausible_c(nan));
  CHECK(!steer_sensor_plausible_c(inf));
  CHECK(!steer_sensor_plausible_c(-inf));
  // NaN is its own reason, not out-of-range: the log line and
  // the status sensor tell the two faults apart.
  CHECK_EQ(reason_b7(nan), SteerSensorReason::kNan);
  CHECK_EQ(reason_b7(inf), SteerSensorReason::kOutOfRange);
  CHECK_EQ(reason_b7(-inf), SteerSensorReason::kOutOfRange);
}

TEST(steer_b7_stale_and_clock_gates_unchanged) {
  // The 900 s gate is untouched: 900 s old is fresh, 901 s is stale.
  CHECK_EQ(steer_sensor_reason(22.5f, 900, 1750000000), SteerSensorReason::kOk);
  CHECK_EQ(steer_sensor_reason(22.5f, 901, 1750000000), SteerSensorReason::kStale);
  // The unsynced-clock guard is untouched: the epoch boundary
  // itself is already synced.
  CHECK_EQ(steer_sensor_reason(22.5f, 0, 1699999999), SteerSensorReason::kClockUnsynced);
  CHECK_EQ(steer_sensor_reason(22.5f, 0, 1700000000), SteerSensorReason::kOk);
  // Precedence when several faults apply: NaN > clock > stale >
  // out of range. A stale garbage reading reports stale, not
  // out of range; a NaN stale reading reports NaN.
  CHECK_EQ(steer_sensor_reason(-40.0f, 901, 1750000000), SteerSensorReason::kStale);
  const float nan = std::numeric_limits<float>::quiet_NaN();
  CHECK_EQ(steer_sensor_reason(nan, 901, 1750000000), SteerSensorReason::kNan);
  CHECK_EQ(steer_sensor_reason(-40.0f, 0, 1699999999), SteerSensorReason::kClockUnsynced);
}

TEST(steer_b7_reason_names) {
  // Names for the log line and the R1 steering-status text
  // sensor; every reason has a distinct name, and the B7
  // discard reads "BLE out of range".
  CHECK(std::string(steer_sensor_reason_name(SteerSensorReason::kOk)) == "ok");
  CHECK(std::string(steer_sensor_reason_name(SteerSensorReason::kOff)) == "off");
  CHECK(std::string(steer_sensor_reason_name(SteerSensorReason::kNan)) == "BLE NaN");
  CHECK(std::string(steer_sensor_reason_name(SteerSensorReason::kClockUnsynced)) ==
        "clock unsynced");
  CHECK(std::string(steer_sensor_reason_name(SteerSensorReason::kStale)) == "BLE stale");
  CHECK(std::string(steer_sensor_reason_name(SteerSensorReason::kOutOfRange)) ==
        "BLE out of range");
}

TEST(steer_r1_reason_values_stable) {
  // R1 extends the enum (B7's 0-5) with the two silences B7 does
  // not cover. The YAML global steer_sensor_reason stores the raw
  // int, so the old values must never move: a renumber would
  // silently reinterpret a stale reason. Build 56 retires 8
  // (the manual-pair law is gone) and adds 9; pin 0-7 and 9.
  CHECK_EQ((int) SteerSensorReason::kOk, 0);
  CHECK_EQ((int) SteerSensorReason::kOff, 1);
  CHECK_EQ((int) SteerSensorReason::kNan, 2);
  CHECK_EQ((int) SteerSensorReason::kClockUnsynced, 3);
  CHECK_EQ((int) SteerSensorReason::kStale, 4);
  CHECK_EQ((int) SteerSensorReason::kOutOfRange, 5);
  CHECK_EQ((int) SteerSensorReason::kRowCacheStale, 6);
  CHECK_EQ((int) SteerSensorReason::kWriteRefused, 7);
  CHECK_EQ((int) SteerSensorReason::kInvalidThresholds, 9);
}

TEST(steer_r1_reason_names_new) {
  // The two new reasons have distinct log names; the B7 names
  // are pinned by steer_b7_reason_names above and unchanged.
  CHECK(std::string(steer_sensor_reason_name(SteerSensorReason::kRowCacheStale)) ==
        "row cache stale");
  CHECK(std::string(steer_sensor_reason_name(SteerSensorReason::kWriteRefused)) ==
        "write refused");
  CHECK(std::string(steer_sensor_reason_name(SteerSensorReason::kInvalidThresholds)) ==
        "invalid thresholds");
}

TEST(steer_r1_status_text) {
  // The steering-status text sensor shows the reason as text
  // (R1): the same names as steer_sensor_reason_name(), except
  // a stale BLE reading carries its age — the C1 diagnosis
  // ("silent for minutes or for hours?") is answered by the
  // entity itself — and NaN shows as plain "NaN".
  CHECK(steer_status_text(SteerSensorReason::kOk, 0) == "ok");
  CHECK(steer_status_text(SteerSensorReason::kOff, 0) == "off");
  CHECK(steer_status_text(SteerSensorReason::kNan, 0) == "NaN");
  CHECK(steer_status_text(SteerSensorReason::kClockUnsynced, 0) == "clock unsynced");
  CHECK(steer_status_text(SteerSensorReason::kStale, 912) == "BLE stale 912 s");
  CHECK(steer_status_text(SteerSensorReason::kStale, 0) == "BLE stale 0 s");
  CHECK(steer_status_text(SteerSensorReason::kOutOfRange, 0) == "BLE out of range");
  CHECK(steer_status_text(SteerSensorReason::kRowCacheStale, 0) == "row cache stale");
  CHECK(steer_status_text(SteerSensorReason::kWriteRefused, 0) == "write refused");
  CHECK(steer_status_text(SteerSensorReason::kInvalidThresholds, 0) == "invalid thresholds");
  // The age is only ever shown for a stale reading: a refused
  // write on a 500 s-old sensor reading still says exactly
  // "write refused", never "write refused 500 s".
  CHECK(steer_status_text(SteerSensorReason::kWriteRefused, 500) == "write refused");
  CHECK(steer_status_text(SteerSensorReason::kOk, 500) == "ok");
}
