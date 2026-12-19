// Nursery steering law (D12) — absolute thresholds, build 57.
// The owner sets three absolute temperatures: target 72, heat
// starts at 71.4, stops at 71.8; cool mirrors to 72.6 / 72.2.
// D = 4 is a constant: the idle (parked) pair is (H-4, C+4)
// — the owner's manual pair moved 4 F, not the target (build
// 58; build 57 parked at target-4/target+4). The CALL pair is
// the owner's manual pair (H, C) from the Manual Heat/Cool
// numbers — build 57, owner order 2026-12-18: the law decides
// WHEN to call/stop, the manual pair decides WHAT is written.
#include <cmath>

#include "framework.h"
#include "infinitesp_core.h"

using namespace infinitesp_core;

TEST(manual_thresholds_owner_examples) {
  // Owner's numbers, target 72: heat on 71.4 / off 71.8,
  // manual pair 75 / 79. A full cycle: idle -> heat -> idle
  // -> cool -> idle, with the pair the law writes at each
  // step. The call pair is the manual pair at every step;
  // idle is the parked pair (H-4, C+4) = (71, 83).
  const float t = 72.0f, on = 71.4f, off = 71.8f;
  int s = kSteerIdle;
  s = steer_next_state(s, 72.0f, t, on, off, 0, 0, 68, 76, 75.0f, 79.0f, -1, 0, -1, -1, true);
  CHECK_EQ(s, kSteerIdle);
  CHECK(steer_pair(s, t, 75.0f, 79.0f) == std::make_pair(71, 83));
  s = steer_next_state(s, 71.4f, t, on, off, 0, 0, 68, 76, 75.0f, 79.0f, -1, 0, -1, -1, true);
  CHECK_EQ(s, kSteerHeat);
  CHECK(steer_pair(s, t, 75.0f, 79.0f) == std::make_pair(75, 79));
  s = steer_next_state(s, 71.8f, t, on, off, 0, 0, 68, 76, 75.0f, 79.0f, -1, 0, -1, -1, true);
  CHECK_EQ(s, kSteerIdle);
  CHECK(steer_pair(s, t, 75.0f, 79.0f) == std::make_pair(71, 83));
  s = steer_next_state(s, 72.6f, t, on, off, 0, 0, 68, 76, 75.0f, 79.0f, -1, 0, -1, -1, true);
  CHECK_EQ(s, kSteerCool);
  CHECK(steer_pair(s, t, 75.0f, 79.0f) == std::make_pair(75, 79));
  s = steer_next_state(s, 72.2f, t, on, off, 0, 0, 68, 76, 75.0f, 79.0f, -1, 0, -1, -1, true);
  CHECK_EQ(s, kSteerIdle);
  CHECK(steer_pair(s, t, 75.0f, 79.0f) == std::make_pair(71, 83));
}

TEST(manual_thresholds_adoption_and_unconditional_new_call) {
  const float t = 72.0f, on = 71.4f, off = 71.8f;
  // BUILD 59 BUG NOTE (owner, 2026-12-19 — false adoption,
  // four-agent review): the blower branch used to adopt a
  // heat call whenever the stored byte was above target - 2
  // (70) AND above the parked heat byte — so the RESET pair
  // (72) and any hand edit above 70 adopted, and a blower
  // tail (or circulation) re-ignited the furnace with the
  // sensor in the deadband. The guard now requires the
  // stored byte to be at least the manual heat: the wall
  // must really hold the call pair. The old first case
  // (stored 72 -> Heat) pinned the buggy guard; the owner
  // authorized changing it ("Тест исправить", 2026-12-19).
  // Blower tail adopts a heat call only when the stored byte
  // is the manual heat (75) — build 58: the parked pair is
  // (H-4, C+4) = (71, 83), so the parked byte itself (71)
  // does NOT adopt, and neither does the reset pair (72).
  // The sensor sits between the start and stop thresholds,
  // so only adoption can start the call here.
  CHECK_EQ(steer_next_state(kSteerIdle, 71.5f, t, on, off, 0, 800, 75, 79, 75.0f, 79.0f, -1, 0, -1, -1, true), kSteerHeat);
  CHECK_EQ(steer_next_state(kSteerIdle, 71.5f, t, on, off, 0, 800, 72, 79, 75.0f, 79.0f, -1, 0, -1, -1, true), kSteerIdle);
  CHECK_EQ(steer_next_state(kSteerIdle, 71.5f, t, on, off, 0, 800, 71, 79, 75.0f, 79.0f, -1, 0, -1, -1, true), kSteerIdle);
  CHECK_EQ(steer_next_state(kSteerIdle, 71.5f, t, on, off, 0, 800, 70, 79, 75.0f, 79.0f, -1, 0, -1, -1, true), kSteerIdle);
  // A colder sensor starts a call on its own, no adoption needed.
  CHECK_EQ(steer_next_state(kSteerIdle, 71.0f, t, on, off, 0, 800, 70, 79, 75.0f, 79.0f, -1, 0, -1, -1, true), kSteerHeat);
  // Compressor adopts a cool call between the stop and start
  // thresholds (72.2..72.6); without the compressor there is
  // no call there.
  CHECK_EQ(steer_next_state(kSteerIdle, 72.4f, t, on, off, 1, -1, 68, 79, 75.0f, 79.0f, -1, 0, -1, -1, true), kSteerCool);
  CHECK_EQ(steer_next_state(kSteerIdle, 72.4f, t, on, off, 0, -1, 68, 79, 75.0f, 79.0f, -1, 0, -1, -1, true), kSteerIdle);
}

TEST(manual_thresholds_cool_mirror_is_independent) {
  const float t = 72.0f, on = 71.4f, off = 71.8f;
  CHECK_EQ(steer_next_state(kSteerIdle, 72.0f, t, on, off, -1, -1, 68, 76, 75.0f, 79.0f, -1, 0, -1, -1, true), kSteerIdle);
  CHECK_EQ(steer_next_state(kSteerIdle, 72.7f, t, on, off, -1, -1, 68, 76, 75.0f, 79.0f, -1, 0, -1, -1, true), kSteerCool);
  CHECK_EQ(steer_next_state(kSteerCool, 72.1f, t, on, off, -1, -1, 68, 76, 75.0f, 79.0f, -1, 0, -1, -1, true), kSteerIdle);
  CHECK(steer_pair(kSteerCool, t, 75.0f, 79.0f) == std::make_pair(75, 79));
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
  CHECK_EQ(steer_next_state(kSteerIdle, 60, 72, 71.8f, 71.4f, 0, 0, 68, 79, 75.0f, 79.0f, -1, 0, -1, -1, true), kSteerIdle);
  CHECK_EQ(steer_next_state(kSteerHeat, 90, 72, 71.8f, 71.4f, 0, 0, 68, 79, 75.0f, 79.0f, -1, 0, -1, -1, true), kSteerHeat);
  CHECK_EQ(steer_next_state(kSteerCool, 60, 72, 71.8f, 71.4f, 0, 0, 68, 79, 75.0f, 79.0f, -1, 0, -1, -1, true), kSteerCool);
  CHECK(steer_status_text(SteerSensorReason::kInvalidThresholds, 10) == "invalid thresholds");
}

TEST(manual_thresholds_drop_is_four_and_parking_invariant) {
  // D is a constant 4: the idle pair is (H-4, C+4) — the
  // parked pair is built from the manual numbers (build 58),
  // not from the target. The target computes no pair at all
  // anymore; it only sets the thresholds.
  CHECK_EQ(kSteerStopDrop, 4.0f);
  CHECK(steer_pair(kSteerIdle, 72, 75.0f, 79.0f) == std::make_pair(71, 83));
  CHECK(steer_pair(kSteerHeat, 72, 75.0f, 79.0f) == std::make_pair(75, 79));
  CHECK(steer_pair(kSteerCool, 72, 75.0f, 79.0f) == std::make_pair(75, 79));
  for (int t = 54; t <= 85; t++) {
    for (int s : {kSteerIdle, kSteerHeat, kSteerCool}) {
      auto pair = steer_pair(s, (float) t, 75.0f, 79.0f);
      CHECK(comfort_pair_ok(pair.first, pair.second));
    }
    // A heat call below its start threshold never starts from
    // the parked pair alone: the sensor sits between the start
    // and stop thresholds, and the parked (idle) heat byte is
    // H-4 = 71 — the stored byte EQUALS the parked heat, so
    // the strict "stored > parked_heat" adoption guard fails
    // and adoption cannot fire either.
    auto parked = steer_pair(kSteerIdle, (float) t, 75.0f, 79.0f);
    CHECK_EQ(steer_next_state(kSteerIdle, (float) t - 0.5f, (float) t, (float) t - 0.6f,
                              (float) t - 0.2f, 0, 800, parked.first, parked.second, 75.0f, 79.0f, -1, 0, -1, -1, true),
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
  // Idle clamps (build 58): the idle pair is (H-4, C+4),
  // clamped into the 50..99 wall range — the clamps now work
  // on the manual numbers, the target plays no part.
  CHECK(steer_pair(kSteerIdle, 72, 85.0f, 99.0f) == std::make_pair(81, 99));
  CHECK(steer_pair(kSteerIdle, 72, 40.0f, 60.0f) == std::make_pair(50, 64));
  // A call pair is the manual pair, never clamped by the
  // target: it is the owner's pair, and the guard on the
  // numbers (not the pair builder) is what keeps it valid.
  CHECK(steer_pair(kSteerHeat, 98, 75.0f, 79.0f) == std::make_pair(75, 79));
  CHECK(steer_pair(kSteerCool, 51, 75.0f, 79.0f) == std::make_pair(75, 79));
  // Half-degree manual numbers round to the nearest whole
  // degree the wall row holds.
  CHECK(steer_pair(kSteerHeat, 72, 75.5f, 79.5f) == std::make_pair(76, 80));
  // An invalid manual pair refuses EVERY state with (-1, -1),
  // idle included (build 58: the parked pair is built from
  // the manual numbers, so with no valid manual pair there is
  // nothing to park with). In practice the yaml on_boot repair
  // and the number guards keep H/C valid.
  CHECK(steer_pair(kSteerHeat, 72, 75.0f, 77.0f) == std::make_pair(-1, -1));
  CHECK(steer_pair(kSteerCool, 72, 75.0f, 77.0f) == std::make_pair(-1, -1));
  CHECK(steer_pair(kSteerIdle, 72, 75.0f, 77.0f) == std::make_pair(-1, -1));
}

TEST(manual_pair_valid_guard) {
  // Build 57: a manual pair is valid when both numbers are
  // finite, in range, and cool stays at least 3 F above heat.
  // The guard is the same in the core, the number set_actions
  // and the on_boot repair.
  CHECK(steer_manual_pair_valid(75.0f, 79.0f));   // owner's defaults
  CHECK(steer_manual_pair_valid(40.0f, 60.0f));   // range floors
  CHECK(steer_manual_pair_valid(85.0f, 99.0f));   // range ceilings
  CHECK(steer_manual_pair_valid(57.0f, 60.0f));   // minimum gap (cool at its floor)
  CHECK(steer_manual_pair_valid(76.0f, 79.0f));   // exactly 3 apart
  CHECK(!steer_manual_pair_valid(60.0f, 62.0f));  // gap 2, both in range
  CHECK(!steer_manual_pair_valid(40.0f, 42.0f));  // gap 2, cool below range too
  CHECK(!steer_manual_pair_valid(75.0f, 77.0f));  // gap 2
  CHECK(!steer_manual_pair_valid(85.0f, 87.0f));  // gap 2 at the ceiling
  CHECK(!steer_manual_pair_valid(39.0f, 79.0f));  // heat below range
  CHECK(!steer_manual_pair_valid(86.0f, 99.0f));  // heat above range
  CHECK(!steer_manual_pair_valid(75.0f, 59.0f));  // cool below range
  CHECK(!steer_manual_pair_valid(75.0f, 100.0f)); // cool above range
  CHECK(!steer_manual_pair_valid(79.0f, 75.0f));  // inverted
  CHECK(!steer_manual_pair_valid(NAN, 79.0f));
  CHECK(!steer_manual_pair_valid(75.0f, NAN));
  CHECK(!steer_manual_pair_valid(75.0f, INFINITY));
}

TEST(manual_pair_call_is_owner_pair) {
  // Build 57, owner order: the call pair is exactly the manual
  // pair he set — heat and cool alike — at any target.
  CHECK(steer_pair(kSteerHeat, 72, 75.0f, 79.0f) == std::make_pair(75, 79));
  CHECK(steer_pair(kSteerCool, 72, 75.0f, 79.0f) == std::make_pair(75, 79));
  CHECK(steer_pair(kSteerHeat, 68, 75.0f, 79.0f) == std::make_pair(75, 79));
  CHECK(steer_pair(kSteerCool, 80, 75.0f, 79.0f) == std::make_pair(75, 79));
  // Any valid pair he sets becomes the call pair.
  CHECK(steer_pair(kSteerHeat, 72, 70.0f, 80.0f) == std::make_pair(70, 80));
  CHECK(steer_pair(kSteerCool, 72, 70.0f, 80.0f) == std::make_pair(70, 80));
  CHECK(steer_pair(kSteerHeat, 72, 40.0f, 60.0f) == std::make_pair(40, 60));
  CHECK(steer_pair(kSteerHeat, 72, 85.0f, 99.0f) == std::make_pair(85, 99));
  // The 2026-12-18 night case: target 72, corridor 73, the
  // computed build 56 call pair (73, 76) equalled the corridor
  // and never called. The manual pair (75, 79) sits above it.
  CHECK(steer_pair(kSteerHeat, 72, 75.0f, 79.0f).first > 73);
  // A non-finite target refuses a call, whatever the pair.
  CHECK(steer_pair(kSteerHeat, NAN, 75.0f, 79.0f) == std::make_pair(-1, -1));
  CHECK(steer_pair(kSteerIdle, NAN, 75.0f, 79.0f) == std::make_pair(-1, -1));
}

TEST(manual_pair_decision_steady_state_writes_nothing) {
  // The pair the law wants is already on the wall: nothing to
  // do, whatever the trackers say.
  auto d = steer_pair_decision(kSteerHeat, kSteerHeat, false, {75, 79}, {75, 79}, {75, 79}, {75, 79},
                               75.0f, 79.0f, {71, 83}, false);
  CHECK_EQ((int) d.action, (int) SteerPairAction::kNothing);
  // The wall already holds the parked pair while the law is
  // idle: steady state, not a divergence — nothing to do.
  // (Build 58: the old second case here had the wall holding
  // the MANUAL pair while idle and called that "steady state".
  // It is not — the wall is calling heat while the law is
  // idle, and the law doing nothing there is the stop-stick
  // defect: a refused parked write left written on the call
  // pair and the "wall holds the owner's pair" rule returned
  // kNothing forever. The refused-write case has its own test
  // below, and the dropped-frame case another one.)
  d = steer_pair_decision(kSteerIdle, kSteerIdle, false, {71, 83}, {71, 83}, {71, 83}, {71, 83},
                          75.0f, 79.0f, {71, 83}, false);
  CHECK_EQ((int) d.action, (int) SteerPairAction::kNothing);
}

TEST(manual_pair_decision_state_change_writes) {
  // Idle -> heat: the law's pair changes, so it is written,
  // even though the wall row has not moved.
  auto d = steer_pair_decision(kSteerHeat, kSteerIdle, false, {75, 79}, {71, 83}, {71, 83}, {71, 83},
                               75.0f, 79.0f, {71, 83}, false);
  CHECK_EQ((int) d.action, (int) SteerPairAction::kWrite);
  CHECK_EQ(d.heat_f, 75);
  CHECK_EQ(d.cool_f, 79);
  // Heat -> idle when the wall holds the manual pair: the
  // parked pair is STILL written. Leaving the call pair on
  // the wall would keep the furnace running on the corridor
  // sensor — the stop has to land (D12). The state change
  // outranks the "wall holds the owner's pair" rule.
  d = steer_pair_decision(kSteerIdle, kSteerHeat, false, {71, 83}, {75, 79}, {75, 79}, {75, 79},
                          75.0f, 79.0f, {71, 83}, false);
  CHECK_EQ((int) d.action, (int) SteerPairAction::kWrite);
  CHECK_EQ(d.heat_f, 71);
  CHECK_EQ(d.cool_f, 83);
  // Heat -> idle when the wall already holds the parked pair
  // (the owner set it by hand mid-call): nothing to write.
  d = steer_pair_decision(kSteerIdle, kSteerHeat, false, {71, 83}, {75, 79}, {71, 83}, {75, 79},
                          75.0f, 79.0f, {71, 83}, false);
  CHECK_EQ((int) d.action, (int) SteerPairAction::kNothing);
  // First tick after boot: nothing was ever written, so the
  // law's pair is written even with no state change.
  d = steer_pair_decision(kSteerIdle, -1, false, {71, 83}, {-1, -1}, {73, 76}, {-1, -1},
                          75.0f, 79.0f, {71, 83}, false);
  CHECK_EQ((int) d.action, (int) SteerPairAction::kWrite);
  CHECK_EQ(d.heat_f, 71);
  CHECK_EQ(d.cool_f, 83);
}

TEST(manual_pair_decision_manual_change_while_calling_writes) {
  // The owner raises the manual pair in HA while the law is
  // calling: the new pair is written at once.
  auto d = steer_pair_decision(kSteerHeat, kSteerHeat, true, {77, 79}, {75, 79}, {75, 79}, {75, 79},
                               77.0f, 79.0f, {73, 83}, false);
  CHECK_EQ((int) d.action, (int) SteerPairAction::kWrite);
  CHECK_EQ(d.heat_f, 77);
  CHECK_EQ(d.cool_f, 79);
}

TEST(manual_pair_decision_manual_change_while_idle_keeps_wall) {
  // The owner changes the manual numbers in HA while the law
  // is idle: the wall keeps the valid pair it holds, the new
  // numbers are remembered for the next call. No write — and
  // no adopt: adopting the OLD pair on the wall would clobber
  // the numbers he just set.
  auto d = steer_pair_decision(kSteerIdle, kSteerIdle, true, {71, 83}, {71, 83}, {75, 79}, {75, 79},
                               77.0f, 79.0f, {73, 83}, false);
  CHECK_EQ((int) d.action, (int) SteerPairAction::kNothing);
  // The tick after: the change is no longer new, the wall row
  // has not moved, the law already wrote the idle pair — the
  // wall still keeps the owner's pair. This is the tick that
  // used to re-assert the idle pair over the wall.
  d = steer_pair_decision(kSteerIdle, kSteerIdle, false, {71, 83}, {71, 83}, {75, 79}, {75, 79},
                          77.0f, 79.0f, {73, 83}, false);
  CHECK_EQ((int) d.action, (int) SteerPairAction::kNothing);
  // And when the sensor finally calls heat, the NEW pair goes
  // out — not the old one the wall still holds.
  d = steer_pair_decision(kSteerHeat, kSteerIdle, false, {77, 79}, {71, 83}, {75, 79}, {75, 79},
                          77.0f, 79.0f, {73, 83}, false);
  CHECK_EQ((int) d.action, (int) SteerPairAction::kWrite);
  CHECK_EQ(d.heat_f, 77);
  CHECK_EQ(d.cool_f, 79);
}

TEST(manual_pair_decision_wall_edit_is_adopted_not_overwritten) {
  // The 2026-12-18 night case, build 56 behaviour: the owner
  // raised HEAT TO at the wall from 73 to 75 while the law
  // was calling, and the node wrote 73 back over it one tick
  // later. Build 57: the law already wrote its pair, the wall
  // row moved under it — the node adopts the edit into the
  // manual numbers and never overwrites it. (The edited pair
  // must itself be valid: 77/79 would break the 3 F gap, so
  // the owner raised it to 77/80 here.)
  auto d = steer_pair_decision(kSteerHeat, kSteerHeat, false, {75, 79}, {75, 79}, {77, 80}, {75, 79},
                               75.0f, 79.0f, {71, 83}, false);
  CHECK_EQ((int) d.action, (int) SteerPairAction::kAdopt);
  CHECK_EQ(d.heat_f, 77);
  CHECK_EQ(d.cool_f, 80);
  // Same while idle: the law wrote the parked pair, the owner
  // edited the wall to his pair — adopted, not overwritten.
  d = steer_pair_decision(kSteerIdle, kSteerIdle, false, {71, 83}, {71, 83}, {75, 79}, {71, 83},
                          73.0f, 76.0f, {69, 80}, false);
  CHECK_EQ((int) d.action, (int) SteerPairAction::kAdopt);
  CHECK_EQ(d.heat_f, 75);
  CHECK_EQ(d.cool_f, 79);
  // The tick after adoption: the manual numbers now equal the
  // wall pair, so the law sees steady state.
  d = steer_pair_decision(kSteerIdle, kSteerIdle, false, {71, 83}, {71, 83}, {75, 79}, {75, 79},
                          75.0f, 79.0f, {71, 83}, false);
  CHECK_EQ((int) d.action, (int) SteerPairAction::kNothing);
}

TEST(manual_pair_decision_garbage_wall_pair_is_reasserted) {
  // The wall row moved, but to a pair the manual numbers
  // cannot represent (deadband broken): adopting it would
  // bless garbage, so the law re-asserts its own pair.
  auto d = steer_pair_decision(kSteerIdle, kSteerIdle, false, {71, 83}, {71, 83}, {70, 71}, {71, 83},
                               75.0f, 79.0f, {71, 83}, false);
  CHECK_EQ((int) d.action, (int) SteerPairAction::kWrite);
  CHECK_EQ(d.heat_f, 71);
  CHECK_EQ(d.cool_f, 83);
}

TEST(manual_pair_decision_refused_write_is_retried_not_adopted) {
  // The law's write was refused (written still holds the old
  // pair): the next tick retries the write. It must NOT adopt
  // the old pair on the wall — that would bless a pair the law
  // never managed to write.
  auto d = steer_pair_decision(kSteerHeat, kSteerHeat, false, {75, 79}, {68, 76}, {68, 76}, {68, 76},
                               75.0f, 79.0f, {71, 83}, false);
  CHECK_EQ((int) d.action, (int) SteerPairAction::kWrite);
  CHECK_EQ(d.heat_f, 75);
  CHECK_EQ(d.cool_f, 79);
}

TEST(manual_pair_decision_refused_stop_is_retried) {
  // BUILD 58 BUG NOTE (owner, 2026-12-19 — stop-stick defect,
  // four-agent review of the 2026-12-19 00:00 no-stop night:
  // the burner stayed Hot past the 71.7 stop threshold): a
  // single refused write of the parked pair — most often the
  // 10 s hub rate limit — left written holding the call pair
  // while the wall held it too, and the "cached == manual ->
  // kNothing" rule returned kNothing forever: the stop was
  // never retried, the wall stayed on the call pair, and the
  // status went back to ok. The fix is ordering, not a new
  // rule: the retry check (written != desired -> kWrite) now
  // runs BEFORE the wall-holds-the-manual-pair rule, so a
  // desired pair that was never successfully written is
  // retried instead of being treated as steady state. The old
  // steady-state test pinned the stuck kNothing as normal; it
  // is fixed to a true steady state (wall holds the parked
  // pair) above. Owner's word to change that test: "Тест
  // исправить", 2026-12-19.
  // Idle/Idle, desired = parked pair (71, 83), written =
  // call pair (75, 79) — the parked write was refused —
  // cached = call pair = manual: retry the parked pair.
  auto d = steer_pair_decision(kSteerIdle, kSteerIdle, false, {71, 83}, {75, 79}, {75, 79}, {75, 79},
                               75.0f, 79.0f, {71, 83}, false);
  CHECK_EQ((int) d.action, (int) SteerPairAction::kWrite);
  CHECK_EQ(d.heat_f, 71);
  CHECK_EQ(d.cool_f, 83);
  // Same with the previous tick's row also the call pair (the
  // row never moved — the refusal left the wall exactly where
  // it was).
  d = steer_pair_decision(kSteerIdle, kSteerIdle, false, {71, 83}, {75, 79}, {75, 79}, {71, 83},
                          75.0f, 79.0f, {71, 83}, false);
  CHECK_EQ((int) d.action, (int) SteerPairAction::kWrite);
  CHECK_EQ(d.heat_f, 71);
  CHECK_EQ(d.cool_f, 83);
}

TEST(manual_pair_decision_dropped_frame_waits) {
  // Variant D of the same review: the parked write was QUEUED
  // (written holds the parked pair) but its frame never
  // reached the wall — cached still shows the call pair and
  // the row never moved. This is NOT the refused-write case:
  // written == desired, so the retry does not fire, and the
  // tick correctly waits instead of adopting the call pair
  // (adopting would bless a pair the law never managed to
  // serve) or writing the same pair twice.
  //
  // BUILD 59 CORRECTION (owner, 2026-12-19 — the build-58
  // comment here was wrong): the dropped frame is NOT
  // re-sent by the hub's 400A verify-repeat. The TX drain
  // disarms the verification outright
  // (disarm_verify_for_dropped_), and an R2 repeat only
  // fires on a mismatch of a PENDING verification — after
  // the disarm there is nothing to judge and no repeat is
  // ever queued. A dropped write is re-sent by NOBODY in
  // build 58: not the tick (kNothing, pinned here) and not
  // R2 (disarmed). Build 59 (Codex, merged as PR #67)
  // closes it in the tick, not in this pure function: the
  // tick tracks the pending write (steer_write_pending) and,
  // once the verification is disarmed with no matching
  // readback, invalidates its "written" tracker — so the
  // retry rule above re-issues the pair. The kNothing
  // pinned here is still the right answer for this function
  // on this input — the wait lasts at most one tick, until
  // the tick's pending check runs — it was only the
  // comment's claim about R2 that was false. The
  // distinguishing feature against the refused case above
  // is written: accepted here, still the old pair there.
  auto d = steer_pair_decision(kSteerIdle, kSteerIdle, false, {71, 83}, {71, 83}, {75, 79}, {75, 79},
                               75.0f, 79.0f, {71, 83}, false);
  CHECK_EQ((int) d.action, (int) SteerPairAction::kNothing);
}

TEST(manual_pair_decision_write_in_flight_is_not_repeated) {
  // The law wrote its pair on the previous tick and the poll
  // cache has not caught up yet (the row has not moved since
  // the last tick): wait, do not write the same pair twice.
  auto d = steer_pair_decision(kSteerHeat, kSteerHeat, false, {75, 79}, {75, 79}, {68, 76}, {68, 76},
                               75.0f, 79.0f, {71, 83}, false);
  CHECK_EQ((int) d.action, (int) SteerPairAction::kNothing);
}

TEST(manual_pair_decision_parked_row_is_never_adopted) {
  // BUILD 59 BUG NOTE (owner, 2026-12-19 — adopt wedges the
  // law in Heat, four-agent review): the owner stops the heat
  // by hand on the wall (sets the parked pair, or the old
  // build-57 parked pair 68/76), and the next tick adopted
  // that row as the new manual H/C — saved to flash, so the
  // law's call pair became a pair that cannot heat and the
  // nursery cooled with no recovery. A row with a parked byte
  // on EITHER side — heat at or below the parked heat byte,
  // or cool at or above the parked cool byte — is a STOP,
  // never an adoption, in ANY state: the wall stays parked,
  // the manual numbers are untouched, and the state machine
  // moves the law to Idle (steer_next_state, parked-row
  // rule) when it was calling. The Idle cases below are the
  // emulated-bus catch: a hand stop while idle adopted as
  // H=71/C=83 would have made every later call write the
  // parked pair.
  // The wall holds the build-58 parked pair (71, 83) while
  // the law is calling: nothing to write, nothing to adopt.
  auto d = steer_pair_decision(kSteerHeat, kSteerHeat, false, {75, 79}, {75, 79}, {71, 83}, {75, 79},
                               75.0f, 79.0f, {71, 83}, false);
  CHECK_EQ((int) d.action, (int) SteerPairAction::kNothing);
  // The owner's hand stop (68, 76) — heat below the parked
  // byte — same: not adopted.
  d = steer_pair_decision(kSteerHeat, kSteerHeat, false, {75, 79}, {75, 79}, {68, 76}, {75, 79},
                          75.0f, 79.0f, {71, 83}, false);
  CHECK_EQ((int) d.action, (int) SteerPairAction::kNothing);
  // Cool mirror: the wall holds the parked pair while the law
  // is calling cool — the cool byte at/above the parked cool
  // byte is a stop, not an adoption.
  d = steer_pair_decision(kSteerCool, kSteerCool, false, {75, 79}, {75, 79}, {71, 83}, {75, 79},
                          75.0f, 79.0f, {71, 83}, false);
  CHECK_EQ((int) d.action, (int) SteerPairAction::kNothing);
  // A hand stop above the parked cool byte while cooling:
  // same, not adopted.
  d = steer_pair_decision(kSteerCool, kSteerCool, false, {75, 79}, {75, 79}, {75, 90}, {75, 79},
                          75.0f, 79.0f, {71, 83}, false);
  CHECK_EQ((int) d.action, (int) SteerPairAction::kNothing);
  // Idle, wall holds the parked pair: the hand stop must not
  // become the manual pair either.
  d = steer_pair_decision(kSteerIdle, kSteerIdle, false, {71, 83}, {71, 83}, {71, 83}, {75, 79},
                          75.0f, 79.0f, {71, 83}, false);
  CHECK_EQ((int) d.action, (int) SteerPairAction::kNothing);
  // Idle, wall holds the old parked pair (68, 76): same.
  d = steer_pair_decision(kSteerIdle, kSteerIdle, false, {71, 83}, {71, 83}, {68, 76}, {75, 79},
                          75.0f, 79.0f, {71, 83}, false);
  CHECK_EQ((int) d.action, (int) SteerPairAction::kNothing);
  // Idle, half-parked pair (77, 90): the heat byte calls but
  // the cool byte is a stop — the pair is not a clean call
  // pair, so it does not adopt either.
  d = steer_pair_decision(kSteerIdle, kSteerIdle, false, {71, 83}, {71, 83}, {77, 90}, {75, 79},
                          75.0f, 79.0f, {71, 83}, false);
  CHECK_EQ((int) d.action, (int) SteerPairAction::kNothing);
  // But a genuine edit ABOVE the parked heat byte while
  // calling is still adopted — the adopt feature is not
  // dead, only the stop rows are excluded.
  d = steer_pair_decision(kSteerHeat, kSteerHeat, false, {75, 79}, {75, 79}, {77, 80}, {75, 79},
                          75.0f, 79.0f, {71, 83}, false);
  CHECK_EQ((int) d.action, (int) SteerPairAction::kAdopt);
  CHECK_EQ(d.heat_f, 77);
  CHECK_EQ(d.cool_f, 80);
  // And a clean edit while idle adopts too.
  d = steer_pair_decision(kSteerIdle, kSteerIdle, false, {71, 83}, {71, 83}, {77, 80}, {75, 79},
                          75.0f, 79.0f, {71, 83}, false);
  CHECK_EQ((int) d.action, (int) SteerPairAction::kAdopt);
  CHECK_EQ(d.heat_f, 77);
  CHECK_EQ(d.cool_f, 80);
}

TEST(manual_pair_decision_no_adopt_while_write_in_flight) {
  // BUILD 59 (adopt gate): the law's own write is still
  // awaiting its read-back verdict (write_in_flight), and
  // the wall row moved under it. The moved row is not yet
  // evidence of a manual edit — the law's own write may
  // still land on it — so wait for the verdict instead of
  // adopting. Without the gate the law would bless a row its
  // own in-flight write was about to overwrite.
  auto d = steer_pair_decision(kSteerHeat, kSteerHeat, false, {75, 79}, {75, 79}, {77, 80}, {75, 79},
                               75.0f, 79.0f, {71, 83}, true);
  CHECK_EQ((int) d.action, (int) SteerPairAction::kNothing);
  // Same input with the write judged: the adopt fires.
  d = steer_pair_decision(kSteerHeat, kSteerHeat, false, {75, 79}, {75, 79}, {77, 80}, {75, 79},
                          75.0f, 79.0f, {71, 83}, false);
  CHECK_EQ((int) d.action, (int) SteerPairAction::kAdopt);
  CHECK_EQ(d.heat_f, 77);
  CHECK_EQ(d.cool_f, 80);
}

TEST(manual_pair_decision_retry_after_reset_or_boot) {
  // BUILD 60 (block 4.2 / block 5 B1 — R3 used to shadow R4,
  // four-agent review): the switch-off reset invalidates
  // `written` to (-1, -1) unconditionally, and a fresh boot
  // starts there too. With the wall holding the manual pair
  // and the sensor in the deadband, the tick must RETRY the
  // parked write — not wait forever on a pair it never wrote.
  // The build-58 reorder (retry before the manual-pair rule)
  // covers all three variants of this shape; this test pins
  // them: (a) a refused reset write + re-enable with the
  // sensor in the deadband; (b) B1 — the reset pair EQUALS
  // the manual pair (target 75 = H, C 79 = target+4, so the
  // reset wrote (75, 79) = the manual pair) and the law must
  // still park on re-enable; (c) the first write after a boot.
  // Idle/Idle, desired the parked pair (71, 83), nothing
  // written, the wall on the manual pair (75, 79).
  auto d = steer_pair_decision(kSteerIdle, kSteerIdle, false, {71, 83}, {-1, -1}, {75, 79}, {75, 79},
                               75.0f, 79.0f, {71, 83}, false);
  CHECK_EQ((int) d.action, (int) SteerPairAction::kWrite);
  CHECK_EQ(d.heat_f, 71);
  CHECK_EQ(d.cool_f, 83);
}

TEST(manual_pair_decision_adopted_edit_is_preserved_while_idle) {
  // BUILD 59 (Codex, merged as PR #67 — preserve wall
  // edits): the owner sets 76/80 on the wall while the law
  // is idle. The law adopts it (H=76, C=80), and the tick
  // acknowledges the NEW computed pair — the parked pair
  // (72, 84) built from the new numbers — as `written`, so
  // the NEXT tick does NOT write over the just-adopted row:
  // the owner's edit is preserved until the next state
  // transition. (An earlier draft of this test pinned the
  // opposite — the parked write overwriting the adopted row
  // on the next tick — on the grounds that the adopted heat
  // byte sits above the corridor and would keep the furnace
  // calling while the law is idle. That is a real residual:
  // with the wall at 76 and the corridor at 73, the wall
  // keeps calling for heat until the corridor reaches 76,
  // and the nursery can overshoot heat_off while the law
  // sits idle. The merged decision is that the owner's
  // explicit wall edit wins; the law re-asserts its pair
  // only on the next state transition.)
  // Tick 1: adopt the owner's 76/80.
  auto d = steer_pair_decision(kSteerIdle, kSteerIdle, false, {71, 83}, {71, 83}, {76, 80}, {75, 79},
                               75.0f, 79.0f, {71, 83}, false);
  CHECK_EQ((int) d.action, (int) SteerPairAction::kAdopt);
  CHECK_EQ(d.heat_f, 76);
  CHECK_EQ(d.cool_f, 80);
  // Tick 2: the numbers are now 76/80 (the adopt updated
  // the prev trackers, so this is not a manual change), the
  // wall still holds the adopted pair, and `written` is the
  // acknowledged parked pair (72, 84) — the retry rule sees
  // written == desired and the row unmoved, so it writes
  // nothing and the edit stands.
  d = steer_pair_decision(kSteerIdle, kSteerIdle, false, {72, 84}, {72, 84}, {76, 80}, {76, 80},
                          76.0f, 80.0f, {72, 84}, false);
  CHECK_EQ((int) d.action, (int) SteerPairAction::kNothing);
  // While CALLING the same adopt preserves the row: the call
  // pair equals the adopted pair, so the next tick writes
  // nothing.
  d = steer_pair_decision(kSteerHeat, kSteerHeat, false, {76, 80}, {76, 80}, {76, 80}, {76, 80},
                          76.0f, 80.0f, {72, 84}, false);
  CHECK_EQ((int) d.action, (int) SteerPairAction::kNothing);
}

TEST(manual_pair_decision_reseed_to_manual_pair_is_reasserted) {
  // BUILD 61 (owner, 2026-12-19 — wall re-seed defect, found in
  // the review of the 03:31 incident): the law's park (71, 83)
  // verified on the wall, then the wall re-seeded its Manual
  // slot from the active profile back to the owner's pair
  // (75, 79). The row MOVED to the manual pair while the law's
  // acknowledged intent is the parked pair — re-assert the park,
  // do not bless the re-seed as steady state (the old rule-4
  // kNothing here kept the wall calling heat on its corridor
  // sensor forever with the status at ok).
  auto d = steer_pair_decision(kSteerIdle, kSteerIdle, false, {71, 83}, {71, 83}, {75, 79}, {71, 83},
                               75.0f, 79.0f, {71, 83}, false);
  CHECK_EQ((int) d.action, (int) SteerPairAction::kWrite);
  CHECK_EQ(d.heat_f, 71);
  CHECK_EQ(d.cool_f, 83);
}

TEST(manual_pair_decision_adopted_edit_still_preserved) {
  // BUILD 61: the re-assert rule above fires only on a MOVED
  // row. The tick after an adoption — the row unmoved, the
  // manual numbers now equal the wall pair — is still steady
  // state: the adopted edit stands until the next state
  // transition (merged build-59 preserve-wall-edits behaviour,
  // PR #67). Without the move guard this tick would overwrite
  // the just-adopted edit.
  auto d = steer_pair_decision(kSteerIdle, kSteerIdle, false, {71, 83}, {71, 83}, {75, 79}, {75, 79},
                               75.0f, 79.0f, {71, 83}, false);
  CHECK_EQ((int) d.action, (int) SteerPairAction::kNothing);
  // Same for an adopted pair that is not the original manual
  // pair (76/80 adopted as H=76/C=80, parked (72, 84)).
  d = steer_pair_decision(kSteerIdle, kSteerIdle, false, {72, 84}, {72, 84}, {76, 80}, {76, 80},
                          76.0f, 80.0f, {72, 84}, false);
  CHECK_EQ((int) d.action, (int) SteerPairAction::kNothing);
}

TEST(manual_pair_matches_profile) {
  // BUILD 61 (re-seed adopt gate): the helper the tick uses to
  // tell a wall re-seed from a hand edit.
  const std::pair<int, int> profiles[4] = {{68, 76}, {60, 80}, {68, 76}, {68, 76}};
  CHECK(steer_pair_matches_profile({68, 76}, profiles));
  CHECK(steer_pair_matches_profile({60, 80}, profiles));
  CHECK(!steer_pair_matches_profile({75, 79}, profiles));
  CHECK(!steer_pair_matches_profile({73, 79}, profiles));
  CHECK(!steer_pair_matches_profile({-1, -1}, profiles));
}

TEST(manual_wall_not_adopting_reason_name) {
  // BUILD 61 (path #3): the new status reason and its text.
  CHECK(std::string(steer_sensor_reason_name(SteerSensorReason::kWallNotAdopting)) == "wall not adopting");
  CHECK(steer_status_text(SteerSensorReason::kWallNotAdopting, 0) == "wall not adopting");
}

TEST(manual_next_state_parked_row_goes_idle) {
  // BUILD 59 (state-machine hunt, bug 1): a wall row parked
  // (by hand, or by the dead-man) while the law is calling
  // means the call is over — the law goes Idle instead of
  // re-asserting the call pair or adopting the parked row as
  // the manual pair. The sensor sits in the deadband, so
  // only the parked-row rule can move the law here. The rule
  // fires only when the law WROTE the call pair (written
  // 75/79) and the row is fresh: a call the law just started
  // has not reached the wall yet, so the cached row still
  // shows the old parked byte — killing the call on that
  // byte would flap Idle/Heat every tick until the next
  // poll. With written (-1, -1) (nothing written yet) the
  // rule never fires, and the call starts normally.
  const float t = 72.0f, on = 71.4f, off = 71.8f;
  // Heat call, wall holds the parked pair (71, 83) -> Idle.
  CHECK_EQ(steer_next_state(kSteerHeat, 71.5f, t, on, off, 0, 800, 71, 83, 75.0f, 79.0f, -1, 0, 75, 79, true), kSteerIdle);
  // Heat call, wall holds the old build-57 parked pair
  // (68, 76) -> Idle (heat below the parked byte is a stop).
  CHECK_EQ(steer_next_state(kSteerHeat, 71.5f, t, on, off, 0, 800, 68, 76, 75.0f, 79.0f, -1, 0, 75, 79, true), kSteerIdle);
  // Heat call, wall holds the call pair (75, 79) -> stays Heat.
  CHECK_EQ(steer_next_state(kSteerHeat, 71.5f, t, on, off, 0, 800, 75, 79, 75.0f, 79.0f, -1, 0, 75, 79, true), kSteerHeat);
  // Heat call, wall holds the parked pair but the law has
  // not written the call pair yet (just started) -> stays
  // Heat; the write lands on this tick's decision.
  CHECK_EQ(steer_next_state(kSteerHeat, 71.5f, t, on, off, 0, 800, 71, 83, 75.0f, 79.0f, -1, 0, -1, -1, true), kSteerHeat);
  // Heat call, wall holds the parked pair, the law wrote
  // the call pair, but the write is still outstanding (the
  // drain dropped it and disarmed its verification, so the
  // freshness gate alone cannot tell it from a real hand
  // stop) -> stays Heat; the tick's pending-settle
  // invalidates the write below and the decision retries it.
  CHECK_EQ(steer_next_state(kSteerHeat, 71.5f, t, on, off, 0, 800, 71, 83, 75.0f, 79.0f, -1, 0, 75, 79, false), kSteerHeat);
  // Heat call, wall holds the parked pair but the row is
  // stale (polled before the law's write) -> stays Heat;
  // a pre-write poll is older than one tick by the next
  // tick, so the 15 s gate separates it from a real stop.
  CHECK_EQ(steer_next_state(kSteerHeat, 71.5f, t, on, off, 0, 800, 71, 83, 75.0f, 79.0f, -1, 30000, 75, 79, true), kSteerHeat);
  // Cool call, wall holds the parked pair (71, 83) -> Idle.
  CHECK_EQ(steer_next_state(kSteerCool, 72.4f, t, on, off, 0, 0, 75, 83, 75.0f, 79.0f, -1, 0, 75, 79, true), kSteerIdle);
  // Cool call, wall holds a hand stop above the parked cool
  // byte (75, 90) -> Idle.
  CHECK_EQ(steer_next_state(kSteerCool, 72.4f, t, on, off, 0, 0, 75, 90, 75.0f, 79.0f, -1, 0, 75, 79, true), kSteerIdle);
  // Cool call, wall holds the call pair (75, 79) -> stays Cool.
  CHECK_EQ(steer_next_state(kSteerCool, 72.4f, t, on, off, 0, 0, 75, 79, 75.0f, 79.0f, -1, 0, 75, 79, true), kSteerCool);
}

TEST(manual_next_state_adoption_needs_fresh_row) {
  // BUILD 59 (state-machine hunt, bug 2): both adoption
  // branches read the poll cache, which can lag the wall by
  // up to one 45 s poll interval — a wall edit inside the
  // interval is invisible. Adoption fires only on a row
  // younger than 15 s; the sensor-driven entries are not
  // gated (a cold sensor still starts a call on a stale row).
  const float t = 72.0f, on = 71.4f, off = 71.8f;
  // Blower tail + call pair on a fresh row -> Heat.
  CHECK_EQ(steer_next_state(kSteerIdle, 71.5f, t, on, off, 0, 800, 75, 79, 75.0f, 79.0f, -1, 0, -1, -1, true), kSteerHeat);
  // Same on a 15 s row -> Heat (boundary is inclusive).
  CHECK_EQ(steer_next_state(kSteerIdle, 71.5f, t, on, off, 0, 800, 75, 79, 75.0f, 79.0f, -1, 15000, -1, -1, true), kSteerHeat);
  // Same on a 30 s row -> Idle (the row may predate a wall edit).
  CHECK_EQ(steer_next_state(kSteerIdle, 71.5f, t, on, off, 0, 800, 75, 79, 75.0f, 79.0f, -1, 30000, -1, -1, true), kSteerIdle);
  // Compressor adoption on a stale row -> Idle.
  CHECK_EQ(steer_next_state(kSteerIdle, 72.4f, t, on, off, 1, -1, 68, 79, 75.0f, 79.0f, -1, 30000, -1, -1, true), kSteerIdle);
  // A cold sensor still starts a call on a stale row.
  CHECK_EQ(steer_next_state(kSteerIdle, 71.0f, t, on, off, 0, 800, 70, 79, 75.0f, 79.0f, -1, 30000, -1, -1, true), kSteerHeat);
}

TEST(manual_next_state_entries_gated_on_wall_mode) {
  // BUILD 59 (state-machine hunt, bug 4): the temperature
  // entries were blind to the wall mode — in Heat mode a
  // cool call wrote the manual pair and the wall heated
  // while the law thought it was cooling. Heat entries need
  // Heat/Auto (or an unknown mode), Cool entries need
  // Cool/Auto (or unknown). The stops are never gated.
  const float t = 72.0f, on = 71.4f, off = 71.8f;
  // Cold sensor, wall in Cool mode -> no heat call.
  CHECK_EQ(steer_next_state(kSteerIdle, 71.0f, t, on, off, 0, 0, 75, 79, 75.0f, 79.0f, (int) kModeCool, 0, -1, -1, true), kSteerIdle);
  // Cold sensor, wall in Heat mode -> Heat.
  CHECK_EQ(steer_next_state(kSteerIdle, 71.0f, t, on, off, 0, 0, 75, 79, 75.0f, 79.0f, (int) kModeHeat, 0, -1, -1, true), kSteerHeat);
  // Cold sensor, wall in Auto -> Heat; unknown mode -> Heat.
  CHECK_EQ(steer_next_state(kSteerIdle, 71.0f, t, on, off, 0, 0, 75, 79, 75.0f, 79.0f, (int) kModeAuto, 0, -1, -1, true), kSteerHeat);
  CHECK_EQ(steer_next_state(kSteerIdle, 71.0f, t, on, off, 0, 0, 75, 79, 75.0f, 79.0f, -1, 0, -1, -1, true), kSteerHeat);
  // Cold sensor, wall Off or Fan Only -> no call.
  CHECK_EQ(steer_next_state(kSteerIdle, 71.0f, t, on, off, 0, 0, 75, 79, 75.0f, 79.0f, (int) kModeOff, 0, -1, -1, true), kSteerIdle);
  CHECK_EQ(steer_next_state(kSteerIdle, 71.0f, t, on, off, 0, 0, 75, 79, 75.0f, 79.0f, (int) kModeFanOnly, 0, -1, -1, true), kSteerIdle);
  // Hot sensor, wall in Heat mode -> no cool call.
  CHECK_EQ(steer_next_state(kSteerIdle, 73.0f, t, on, off, 0, 0, 75, 79, 75.0f, 79.0f, (int) kModeHeat, 0, -1, -1, true), kSteerIdle);
  // Hot sensor, wall in Cool mode -> Cool.
  CHECK_EQ(steer_next_state(kSteerIdle, 73.0f, t, on, off, 0, 0, 75, 79, 75.0f, 79.0f, (int) kModeCool, 0, -1, -1, true), kSteerCool);
  // Blower adoption in Cool mode -> no heat call.
  CHECK_EQ(steer_next_state(kSteerIdle, 71.5f, t, on, off, 0, 800, 75, 79, 75.0f, 79.0f, (int) kModeCool, 0, -1, -1, true), kSteerIdle);
  // Compressor adoption in Heat mode -> no cool call.
  CHECK_EQ(steer_next_state(kSteerIdle, 72.4f, t, on, off, 1, -1, 68, 79, 75.0f, 79.0f, (int) kModeHeat, 0, -1, -1, true), kSteerIdle);
  // Compressor adoption in Cool mode -> Cool.
  CHECK_EQ(steer_next_state(kSteerIdle, 72.4f, t, on, off, 1, -1, 68, 79, 75.0f, 79.0f, (int) kModeCool, 0, -1, -1, true), kSteerCool);
  // A stop is never gated: Heat stops at heat_off even when
  // the wall mode does not allow heat.
  CHECK_EQ(steer_next_state(kSteerHeat, 71.8f, t, on, off, 0, 0, 75, 79, 75.0f, 79.0f, (int) kModeCool, 0, -1, -1, true), kSteerIdle);
  CHECK_EQ(steer_next_state(kSteerCool, 72.2f, t, on, off, 0, 0, 75, 79, 75.0f, 79.0f, (int) kModeHeat, 0, -1, -1, true), kSteerIdle);
}

TEST(manual_next_state_compressor_needs_idle_first) {
  // BUILD 59 (state-machine hunt, bug 5): the compressor
  // branch used to jump Heat -> Cool directly, skipping the
  // stop and the parked-pair write. It now requires Idle,
  // like the blower branch — Heat -> Idle on one tick (the
  // sensor is above heat_off), Idle -> Cool on the next.
  const float t = 72.0f, on = 71.4f, off = 71.8f;
  // Heat call, compressor running, sensor above cool_off:
  // first tick goes Idle (the stop lands), not Cool.
  int s = steer_next_state(kSteerHeat, 72.5f, t, on, off, 1, -1, 75, 79, 75.0f, 79.0f, (int) kModeCool, 0, -1, -1, true);
  CHECK_EQ(s, kSteerIdle);
  // Second tick, still Idle with the compressor running:
  // now the cool call starts.
  s = steer_next_state(s, 72.5f, t, on, off, 1, -1, 75, 79, 75.0f, 79.0f, (int) kModeCool, 0, -1, -1, true);
  CHECK_EQ(s, kSteerCool);
}
