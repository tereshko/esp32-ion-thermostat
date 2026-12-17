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

using namespace infinitesp_core;

// No equipment information: adoption can never fire.
static int next(int state, float sensor, float target) {
  return steer_next_state(state, sensor, target, -1, -1, 71);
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
  // threshold: adopt the cool call from any state.
  CHECK_EQ(steer_next_state(kSteerIdle, t + 0.5f, t, 1, -1, 71), kSteerCool);
  CHECK_EQ(steer_next_state(kSteerHeat, t + 0.5f, t, 1, -1, 71), kSteerCool);
  CHECK_EQ(steer_next_state(kSteerCool, t + 0.5f, t, 1, -1, 71), kSteerCool);
  // At the stop threshold itself there is nothing to adopt: the
  // call is ending (adoption requires strictly above it), and a
  // just-stopped call cannot re-adopt itself.
  CHECK_EQ(steer_next_state(kSteerIdle, t + 0.3f, t, 1, -1, 71), kSteerIdle);
  // Compressor state unknown: no adoption.
  CHECK_EQ(steer_next_state(kSteerIdle, t + 0.5f, t, -1, -1, 71), kSteerIdle);
  CHECK_EQ(steer_next_state(kSteerIdle, t + 0.5f, t, 0, -1, 71), kSteerIdle);
}

TEST(steer_adoption_heat_from_blower) {
  const float t = 73.0f;
  // Blower turning, compressor off, sensor below the stop
  // threshold, stored heat byte above target - 2 (71):
  // adopt the heat call.
  CHECK_EQ(steer_next_state(kSteerIdle, t - 0.5f, t, 0, 800, 74), kSteerHeat);
  CHECK_EQ(steer_next_state(kSteerIdle, t - 0.5f, t, 0, 800, 72), kSteerHeat);
  // Stored byte AT target - 2: below the adoption boundary,
  // so no adoption. A call the law itself just stopped parks
  // lower still (target - 4, the idle pair), so its blower
  // tail cannot re-adopt it either.
  CHECK_EQ(steer_next_state(kSteerIdle, t - 0.5f, t, 0, 800, 71), kSteerIdle);
  // Blower unknown or still: no adoption.
  CHECK_EQ(steer_next_state(kSteerIdle, t - 0.5f, t, 0, -1, 74), kSteerIdle);
  CHECK_EQ(steer_next_state(kSteerIdle, t - 0.5f, t, 0, 0, 74), kSteerIdle);
  // Compressor running rules the cool side first: with the
  // sensor this cold the compressor branch cannot fire, and a
  // running compressor also blocks heat adoption (comp != 0).
  CHECK_EQ(steer_next_state(kSteerIdle, t - 0.5f, t, 1, 800, 74), kSteerIdle);
  // Adoption only happens from idle.
  CHECK_EQ(steer_next_state(kSteerCool, t - 0.5f, t, 0, 800, 74), kSteerIdle);
}

TEST(steer_pair_table) {
  std::pair<int, int> p;
  p = steer_pair(kSteerIdle, 73.0f);
  CHECK_EQ(p.first, 69);
  CHECK_EQ(p.second, 77);
  p = steer_pair(kSteerHeat, 73.0f);
  CHECK_EQ(p.first, 74);
  CHECK_EQ(p.second, 77);
  p = steer_pair(kSteerCool, 73.0f);
  CHECK_EQ(p.first, 69);
  CHECK_EQ(p.second, 72);
}

TEST(steer_pair_target_rounding) {
  // The pair works on lroundf(target): halves round away from 0.
  std::pair<int, int> p = steer_pair(kSteerIdle, 73.5f);
  CHECK_EQ(p.first, 70);
  CHECK_EQ(p.second, 78);
  p = steer_pair(kSteerIdle, 73.4f);
  CHECK_EQ(p.first, 69);
  CHECK_EQ(p.second, 77);
  p = steer_pair(kSteerIdle, 72.5f);
  CHECK_EQ(p.first, 69);
  CHECK_EQ(p.second, 77);
}

TEST(steer_pair_idle_drops_below_corridor) {
  // Owner, 2026-12-17 night: at target 72 the old idle pair
  // (70, 74) did not stop the gas — the wall keeps calling
  // heat while its corridor sensor sits below the heat byte,
  // and the corridor was below 70. The idle pair must park
  // the heat byte below the corridor temperature, so a stop
  // ends the wall's call for sure: target - 4 / target + 4.
  std::pair<int, int> p = steer_pair(kSteerIdle, 72.0f);
  CHECK_EQ(p.first, 68);
  CHECK_EQ(p.second, 76);
}

TEST(steer_pair_edge_clamps) {
  std::pair<int, int> p;
  // Low edge: heat below 50 pins heat = 50, cool = heat + 3.
  p = steer_pair(kSteerIdle, 51.0f);
  CHECK_EQ(p.first, 50);
  CHECK_EQ(p.second, 53);
  p = steer_pair(kSteerCool, 51.0f);
  CHECK_EQ(p.first, 50);
  CHECK_EQ(p.second, 53);
  p = steer_pair(kSteerHeat, 51.0f);
  CHECK_EQ(p.first, 52);
  CHECK_EQ(p.second, 55);
  // High edge: cool above 99 pins cool = 99, heat = cool - 3.
  p = steer_pair(kSteerIdle, 98.0f);
  CHECK_EQ(p.first, 96);
  CHECK_EQ(p.second, 99);
  p = steer_pair(kSteerHeat, 98.0f);
  CHECK_EQ(p.first, 96);
  CHECK_EQ(p.second, 99);
  p = steer_pair(kSteerCool, 98.0f);
  CHECK_EQ(p.first, 94);
  CHECK_EQ(p.second, 97);
}

TEST(steer_pair_always_respects_deadband) {
  // Whatever the state and target, the pair the law emits must
  // pass the write-core's deadband (cool >= heat + 3) and stay
  // inside the writable 50..99 band the clamps promise.
  const float targets[] = {50.0f, 55.0f, 60.0f, 68.0f, 73.0f, 80.0f, 90.0f, 98.0f, 99.0f};
  const int states[] = {kSteerIdle, kSteerHeat, kSteerCool};
  for (float t : targets) {
    for (int s : states) {
      std::pair<int, int> p = steer_pair(s, t);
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
  SteerOffReset r = steer_off_reset(kModeHeat, 72.0f);
  CHECK(r.write_heat);
  CHECK_EQ(r.heat_f, 72);
  CHECK(!r.write_cool);
  r = steer_off_reset(kModeCool, 72.0f);
  CHECK(!r.write_heat);
  CHECK(r.write_cool);
  CHECK_EQ(r.cool_f, 72);
  const int pair_modes[] = {kModeAuto, kModeOff, kModeFanOnly, -1};
  for (int m : pair_modes) {
    r = steer_off_reset(m, 72.0f);
    CHECK(r.write_heat);
    CHECK_EQ(r.heat_f, 72);
    CHECK(r.write_cool);
    CHECK_EQ(r.cool_f, 75);
  }
}

TEST(steer_thresholds_defaults_match_old_law) {
  // The parameterized overload with (0.7, 0.3) is exactly the
  // original law at every boundary.
  const float t = 73.0f;
  auto next_p = [](int state, float sensor, float target) {
    return steer_next_state(state, sensor, target, -1, -1, 71, 0.7f, 0.3f);
  };
  CHECK_EQ(next_p(kSteerIdle, t - 0.7f, t), kSteerHeat);
  CHECK_EQ(next_p(kSteerIdle, t - 0.69f, t), kSteerIdle);
  CHECK_EQ(next_p(kSteerIdle, t + 0.7f, t), kSteerCool);
  CHECK_EQ(next_p(kSteerIdle, t + 0.69f, t), kSteerIdle);
  CHECK_EQ(next_p(kSteerHeat, t - 0.3f, t), kSteerIdle);
  CHECK_EQ(next_p(kSteerHeat, t - 0.31f, t), kSteerHeat);
  CHECK_EQ(next_p(kSteerCool, t + 0.3f, t), kSteerIdle);
  CHECK_EQ(next_p(kSteerCool, t + 0.31f, t), kSteerCool);
  // And the no-threshold overload agrees with it everywhere.
  CHECK_EQ(steer_next_state(kSteerIdle, t - 0.7f, t, -1, -1, 71),
           next_p(kSteerIdle, t - 0.7f, t));
  CHECK_EQ(steer_next_state(kSteerHeat, t - 0.3f, t, -1, -1, 71),
           next_p(kSteerHeat, t - 0.3f, t));
}

TEST(steer_thresholds_anton_example) {
  // Owner's example (2026-12-12): target 72, on 0.8, off 0.2 —
  // the furnace starts at 71.2 and stops at 71.8; cool mirrors.
  const float t = 72.0f;
  auto next_p = [](int state, float sensor, float target) {
    return steer_next_state(state, sensor, target, -1, -1, 71, 0.8f, 0.2f);
  };
  // Boundaries computed with the same float expressions the law
  // compares against, so the edges are hit exactly.
  CHECK_EQ(next_p(kSteerIdle, t - 0.8f, t), kSteerHeat);
  CHECK_EQ(next_p(kSteerIdle, t - 0.8f + 0.01f, t), kSteerIdle);
  CHECK_EQ(next_p(kSteerHeat, t - 0.2f, t), kSteerIdle);
  CHECK_EQ(next_p(kSteerHeat, t - 0.2f - 0.01f, t), kSteerHeat);
  CHECK_EQ(next_p(kSteerIdle, t + 0.8f, t), kSteerCool);
  CHECK_EQ(next_p(kSteerIdle, t + 0.8f - 0.01f, t), kSteerIdle);
  CHECK_EQ(next_p(kSteerCool, t + 0.2f, t), kSteerIdle);
  CHECK_EQ(next_p(kSteerCool, t + 0.2f + 0.01f, t), kSteerCool);
}

TEST(steer_thresholds_sane) {
  CHECK(steer_thresholds_sane(0.7f, 0.3f));
  CHECK(steer_thresholds_sane(0.1f, 0.1f) == false);  // on must exceed off
  CHECK(steer_thresholds_sane(0.8f, 0.2f));
  CHECK(steer_thresholds_sane(1.5f, 1.0f));
  CHECK(steer_thresholds_sane(0.3f, 0.7f) == false);  // inverted
  CHECK(steer_thresholds_sane(0.5f, 0.5f) == false);  // equal: no hysteresis
  CHECK(steer_thresholds_sane(0.0f, 0.3f) == false);  // below range
  CHECK(steer_thresholds_sane(0.7f, 0.0f) == false);
  CHECK(steer_thresholds_sane(1.6f, 0.3f) == false);  // above range
  CHECK(steer_thresholds_sane(0.7f, 1.1f) == false);
  CHECK(steer_thresholds_sane(-0.5f, -1.0f) == false);
}

TEST(steer_thresholds_invalid_fall_back_to_defaults) {
  // An insane pair never inverts the hysteresis: the law runs
  // on the 0.7 / 0.3 defaults instead.
  const float t = 73.0f;
  auto next_bad = [](int state, float sensor, float target, float on, float off) {
    return steer_next_state(state, sensor, target, -1, -1, 71, on, off);
  };
  // Inverted (0.2 on / 0.5 off): behaves as 0.7 / 0.3.
  CHECK_EQ(next_bad(kSteerIdle, t - 0.7f, t, 0.2f, 0.5f), kSteerHeat);
  CHECK_EQ(next_bad(kSteerIdle, t - 0.69f, t, 0.2f, 0.5f), kSteerIdle);
  CHECK_EQ(next_bad(kSteerHeat, t - 0.3f, t, 0.2f, 0.5f), kSteerIdle);
  // Equal, zero, negative, out of range: same fallback.
  CHECK_EQ(next_bad(kSteerIdle, t - 0.7f, t, 0.5f, 0.5f), kSteerHeat);
  CHECK_EQ(next_bad(kSteerIdle, t - 0.7f, t, 0.0f, 0.0f), kSteerHeat);
  CHECK_EQ(next_bad(kSteerIdle, t - 0.7f, t, -1.0f, -2.0f), kSteerHeat);
  CHECK_EQ(next_bad(kSteerIdle, t - 0.7f, t, 5.0f, 0.3f), kSteerHeat);
  CHECK_EQ(next_bad(kSteerIdle, t - 0.69f, t, 5.0f, 0.3f), kSteerIdle);
}

TEST(steer_off_reset_pair_always_respects_deadband) {
  const float targets[] = {50.0f, 60.0f, 68.0f, 72.0f, 80.0f, 90.0f, 98.0f, 99.0f};
  for (float t : targets) {
    SteerOffReset r = steer_off_reset(kModeAuto, t);
    CHECK(comfort_pair_ok(r.heat_f, r.cool_f));
    CHECK(r.heat_f >= 50);
    CHECK(r.cool_f <= 99);
    CHECK_EQ(r.cool_f, r.heat_f + 3);
    // Single-side writes land exactly on the target.
    CHECK_EQ(steer_off_reset(kModeHeat, t).heat_f, (int) t);
    CHECK_EQ(steer_off_reset(kModeCool, t).cool_f, (int) t);
  }
}
