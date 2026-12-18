#include "framework.h"
#include "infinitesp_core.h"

using namespace infinitesp_core;

static std::vector<uint8_t> comfort_row(int fan) {
  std::vector<uint8_t> row(kComfortRowSize);
  for (size_t i = 0; i < row.size(); i += kComfortEntrySize) {
    row[i] = 70;
    row[i + 1] = 76;
    row[i + 2] = 0;
  }
  row[4 * kComfortEntrySize + 2] = fan;
  return row;
}

TEST(readback_unsettled_reply_does_not_confirm_a_queued_write) {
  ComfortReadback wall;
  wall.observe(comfort_row(0));
  const auto queued = wall.generation();

  // The wall already serves LOW (user change) while our write is unsent.
  wall.observe(comfort_row(1), false, false);
  CHECK_EQ(wall.fan(4), 1);
  CHECK(!wall.fan_since(queued, 4, 1));
  CHECK(!wall.pair_since(queued, 4, 70, 76));

  // Only the matching post-send poll may settle the write.
  wall.observe(comfort_row(1), false, true);
  CHECK(wall.fan_since(queued, 4, 1));
}

TEST(readback_unsettled_first_reply_is_not_a_confirmation) {
  ComfortReadback wall;
  const auto before = wall.generation();
  wall.observe(comfort_row(1), false, false);
  CHECK(!wall.fan_since(before, 4, 1));
  CHECK_EQ(wall.fan(4), 1);
}

TEST(readback_unsolicited_reply_cannot_reuse_a_different_confirming_row) {
  ComfortReadback wall;
  wall.begin_write();
  const auto request = wall.generation();
  wall.observe(comfort_row(kFanAuto), false, true);
  wall.observe(comfort_row(kFanLow), false, false);
  CHECK_EQ(wall.fan(4), kFanLow);
  CHECK(!wall.fan_since(request, 4, kFanLow));
}

TEST(readback_completion_belongs_to_the_current_logical_write) {
  ComfortReadback wall;
  wall.begin_write();
  const auto first = wall.generation();
  wall.begin_write();
  const auto second = wall.generation();
  wall.observe(comfort_row(kFanLow), false, true);
  CHECK(!wall.fan_since(first, 4, kFanLow));
  CHECK(wall.fan_since(second, 4, kFanLow));
}

TEST(readback_latest_row_must_still_agree_with_verified_pair) {
  ComfortReadback wall;
  wall.begin_write();
  const auto request = wall.generation();
  auto row = comfort_row(kFanAuto);
  row[4 * kComfortEntrySize] = 68;
  row[4 * kComfortEntrySize + 1] = 78;
  wall.observe(row, false, true);
  CHECK(wall.pair_since(request, 4, 68, 78));
  wall.observe(comfort_row(kFanAuto), false, false);
  CHECK(!wall.pair_since(request, 4, 68, 78));
}
