// Classic steering law with verified wall-edit ownership (build 60).
#include <cmath>

#include "framework.h"
#include "infinitesp_core.h"

using namespace infinitesp_core;

TEST(manual_thresholds_owner_examples) {
  // One complete heat and cool cycle with an alternate offset pair.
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
  // At target 72 the classic adoption boundary is stored heat > 70.
  // The sensor lies inside the hysteresis band; the parked byte cannot adopt.
  CHECK_EQ(steer_next_state(kSteerIdle, 71.5f, t, on, off, 0, 800, 72), kSteerHeat);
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
  // Parking is target±4 and must never cause blower-tail adoption.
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
    // and stop thresholds, and the stored byte EQUALS the parked heat, so
    // the strict "stored > parked_heat" adoption guard fails
    // and adoption cannot fire either.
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

TEST(classic_thresholds_clamp_and_invalid_target) {
  CHECK(steer_pair(kSteerIdle, 99) == std::make_pair(96, 99));
  CHECK(steer_pair(kSteerIdle, 40) == std::make_pair(50, 53));
  CHECK(steer_pair(kSteerHeat, 98) == std::make_pair(96, 99));
  CHECK(steer_pair(kSteerCool, 51) == std::make_pair(50, 53));
  CHECK(steer_pair(kSteerHeat, 72.5f) == std::make_pair(74, 77));
  for (int state : {kSteerHeat, kSteerCool, kSteerIdle}) {
    CHECK(steer_pair(state, NAN) == std::make_pair(-1, -1));
    CHECK(steer_pair(state, 100) == std::make_pair(-1, -1));
  }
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

TEST(classic_pair_table_changes_with_target_and_state) {
  CHECK(steer_pair(kSteerHeat, 72) == std::make_pair(73, 76));
  CHECK(steer_pair(kSteerCool, 72) == std::make_pair(68, 71));
  CHECK(steer_pair(kSteerHeat, 68) == std::make_pair(69, 72));
  CHECK(steer_pair(kSteerCool, 80) == std::make_pair(76, 79));
  CHECK(steer_pair(kSteerIdle, 72) == std::make_pair(68, 76));
  CHECK(steer_pair(kSteerIdle, 68) == std::make_pair(64, 72));
  CHECK(steer_pair(kSteerHeat, 73) == std::make_pair(74, 77));
  CHECK(steer_pair(kSteerCool, 73) == std::make_pair(69, 72));
  CHECK(steer_pair(kSteerHeat, NAN) == std::make_pair(-1, -1));
  CHECK(steer_pair(kSteerIdle, NAN) == std::make_pair(-1, -1));
}

TEST(manual_pair_decision_steady_state_writes_nothing) {
  // The pair the law wants is already on the wall: nothing to
  // do, whatever the trackers say.
  auto d = steer_pair_decision(kSteerHeat, kSteerHeat, {75, 79}, {75, 79}, {75, 79}, {75, 79});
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
  d = steer_pair_decision(kSteerIdle, kSteerIdle, {71, 83}, {71, 83}, {71, 83}, {71, 83});
  CHECK_EQ((int) d.action, (int) SteerPairAction::kNothing);
}

TEST(manual_pair_decision_state_change_writes) {
  // Idle -> heat: the law's pair changes, so it is written,
  // even though the wall row has not moved.
  auto d = steer_pair_decision(kSteerHeat, kSteerIdle, {75, 79}, {71, 83}, {71, 83}, {71, 83});
  CHECK_EQ((int) d.action, (int) SteerPairAction::kWrite);
  CHECK_EQ(d.heat_f, 75);
  CHECK_EQ(d.cool_f, 79);
  // Heat -> idle when the wall holds the manual pair: the
  // parked pair is STILL written. Leaving the call pair on
  // the wall would keep the furnace running on the corridor
  // sensor — the stop has to land (D12). The state change
  // outranks the "wall holds the owner's pair" rule.
  d = steer_pair_decision(kSteerIdle, kSteerHeat, {71, 83}, {75, 79}, {75, 79}, {75, 79});
  CHECK_EQ((int) d.action, (int) SteerPairAction::kWrite);
  CHECK_EQ(d.heat_f, 71);
  CHECK_EQ(d.cool_f, 83);
  // Heat -> idle when the wall already holds the parked pair
  // (the owner set it by hand mid-call): nothing to write.
  d = steer_pair_decision(kSteerIdle, kSteerHeat, {71, 83}, {75, 79}, {71, 83}, {75, 79});
  CHECK_EQ((int) d.action, (int) SteerPairAction::kNothing);
  // First tick after boot: nothing was ever written, so the
  // law's pair is written even with no state change.
  d = steer_pair_decision(kSteerIdle, -1, {71, 83}, {-1, -1}, {73, 76}, {-1, -1});
  CHECK_EQ((int) d.action, (int) SteerPairAction::kWrite);
  CHECK_EQ(d.heat_f, 71);
  CHECK_EQ(d.cool_f, 83);
}

TEST(classic_pair_decision_target_change_while_calling_writes) {
  // A changed computed pair in the same calling state is written.
  auto d = steer_pair_decision(kSteerHeat, kSteerHeat, {77, 79}, {75, 79}, {75, 79}, {75, 79});
  CHECK_EQ((int) d.action, (int) SteerPairAction::kWrite);
  CHECK_EQ(d.heat_f, 77);
  CHECK_EQ(d.cool_f, 79);
}

TEST(classic_pair_decision_acknowledged_wall_edit_until_transition) {
  // An acknowledged wall edit remains steady until the law changes.
  auto d = steer_pair_decision(kSteerIdle, kSteerIdle, {71, 83}, {71, 83}, {75, 79}, {75, 79});
  CHECK_EQ((int) d.action, (int) SteerPairAction::kNothing);
  // The tick after: the change is no longer new, the wall row
  // has not moved, the law already wrote the idle pair — the
  // wall still keeps the owner's pair. This is the tick that
  // used to re-assert the idle pair over the wall.
  d = steer_pair_decision(kSteerIdle, kSteerIdle, {71, 83}, {71, 83}, {75, 79}, {75, 79});
  CHECK_EQ((int) d.action, (int) SteerPairAction::kNothing);
  // The next call uses the new computed pair.
  d = steer_pair_decision(kSteerHeat, kSteerIdle, {77, 79}, {71, 83}, {75, 79}, {75, 79});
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
  auto d = steer_pair_decision(kSteerHeat, kSteerHeat, {75, 79}, {75, 79}, {77, 80}, {75, 79});
  CHECK_EQ((int) d.action, (int) SteerPairAction::kAdopt);
  CHECK_EQ(d.heat_f, 77);
  CHECK_EQ(d.cool_f, 80);
  // Same while idle: the law wrote the parked pair, the owner
  // edited the wall to his pair — adopted, not overwritten.
  d = steer_pair_decision(kSteerIdle, kSteerIdle, {71, 83}, {71, 83}, {75, 79}, {71, 83});
  CHECK_EQ((int) d.action, (int) SteerPairAction::kAdopt);
  CHECK_EQ(d.heat_f, 75);
  CHECK_EQ(d.cool_f, 79);
  // The tick after adoption: the manual numbers now equal the
  // wall pair, so the law sees steady state.
  d = steer_pair_decision(kSteerIdle, kSteerIdle, {71, 83}, {71, 83}, {75, 79}, {75, 79});
  CHECK_EQ((int) d.action, (int) SteerPairAction::kNothing);
}

TEST(manual_pair_decision_garbage_wall_pair_is_reasserted) {
  // The wall row moved, but to a pair the manual numbers
  // cannot represent (deadband broken): adopting it would
  // bless garbage, so the law re-asserts its own pair.
  auto d = steer_pair_decision(kSteerIdle, kSteerIdle, {71, 83}, {71, 83}, {70, 71}, {71, 83});
  CHECK_EQ((int) d.action, (int) SteerPairAction::kWrite);
  CHECK_EQ(d.heat_f, 71);
  CHECK_EQ(d.cool_f, 83);
}

TEST(manual_pair_decision_refused_write_is_retried_not_adopted) {
  // The law's write was refused (written still holds the old
  // pair): the next tick retries the write. It must NOT adopt
  // the old pair on the wall — that would bless a pair the law
  // never managed to write.
  auto d = steer_pair_decision(kSteerHeat, kSteerHeat, {75, 79}, {68, 76}, {68, 76}, {68, 76});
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
  auto d = steer_pair_decision(kSteerIdle, kSteerIdle, {71, 83}, {75, 79}, {75, 79}, {75, 79});
  CHECK_EQ((int) d.action, (int) SteerPairAction::kWrite);
  CHECK_EQ(d.heat_f, 71);
  CHECK_EQ(d.cool_f, 83);
  // Same with the previous tick's row also the call pair (the
  // row never moved — the refusal left the wall exactly where
  // it was).
  d = steer_pair_decision(kSteerIdle, kSteerIdle, {71, 83}, {75, 79}, {75, 79}, {71, 83});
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
  // serve) or writing the same pair twice. The dropped frame
  // is re-sent by the hub's 400A verify-repeat, not by the
  // tick — see infinitesp.cpp. The distinguishing feature
  // against the refused case above is written: accepted here,
  // still the old pair there.
  auto d = steer_pair_decision(kSteerIdle, kSteerIdle, {71, 83}, {71, 83}, {75, 79}, {75, 79});
  CHECK_EQ((int) d.action, (int) SteerPairAction::kNothing);
}

TEST(manual_pair_decision_write_in_flight_is_not_repeated) {
  // The law wrote its pair on the previous tick and the poll
  // cache has not caught up yet (the row has not moved since
  // the last tick): wait, do not write the same pair twice.
  auto d = steer_pair_decision(kSteerHeat, kSteerHeat, {75, 79}, {75, 79}, {68, 76}, {68, 76});
  CHECK_EQ((int) d.action, (int) SteerPairAction::kNothing);
}

TEST(classic_relative_offsets_valid_and_default_cycle) {
  CHECK(steer_offsets_valid(72, 0.7f, 0.3f));
  CHECK(!steer_offsets_valid(72, 0.3f, 0.7f));
  CHECK(!steer_offsets_valid(72, 0.3f, 0.3f));
  CHECK(!steer_offsets_valid(72, 1.6f, 0.3f));
  CHECK(!steer_offsets_valid(72, 0.7f, 0.0f));
  CHECK(!steer_offsets_valid(72, NAN, 0.3f));
  CHECK(!steer_offsets_valid(NAN, 0.7f, 0.3f));
  const float target = 72.0f, on = target - 0.7f, off = target - 0.3f;
  int state = steer_next_state(kSteerIdle, 71.3f, target, on, off, 0, 0, 68);
  CHECK_EQ(state, kSteerHeat);
  CHECK(steer_pair(state, target) == std::make_pair(73, 76));
  state = steer_next_state(state, 71.7f, target, on, off, 0, 0, 73);
  CHECK_EQ(state, kSteerIdle);
  CHECK(steer_pair(state, target) == std::make_pair(68, 76));
  state = steer_next_state(state, 72.7f, target, on, off, 0, 0, 68);
  CHECK_EQ(state, kSteerCool);
  CHECK(steer_pair(state, target) == std::make_pair(68, 71));
  state = steer_next_state(state, 72.3f, target, on, off, 0, 0, 68);
  CHECK_EQ(state, kSteerIdle);
}

TEST(classic_pair_exact_sweep_and_invalid_target_guard) {
  // Whole and half-degree targets within the legal band. Compare against
  // the independently specified build 47 call table and build 52 idle table.
  for (int half = 80; half <= 198; ++half) {
    const float target = half / 2.0f;
    const int rounded = (half + 1) / 2;
    const int heat[3] = {rounded - 4, rounded + 1, rounded - 4};
    const int cool[3] = {rounded + 4, rounded + 4, rounded - 1};
    for (int state : {kSteerIdle, kSteerHeat, kSteerCool}) {
      const auto pair = steer_pair(state, target);
      const int expected_h = heat[state] < 50 ? 50 : cool[state] > 99 ? 96 : heat[state];
      const int expected_c = heat[state] < 50 ? 53 : cool[state] > 99 ? 99 : cool[state];
      CHECK_EQ(pair.first, expected_h);
      CHECK_EQ(pair.second, expected_c);
      CHECK(comfort_pair_ok(pair.first, pair.second));
      CHECK(pair.first >= 50);
      CHECK(pair.second <= 99);
    }
  }
  CHECK(steer_pair(kSteerHeat, -INFINITY) == std::make_pair(-1, -1));
  CHECK(steer_pair(kSteerIdle, 39.9f) == std::make_pair(-1, -1));
}

TEST(configured_heat_uses_room_thresholds_and_ion_setpoints_independently) {
  const float target = 72.0f;
  const float room_on = 71.4f, room_off = 71.6f;
  const int ion_on = 76, ion_off = 68;
  const float corridor = 74.0f;
  CHECK(steer_room_settings_valid(target, room_on, room_off));
  CHECK(steer_ion_heat_valid(ion_on, ion_off));
  int state = steer_next_state(kSteerIdle, 71.5f, target, room_on, room_off,
                               0, 0, ion_off, ion_on, ion_off);
  CHECK_EQ(state, kSteerIdle);
  state = steer_next_state(state, 71.4f, target, room_on, room_off,
                           0, 0, ion_off, ion_on, ion_off);
  CHECK_EQ(state, kSteerHeat);
  auto call = steer_configured_pair(state, target, ion_on, ion_off);
  CHECK(call == std::make_pair(76, 81));
  CHECK(call.first > corridor);
  state = steer_next_state(state, 71.5f, target, room_on, room_off,
                           0, 800, ion_on, ion_on, ion_off);
  CHECK_EQ(state, kSteerHeat);
  state = steer_next_state(state, 71.6f, target, room_on, room_off,
                           0, 800, ion_on, ion_on, ion_off);
  CHECK_EQ(state, kSteerIdle);
  auto park = steer_configured_pair(state, target, ion_on, ion_off);
  CHECK(park == std::make_pair(68, 73));
  CHECK(park.first < corridor);
  CHECK_EQ(steer_next_state(state, 71.5f, target, room_on, room_off,
                            0, 800, ion_off, ion_on, ion_off), kSteerIdle);
  CHECK_EQ(steer_next_state(state, 71.5f, target, room_on, room_off,
                            0, 800, ion_on, ion_on, ion_off), kSteerHeat);
  // A pending/refused stop suppresses adoption inside the band, but
  // never prevents a genuine new call at the configured start threshold.
  CHECK_EQ(steer_next_state(kSteerIdle, 71.5f, target, room_on, room_off,
                            0, 800, ion_on, ion_on, ion_off, false), kSteerIdle);
  CHECK_EQ(steer_next_state(kSteerIdle, 71.4f, target, room_on, room_off,
                            0, 800, ion_on, ion_on, ion_off, false), kSteerHeat);
  CHECK(steer_configured_pair(kSteerCool, target, ion_on, ion_off) == std::make_pair(68, 71));
}

TEST(configured_ion_heat_guard_and_pair_bounds) {
  CHECK(!steer_room_settings_valid(72, 71.6f, 71.4f));
  CHECK(!steer_room_settings_valid(72, 71.4f, 71.4f));
  CHECK(!steer_room_settings_valid(72, 71.4f, 72.1f));
  CHECK(!steer_room_settings_valid(NAN, 71.4f, 71.6f));
  CHECK(!steer_ion_heat_valid(68, 76));
  CHECK(!steer_ion_heat_valid(76, 76));
  CHECK(!steer_ion_heat_valid(97, 68));
  CHECK(!steer_ion_heat_valid(76, 49));
  CHECK(!steer_ion_heat_valid(76.5f, 68));
  CHECK(!steer_ion_heat_valid(NAN, 68));
  CHECK(!steer_ion_heat_valid(76, INFINITY));
  CHECK(steer_configured_pair(kSteerHeat, 72, 97, 68) == std::make_pair(-1, -1));
  CHECK(steer_configured_pair(kSteerIdle, NAN, 76, 68) == std::make_pair(-1, -1));
  for (int on = 51; on <= 94; ++on) {
    for (int off = 50; off < on; ++off) {
      const int call_cool = on + 5;
      const int idle_cool = off + 5;
      const auto call = steer_configured_pair(kSteerHeat, 72, on, off, idle_cool, call_cool);
      const auto park = steer_configured_pair(kSteerIdle, 72, on, off, idle_cool, call_cool);
      CHECK_EQ(call.first, on);
      CHECK_EQ(park.first, off);
      CHECK(comfort_pair_ok(call.first, call.second));
      CHECK(comfort_pair_ok(park.first, park.second));
      CHECK(call.second <= 99);
      CHECK(park.second <= 99);
    }
  }
}

TEST(steering_heat_pairs_independent_of_room_target) {
  for (float target : {65.0f, 72.0f, 80.0f}) {
    CHECK(steer_configured_pair(kSteerIdle, target, 76, 68) == std::make_pair(68, 73));
    CHECK(steer_configured_pair(kSteerHeat, target, 76, 68) == std::make_pair(76, 81));
    CHECK(steer_configured_pair(kSteerIdle, target, 77, 67, 82, 83) == std::make_pair(67, 82));
    CHECK(steer_configured_pair(kSteerHeat, target, 77, 67, 82, 83) == std::make_pair(77, 83));
  }
  CHECK(!steer_ion_settings_valid(96, 68, 78, 99));
  CHECK(!steer_ion_settings_valid(76, 68, 70, 81));
  CHECK(!steer_ion_settings_valid(76, 68, 78, 78));
  CHECK(!steer_ion_settings_valid(76, 68, 78, 81.5f));
  CHECK(!steer_ion_settings_valid(76, 68, NAN, 81));
  CHECK(steer_ion_settings_valid(94, 68, 78, 99));
  CHECK(steer_configured_pair(kSteerHeat, 72, 94, 68, 73, 99) == std::make_pair(94, 99));
}

TEST(steering_recovery_requires_new_actual_reply_and_retries_refusal) {
  using Action = SteerRecoveryAction;
  CHECK(steer_recovery_action(false, false, 68, 78, 68, 78) == Action::kWait);
  CHECK(steer_recovery_action(true, true, 76, 81, 68, 78) == Action::kWait);
  CHECK(steer_recovery_action(true, false, -1, -1, 68, 78) == Action::kWait);
  CHECK(steer_recovery_action(true, false, 76, 81, 68, 78) == Action::kWrite);
  CHECK(steer_recovery_action(true, false, 76, 81, 68, 78) == Action::kWrite);
  CHECK(steer_recovery_action(true, false, 68, 78, 68, 78) == Action::kSettled);
  CHECK(steer_recovery_action(true, false, 76, 81, 72, -1) == Action::kWrite);
  CHECK(steer_recovery_action(true, false, 72, 81, 72, -1) == Action::kSettled);
  CHECK(steer_recovery_action(true, false, 68, 81, -1, 72) == Action::kWrite);
  CHECK(steer_recovery_action(true, false, 68, 72, -1, 72) == Action::kSettled);
}

TEST(steering_recovery_reply_generation_excludes_queue_intents) {
  ComfortReadback readback;
  const auto initial = readback.reply_generation();
  readback.begin_write();
  CHECK_EQ(readback.reply_generation(), initial);
  std::vector<uint8_t> row;
  for (int i = 0; i < 5; ++i) row.insert(row.end(), {68, 78, 0, 0, 0, 0, 0});
  readback.observe(row, false, false);
  CHECK(readback.reply_generation() != initial);
  const auto received = readback.reply_generation();
  readback.observe({1}, false, false);
  CHECK_EQ(readback.reply_generation(), received);
  readback.begin_write();
  CHECK_EQ(readback.reply_generation(), received);
}

TEST(steering_heat_mode_keeps_parked_pair_above_cooling_threshold) {
  int state = steer_next_state(kSteerIdle, 74, 72, 71.4f, 71.6f, 0, 0, 68, 76, 68);
  CHECK_EQ(state, kSteerCool);
  state = steer_state_for_mode(state, kModeHeat);
  CHECK_EQ(state, kSteerIdle);
  CHECK(steer_configured_pair(state, 72, 76, 68) == std::make_pair(68, 73));
  CHECK_EQ(steer_state_for_mode(kSteerHeat, kModeHeat), kSteerHeat);
  CHECK_EQ(steer_state_for_mode(kSteerCool, kModeCool), kSteerCool);
  CHECK_EQ(steer_state_for_mode(kSteerHeat, kModeCool), kSteerIdle);
  CHECK_EQ(steer_state_for_mode(kSteerCool, kModeAuto), kSteerCool);
}
