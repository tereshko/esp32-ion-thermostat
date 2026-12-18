// tests/test_modes2.cpp — modes / comfort / sysctrl, round 2.
//
// The pure-core halves of the mode and comfort rules:
//   * 4605 mode encoding for all five modes, round-trip
//     encode -> decode, and invalid values (5, 255) — the core
//     codec passes wire bytes raw; the range check lives in the
//     component's write_sysctrl_mode_ (infinitesp.cpp), which
//     refuses mode > 4 before the codec ever sees it.
//   * emulator set_mode mapping (3 <-> 4 swapped), both
//     directions, out-of-range passthrough, and the full
//     round-trip through the golden 4605 row.
//   * mode-poll staleness: the 120 s ceiling thermostat.yaml
//     uses to demote a polled mode to unknown (-1), against the
//     45 s SYSCTRL poll cadence.
//   * setpoint clamps (Heat 50-85, Cool 50-99) via the panel's
//     step_f in Fahrenheit — the same stepper ui.cpp's adjust
//     actions call.
//   * the 3 F gap: exhaustive comfort_pair_ok sweep, plus the
//     fact that the comfort codec itself does NOT enforce it —
//     a Heat/Cool/Off pair may violate the gap; enforcement
//     lives in the write-core guard and the panel's Auto
//     steppers, never in the codec.
//   * fan-mode segment encoding: 0 Auto, 1 Low, 2 Med, 3 High,
//     round-tripped through the comfort row.
//
// NOT covered here (not host-testable in this suite, by design):
// derived_profile() order, apply_profile() coupling, pair_gap_fix()
// and fan_seg_cb() are static functions in panel-fw/src/ui.cpp
// behind LVGL — they cannot be compiled by the bare-g++ suite.
// Their rules are documented in panel-fw/src/ui.cpp (derived_profile
// header comment, 2026-12-09) and in docs/STATUS-AND-PLAN.md.
#include <cstddef>
#include <cstdint>
#include <vector>

#include "framework.h"
#include "infinitesp_core.h"
#include "steer_pair_fixtures.h"
#include "../panel-fw/src/temp_units.h"
#include "vectors/vectors.h"

using namespace infinitesp_core;
using namespace panel_temp;

namespace {

std::vector<uint8_t> row4605() {
  return std::vector<uint8_t>(kRow4605_Original,
                              kRow4605_Original + sizeof(kRow4605_Original));
}

std::vector<uint8_t> row400A() {
  return std::vector<uint8_t>(kRow400A_20261030,
                              kRow400A_20261030 + sizeof(kRow400A_20261030));
}

}  // namespace

TEST(modes2_roundtrip_all_five_modes) {
  // Every mode code survives a write into the golden 4605 row
  // and decodes back, changing only byte 8 (the other 34 bytes
  // are live wall data the writer preserves byte-for-byte).
  const uint8_t modes[] = {kModeAuto, kModeHeat, kModeCool, kModeOff, kModeFanOnly};
  const char *names[] = {"auto", "heat", "cool", "off", "fan only"};
  for (int i = 0; i < 5; i++) {
    std::vector<uint8_t> orig = row4605();
    std::vector<uint8_t> row = orig;
    CHECK(sysctrl_with_mode(row, modes[i]));
    CHECK_EQ(sysctrl_mode(row), modes[i]);
    CHECK_EQ(row[8], modes[i]);
    int diffs = 0;
    for (size_t b = 0; b < row.size(); b++)
      if (row[b] != orig[b])
        diffs++;
    // The golden row already holds Off, so writing Off is a
    // no-op (0 diffs); every other mode moves exactly byte 8.
    CHECK_EQ(diffs, modes[i] == kModeOff ? 0 : 1);
    (void) names;
  }
  // The golden row itself decodes as Off (the wall was Off).
  CHECK_EQ(sysctrl_mode(row4605()), kModeOff);
}

TEST(modes2_invalid_mode_values_decode_raw) {
  // The core codec does no range validation: a wire byte of 5
  // or 255 decodes as exactly that (WRITE-4605-SEMANTICS.md
  // §2: the field dictionary says 0..4, the store coerces
  // nothing on read). -1 stays reserved for "no row at all":
  // a present-but-invalid byte never decodes as -1.
  std::vector<uint8_t> row = row4605();
  row[8] = 5;
  CHECK_EQ(sysctrl_mode(row), 5);
  row[8] = 255;
  CHECK_EQ(sysctrl_mode(row), 255);
  // Writing an invalid value through the codec also lands raw
  // (the component refuses mode > 4 one layer up, in
  // write_sysctrl_mode_; the codec itself is a dumb byte move).
  std::vector<uint8_t> w = row4605();
  CHECK(sysctrl_with_mode(w, 5));
  CHECK_EQ(sysctrl_mode(w), 5);
  CHECK(sysctrl_with_mode(w, 255));
  CHECK_EQ(sysctrl_mode(w), 255);
  // -1 means the row cannot hold the mode byte, nothing else.
  std::vector<uint8_t> empty;
  CHECK_EQ(sysctrl_mode(empty), -1);
  std::vector<uint8_t> eight(8, 0);
  CHECK_EQ(sysctrl_mode(eight), -1);
  CHECK(!sysctrl_with_mode(eight, kModeHeat));
}

TEST(modes2_emulator_mapping_passthrough_out_of_range) {
  // The swap table touches only 3 and 4; anything outside 0..4
  // passes through unchanged in both directions (the header
  // documents this; test_sysctrl.cpp pins only 0..4).
  CHECK_EQ(sysctrl_mode_to_emulator(5), 5);
  CHECK_EQ(sysctrl_mode_to_emulator(255), 255);
  CHECK_EQ(sysctrl_mode_to_emulator(6), 6);
  CHECK_EQ(emulator_mode_to_sysctrl(5), 5);
  CHECK_EQ(emulator_mode_to_sysctrl(255), 255);
  CHECK_EQ(emulator_mode_to_sysctrl(6), 6);
}

TEST(modes2_emulator_roundtrip_through_golden_row) {
  // Full path, emulator value -> wire byte -> golden row ->
  // decode -> emulator value, for every mode. The 3/4 swap
  // must cancel exactly; 0/1/2 agree on both sides.
  const uint8_t emu_modes[] = {0, 1, 2, 3, 4};
  for (uint8_t e : emu_modes) {
    uint8_t wire = emulator_mode_to_sysctrl(e);
    std::vector<uint8_t> row = row4605();
    CHECK(sysctrl_with_mode(row, wire));
    CHECK_EQ(sysctrl_mode(row), wire);
    CHECK_EQ(sysctrl_mode_to_emulator((uint8_t) sysctrl_mode(row)), e);
    // And the wire byte the row now holds is the swapped one:
    // emulator 3 (fan only) lands as wire 4, emulator 4 (off)
    // lands as wire 3.
    if (e == 3)
      CHECK_EQ(row[8], 4);
    if (e == 4)
      CHECK_EQ(row[8], 3);
  }
}

TEST(modes2_mode_staleness_120s_threshold) {
  // thermostat.yaml demotes the polled mode to unknown (-1)
  // when its cache age exceeds 120000 ms. The ceiling is
  // inclusive: age exactly 120000 ms is still fresh, 120001
  // is stale. cache_is_fresh is the pure predicate behind it.
  const uint32_t kCeilingMs = 120000;
  const uint32_t stamp = 1000000;
  CHECK(cache_is_fresh(true, stamp + 119999, stamp, kCeilingMs));
  CHECK(cache_is_fresh(true, stamp + 120000, stamp, kCeilingMs));
  CHECK(!cache_is_fresh(true, stamp + 120001, stamp, kCeilingMs));
  CHECK(!cache_is_fresh(true, stamp + 200000, stamp, kCeilingMs));
  CHECK(!cache_is_fresh(false, stamp + 1000, stamp, kCeilingMs));
}

TEST(modes2_mode_poll_cadence_vs_staleness_ceiling) {
  // The dedicated 4605 poll runs every 45 s
  // (SYSCTRL_POLL_INTERVAL_MS). Two missed polls (90 s) are
  // still inside the 120 s ceiling; three missed polls (135 s)
  // cross it and the mode goes stale.
  const uint32_t kCeilingMs = 120000;
  const uint32_t kPollMs = 45000;
  const uint32_t stamp = 5000000;
  CHECK(cache_is_fresh(true, stamp + kPollMs, stamp, kCeilingMs));
  CHECK(cache_is_fresh(true, stamp + 2 * kPollMs, stamp, kCeilingMs));
  CHECK(!cache_is_fresh(true, stamp + 3 * kPollMs, stamp, kCeilingMs));
  // The ceiling is more than two poll intervals but fewer than
  // three: that slack is the whole point of 120 s vs 45 s.
  CHECK(2 * kPollMs < kCeilingMs);
  CHECK(3 * kPollMs > kCeilingMs);
}

TEST(modes2_off_reset_unknown_mode_values_fall_back_to_pair) {
  // steer_off_reset treats any mode that is not Heat or Cool
  // as the pair branch — including out-of-range wire values a
  // stale or corrupt poll could hand it (5, 255), not just the
  // documented -1. test_steering.cpp pins -1; this pins the
  // rest of the "not Heat/Cool" set.
  const int modes[] = {5, 255, -2, -100};
  for (int m : modes) {
    SteerOffReset r = fixture_reset(m, 72.0f);
    CHECK(r.write_heat);
    CHECK_EQ(r.heat_f, 72);
    CHECK(r.write_cool);
    CHECK_EQ(r.cool_f, 75);
  }
}

TEST(modes2_setpoint_clamps_heat) {
  // Heat range 50..85 F. Boundaries 49/50/51 and 84/85/86:
  // a step from just outside the range lands on the rail, a
  // step at the rail holds, a step from just inside moves.
  CHECK_EQ(step_f(49, 1, 50, 85, false), 50);   // below floor steps onto it
  CHECK_EQ(step_f(49, -1, 50, 85, false), 50);  // below floor never goes lower
  CHECK_EQ(step_f(50, -1, 50, 85, false), 50);  // floor holds
  CHECK_EQ(step_f(50, 1, 50, 85, false), 51);
  CHECK_EQ(step_f(51, -1, 50, 85, false), 50);
  CHECK_EQ(step_f(84, 1, 50, 85, false), 85);
  CHECK_EQ(step_f(85, 1, 50, 85, false), 85);   // ceiling holds
  CHECK_EQ(step_f(85, -1, 50, 85, false), 84);
  CHECK_EQ(step_f(86, -1, 50, 85, false), 85);  // above ceiling steps onto it
  CHECK_EQ(step_f(86, 1, 50, 85, false), 85);   // above ceiling never goes higher
  CHECK_EQ(step_f(70, 1, 50, 85, false), 71);   // interior steps one degree
  CHECK_EQ(step_f(70, -1, 50, 85, false), 69);
  CHECK_EQ(step_f(70, 0, 50, 85, false), 70);   // no direction: no move
}

TEST(modes2_setpoint_clamps_cool) {
  // Cool range 50..99 F. Boundaries 49/50/51 and 98/99/100.
  CHECK_EQ(step_f(49, 1, 50, 99, false), 50);
  CHECK_EQ(step_f(49, -1, 50, 99, false), 50);
  CHECK_EQ(step_f(50, -1, 50, 99, false), 50);  // floor holds
  CHECK_EQ(step_f(50, 1, 50, 99, false), 51);
  CHECK_EQ(step_f(51, -1, 50, 99, false), 50);
  CHECK_EQ(step_f(98, 1, 50, 99, false), 99);
  CHECK_EQ(step_f(99, 1, 50, 99, false), 99);   // ceiling holds
  CHECK_EQ(step_f(99, -1, 50, 99, false), 98);
  CHECK_EQ(step_f(100, -1, 50, 99, false), 99);  // above ceiling steps onto it
  CHECK_EQ(step_f(100, 1, 50, 99, false), 99);   // above ceiling never goes higher
  CHECK_EQ(step_f(76, 1, 50, 99, false), 77);
  CHECK_EQ(step_f(76, -1, 50, 99, false), 75);
}

TEST(modes2_setpoint_steps_never_leave_range) {
  // Sweep: no Fahrenheit step from anywhere in or near the
  // band (40..110) ever returns a value outside the range —
  // for either the heat or the cool range.
  for (int f = 40; f <= 110; f++) {
    int up_h = step_f(f, 1, 50, 85, false);
    int dn_h = step_f(f, -1, 50, 85, false);
    CHECK(up_h >= 50 && up_h <= 85);
    CHECK(dn_h >= 50 && dn_h <= 85);
    int up_c = step_f(f, 1, 50, 99, false);
    int dn_c = step_f(f, -1, 50, 99, false);
    CHECK(up_c >= 50 && up_c <= 99);
    CHECK(dn_c >= 50 && dn_c <= 99);
  }
}

TEST(modes2_gap_exactly_three_exhaustive) {
  // The 3 F gap, exhaustively: comfort_pair_ok(heat, cool) is
  // true exactly when cool - heat >= 3, over the whole
  // writable band (heat 50..85, cool 50..99). The boundary
  // cool == heat + 3 passes; one degree inside fails.
  for (int h = 50; h <= 85; h++) {
    for (int c = 50; c <= 99; c++) {
      CHECK(comfort_pair_ok(h, c) == (c - h >= 3));
    }
  }
  CHECK(comfort_pair_ok(70, 73));   // boundary passes
  CHECK(!comfort_pair_ok(70, 72));  // one degree inside fails
  CHECK(!comfort_pair_ok(85, 87));  // top of the heat range still needs +3
  CHECK(comfort_pair_ok(85, 88));
  CHECK(!comfort_pair_ok(50, 52));
  CHECK(comfort_pair_ok(50, 53));
}

TEST(modes2_gap_not_enforced_by_codec) {
  // The codec applies whatever pair it is handed — it does
  // NOT enforce the gap. That is the Heat/Cool/Off half of
  // the owner rule (2026-12-07): in single modes the pair may
  // violate the gap, and only the Auto steppers / the
  // write-core guard enforce it. A test that forced the gap
  // here would contradict the single-mode steppers in ui.cpp.
  std::vector<uint8_t> row = row400A();  // manual slot 71/76
  ComfortApplyResult r = comfort_apply(row, kActivityManual, 80, 76, -1);
  CHECK(r.changed);
  CHECK(r.pair_changed);
  CHECK_EQ(comfort_heat_f(row, kActivityManual), 80);
  CHECK_EQ(comfort_cool_f(row, kActivityManual), 76);
  CHECK(!comfort_pair_ok(80, 76));  // cool < heat + 3, yet stored
  // Inverted and equal pairs apply just as freely.
  std::vector<uint8_t> inv = row400A();
  CHECK(comfort_apply(inv, kActivityManual, 76, 70, -1).changed);
  CHECK_EQ(comfort_heat_f(inv, kActivityManual), 76);
  CHECK_EQ(comfort_cool_f(inv, kActivityManual), 70);
  CHECK(!comfort_pair_ok(76, 70));
  std::vector<uint8_t> eq = row400A();
  CHECK(comfort_apply(eq, kActivityManual, 72, 72, -1).changed);
  CHECK_EQ(comfort_heat_f(eq, kActivityManual), 72);
  CHECK_EQ(comfort_cool_f(eq, kActivityManual), 72);
  CHECK(!comfort_pair_ok(72, 72));
}

TEST(modes2_fan_encoding_roundtrip) {
  // Fan byte encoding: 0 Auto, 1 Low, 2 Med, 3 High. Each
  // speed round-trips through the manual slot's fan byte
  // (offset 30), moving exactly that one byte and leaving the
  // pair untouched — the fan-only write test_comfort.cpp pins
  // for Low only; this pins all four speeds.
  const uint8_t fans[] = {kFanAuto, kFanLow, kFanMed, kFanHigh};
  CHECK_EQ(kFanAuto, 0);
  CHECK_EQ(kFanLow, 1);
  CHECK_EQ(kFanMed, 2);
  CHECK_EQ(kFanHigh, 3);
  for (uint8_t f : fans) {
    std::vector<uint8_t> orig = row400A();
    std::vector<uint8_t> row = orig;
    ComfortApplyResult r = comfort_apply(row, kActivityManual, -1, -1, f);
    // The golden row already holds Auto, so writing Auto is a
    // no-op; every other speed moves exactly the fan byte.
    CHECK(r.changed == (f != kFanAuto));
    CHECK(!r.pair_changed);
    CHECK_EQ(comfort_fan(row, kActivityManual), f);
    CHECK_EQ(comfort_heat_f(row, kActivityManual), 71);
    CHECK_EQ(comfort_cool_f(row, kActivityManual), 76);
    int diffs = 0;
    for (size_t b = 0; b < row.size(); b++)
      if (row[b] != orig[b])
        diffs++;
    CHECK_EQ(diffs, f == kFanAuto ? 0 : 1);
    if (f != kFanAuto)
      CHECK_EQ(row[30], f);
  }
  // The golden row holds Auto on every activity's fan byte.
  std::vector<uint8_t> golden = row400A();
  for (uint8_t a = 0; a < kComfortActivityCount; a++)
    CHECK_EQ(comfort_fan(golden, a), kFanAuto);
}

TEST(modes2_fan_segment_on_is_any_nonzero_speed) {
  // The panel's Fan segment shows On for any continuous speed
  // (ui.cpp fan_seg_cb / refresh_ui: segment Auto iff
  // fan_mode == 0, On iff fan_mode != 0; On from Auto sets
  // Low). The core half of that rule: the only Auto value is
  // 0, and Low/Med/High are all nonzero, so "segment On"
  // cannot be confused with Auto by any stored speed.
  CHECK_EQ(kFanAuto, 0);
  CHECK(kFanLow != 0);
  CHECK(kFanMed != 0);
  CHECK(kFanHigh != 0);
  // A fan byte of 0 read back from the row means Auto; any of
  // 1..3 means a continuous speed the segment must show as On.
  std::vector<uint8_t> row = row400A();
  CHECK_EQ(comfort_fan(row, kActivityManual), 0);
  for (uint8_t f = 1; f <= 3; f++) {
    std::vector<uint8_t> r2 = row400A();
    CHECK(comfort_apply(r2, kActivityManual, -1, -1, f).changed);
    CHECK(comfort_fan(r2, kActivityManual) != 0);
  }
}
