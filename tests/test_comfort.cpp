// 400A comfort-row codec against REAL rows (tests/vectors/),
// plus the pair deadband guard. Layout pinned here: 5 activities
// x 7 bytes; heat +0, cool +1, fan +2; manual slot = activity 4,
// so its bytes sit at offsets 28/29/30 of the row.
#include <cstddef>
#include <cstdint>
#include <vector>

#include "framework.h"
#include "infinitesp_core.h"
#include "vectors/vectors.h"

using namespace infinitesp_core;

static std::vector<uint8_t> vec(const uint8_t *p, size_t n) {
  return std::vector<uint8_t>(p, p + n);
}

TEST(comfort_golden_row_20261030_decode) {
  std::vector<uint8_t> row = vec(kRow400A_20261030, sizeof(kRow400A_20261030));
  CHECK_EQ(row.size(), 35);
  // home 68/76, away 60/80, sleep 68/76, wake 68/76, manual 71/76.
  CHECK_EQ(comfort_heat_f(row, kActivityHome), 68);
  CHECK_EQ(comfort_cool_f(row, kActivityHome), 76);
  CHECK_EQ(comfort_fan(row, kActivityHome), 0);
  CHECK_EQ(comfort_heat_f(row, kActivityAway), 60);
  CHECK_EQ(comfort_cool_f(row, kActivityAway), 80);
  CHECK_EQ(comfort_heat_f(row, kActivitySleep), 68);
  CHECK_EQ(comfort_cool_f(row, kActivitySleep), 76);
  CHECK_EQ(comfort_heat_f(row, kActivityWake), 68);
  CHECK_EQ(comfort_cool_f(row, kActivityWake), 76);
  CHECK_EQ(comfort_heat_f(row, kActivityManual), 71);
  CHECK_EQ(comfort_cool_f(row, kActivityManual), 76);
  CHECK_EQ(comfort_fan(row, kActivityManual), 0);
}

TEST(comfort_manual_offsets_are_28_29_30) {
  std::vector<uint8_t> row = vec(kRow400A_20261030, sizeof(kRow400A_20261030));
  CHECK_EQ(row[28], 0x47);  // 71 F heat
  CHECK_EQ(row[29], 0x4C);  // 76 F cool
  CHECK_EQ(row[30], 0x00);  // fan auto
  CHECK_EQ(kActivityManual * kComfortEntrySize + 0, 28);
  CHECK_EQ(kActivityManual * kComfortEntrySize + 1, 29);
  CHECK_EQ(kActivityManual * kComfortEntrySize + 2, 30);
}

TEST(comfort_golden_row_mode_heat_decode) {
  std::vector<uint8_t> row = vec(kRow400A_ModeHeat, sizeof(kRow400A_ModeHeat));
  // Dumped at the wall in Heat mode (2026-11-30): manual 72/83.
  CHECK_EQ(comfort_heat_f(row, kActivityManual), 72);
  CHECK_EQ(comfort_cool_f(row, kActivityManual), 83);
  CHECK_EQ(comfort_heat_f(row, kActivityHome), 68);
  CHECK_EQ(comfort_cool_f(row, kActivityHome), 76);
}

TEST(comfort_getters_reject_bad_input) {
  std::vector<uint8_t> row = vec(kRow400A_20261030, sizeof(kRow400A_20261030));
  CHECK_EQ(comfort_heat_f(row, 5), -1);        // activity out of range
  std::vector<uint8_t> short_row(row.begin(), row.begin() + 34);
  CHECK_EQ(comfort_heat_f(short_row, kActivityManual), -1);
  CHECK_EQ(comfort_cool_f(short_row, kActivityManual), -1);
  CHECK_EQ(comfort_fan(short_row, kActivityManual), -1);
}

TEST(comfort_apply_single_byte_and_roundtrip) {
  std::vector<uint8_t> orig = vec(kRow400A_20261030, sizeof(kRow400A_20261030));
  std::vector<uint8_t> row = orig;
  ComfortApplyResult r = comfort_apply(row, kActivityManual, 72, -1, -1);
  CHECK(r.changed);
  CHECK(r.pair_changed);
  CHECK_EQ(comfort_heat_f(row, kActivityManual), 72);
  // Exactly one byte in the whole row may move.
  int diffs = 0;
  for (size_t i = 0; i < row.size(); i++)
    if (row[i] != orig[i])
      diffs++;
  CHECK_EQ(diffs, 1);
  CHECK_EQ(row[28], 72);
}

TEST(comfort_apply_pair_and_fan_only) {
  std::vector<uint8_t> row = vec(kRow400A_20261030, sizeof(kRow400A_20261030));
  ComfortApplyResult pair = comfort_apply(row, kActivityHome, 70, 78, -1);
  CHECK(pair.changed);
  CHECK(pair.pair_changed);
  CHECK_EQ(comfort_heat_f(row, kActivityHome), 70);
  CHECK_EQ(comfort_cool_f(row, kActivityHome), 78);
  // A fan-only write changes the fan byte but NOT the pair: the
  // deadband guard must not engage for it.
  ComfortApplyResult fan = comfort_apply(row, kActivityHome, -1, -1, 2);
  CHECK(fan.changed);
  CHECK(!fan.pair_changed);
  CHECK_EQ(comfort_fan(row, kActivityHome), 2);
  CHECK_EQ(comfort_heat_f(row, kActivityHome), 70);
}

TEST(comfort_apply_noop_when_equal_or_empty) {
  std::vector<uint8_t> row = vec(kRow400A_20261030, sizeof(kRow400A_20261030));
  // Writing the bytes the row already holds is a no-op (this is
  // what makes the read-back sync loop-proof in the write-core).
  ComfortApplyResult same = comfort_apply(row, kActivityManual, 71, 76, 0);
  CHECK(!same.changed);
  CHECK(!same.pair_changed);
  ComfortApplyResult none = comfort_apply(row, kActivityManual, -1, -1, -1);
  CHECK(!none.changed);
  CHECK(!none.pair_changed);
  // An unusable row applies nothing.
  std::vector<uint8_t> short_row(10, 0);
  ComfortApplyResult bad = comfort_apply(short_row, kActivityManual, 70, 76, 1);
  CHECK(!bad.changed);
  CHECK(!bad.pair_changed);
}

TEST(comfort_deadband_guard) {
  CHECK(comfort_pair_ok(71, 76));   // the golden rows' manual pair
  CHECK(comfort_pair_ok(68, 76));
  CHECK(comfort_pair_ok(70, 73));   // boundary: cool == heat + 3 passes
  CHECK(!comfort_pair_ok(70, 72));  // one degree inside the deadband
  CHECK(!comfort_pair_ok(74, 76));  // a heat raise that strands the pair
  CHECK(!comfort_pair_ok(76, 76));
  CHECK(!comfort_pair_ok(80, 76));  // inverted pair
}
